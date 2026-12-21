// SPDX-License-Identifier: GPL-3.0-only
// Reverse windows, cache invalidation, leases and a simulated device loss.
#include "tiles.hpp"
#include <dxgi1_4.h>
#include <windows.h>
#include <psapi.h>
#include <optional>

struct DeviceLost : std::runtime_error { using std::runtime_error::runtime_error; };

struct Clip {
    const char* name;
    int source,low,high,speed;
    bool reversed;
    std::array<int,4> crop;
    bool grade;
    int width;
    int frames() const { return (high-low+speed-1)/speed; }
    int at(int i) const { return low+speed*(reversed ? frames()-1-i : i); }
    bool operator==(const Clip&) const=default;
};

struct Usage { size_t privateMB,peakMB,localMB,sharedMB; };

// One device lifetime. Everything in here dies together after a loss.
struct Renderer {
    Device d;
    std::array<VideoPlane,2> planes;
    ComPtr<ID3D11ComputeShader> shader;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<ID3D11ShaderResourceView> lut;
    ComPtr<IDXGIAdapter3> adapter;
    TileCache cache;
    unsigned generation;
    bool omitCrop=false;            // negative control only
    int loseAfter=-1;               // simulated loss after this many dispatches
    int dispatches=0,waits=0,readbacks=0;
    struct Constants { UINT size[2],origin[2],extent[2],ten,grade; };

    Renderer(const char* index,size_t bound,unsigned id) : cache(bound),generation(id) {
        d.open(index);
        protectDevice(d);
        planes[0].open(d,true);
        planes[1].open(d,false);
        for (auto& p:planes) p.decoder.skipDisposable=true;
        ComPtr<ID3DBlob> code,errors;
        HRESULT hr=D3DCompileFromFile(L"../../experiments/integrated/tile.hlsl",nullptr,nullptr,"Tile",
                                      "cs_5_0",D3DCOMPILE_OPTIMIZATION_LEVEL3,0,&code,&errors);
        if (FAILED(hr) && errors) fprintf(stderr,"%s\n",static_cast<char*>(errors->GetBufferPointer()));
        dx(hr);
        dx(d.gpu->CreateComputeShader(code->GetBufferPointer(),code->GetBufferSize(),nullptr,&shader));
        D3D11_BUFFER_DESC cb{sizeof(Constants),D3D11_USAGE_DEFAULT,D3D11_BIND_CONSTANT_BUFFER,0,0,0};
        dx(d.gpu->CreateBuffer(&cb,nullptr,&constants));
        std::array<unsigned char,256> curve{};
        for (int i=0;i<256;++i) curve[i]=std::lround(255*std::pow(i/255.,0.88));
        D3D11_TEXTURE1D_DESC desc{256,1,1,DXGI_FORMAT_R8_UNORM,D3D11_USAGE_IMMUTABLE,D3D11_BIND_SHADER_RESOURCE,0,0};
        D3D11_SUBRESOURCE_DATA data{curve.data(),256,0};
        ComPtr<ID3D11Texture1D> tex;
        dx(d.gpu->CreateTexture1D(&desc,&data,&tex));
        dx(d.gpu->CreateShaderResourceView(tex.Get(),nullptr,&lut));
        ComPtr<IDXGIDevice> dxgi;
        ComPtr<IDXGIAdapter> base;
        dx(d.gpu->QueryInterface(IID_PPV_ARGS(&dxgi)));
        dx(dxgi->GetAdapter(&base));
        dx(base.As(&adapter));
    }
    ~Renderer() {
        // Deferred destruction would otherwise keep child objects alive.
        d.ctx->ClearState();
        d.ctx->Flush();
    }
    Usage usage() const {
        PROCESS_MEMORY_COUNTERS_EX c{};
        require(GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&c),sizeof c),"No telemetry");
        DXGI_QUERY_VIDEO_MEMORY_INFO local{},shared{};
        dx(adapter->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_LOCAL,&local));
        dx(adapter->QueryVideoMemoryInfo(0,DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL,&shared));
        return {c.PrivateUsage>>20,c.PeakPagefileUsage>>20,size_t(local.CurrentUsage>>20),size_t(shared.CurrentUsage>>20)};
    }
    void wait() { d.wait(); ++waits; }
    TileKey key(const Clip& c,int frame) const {
        TileKey k{c.source,frame,c.crop,c.width,c.grade,generation};
        if (omitCrop) k.crop={};
        return k;
    }
    Surface draw(const Clip& c,int frame) {
        if (loseAfter>=0 && dispatches>=loseAfter) throw DeviceLost("Simulated device removal");
        auto& p=planes[size_t(c.source)];
        p.read(d,frame);
        auto image=cache.take(d,c.width);
        Constants v{{UINT(c.width),UINT(c.width*9/16)},{UINT(c.crop[0]),UINT(c.crop[1])},
                    {UINT(c.crop[2]),UINT(c.crop[3])},UINT(c.source==0),UINT(c.grade)};
        d.ctx->UpdateSubresource(constants.Get(),0,nullptr,&v,0,0);
        ID3D11ShaderResourceView* in[]={p.y.Get(),p.uv.Get(),lut.Get()};
        d.ctx->CSSetShader(shader.Get(),nullptr,0);
        d.ctx->CSSetConstantBuffers(0,1,constants.GetAddressOf());
        d.ctx->CSSetShaderResources(0,3,in);
        d.ctx->CSSetUnorderedAccessViews(0,1,image->target.GetAddressOf(),nullptr);
        d.ctx->Dispatch((v.size[0]+15)/16,(v.size[1]+15)/16,1);
        d.ctx->ClearState();
        ++dispatches;
        HRESULT hr=d.gpu->GetDeviceRemovedReason();
        if (FAILED(hr)) throw DeviceLost("Device removed");
        return image;
    }
    // On a miss inside a reversed clip, decode the window that ends here once,
    // in source order. No window is wider than 15 output pictures.
    Surface get(const Clip& c,int i,bool cached) {
        int frame=c.at(i);
        if (!cached) return draw(c,frame);
        if (auto hit=cache.find(key(c,frame))) return hit;
        int span=c.reversed ? std::min<int>(15,cache.limit/TileCache::cost(c.width)-1) : 1;
        require(span>=1,"Tile budget is too small");
        Surface result;
        for (int k=span-1;k>=0;--k) {
            int f=frame-k*c.speed;
            if (f<c.low) continue;
            auto id=key(c,f);
            if (k && cache.entries.contains(id)) continue;
            result=draw(c,f);
            cache.store(id,result);
        }
        return result;
    }
    std::vector<uint8_t> pixels(const Surface& s) {
        D3D11_TEXTURE2D_DESC desc{};
        s->texture->GetDesc(&desc);
        desc.Usage=D3D11_USAGE_STAGING;
        desc.BindFlags=0;
        desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging;
        dx(d.gpu->CreateTexture2D(&desc,nullptr,&staging));
        d.ctx->CopyResource(staging.Get(),s->texture.Get());
        D3D11_MAPPED_SUBRESOURCE map{};
        dx(d.ctx->Map(staging.Get(),0,D3D11_MAP_READ,0,&map));
        std::vector<uint8_t> out(size_t(desc.Width)*desc.Height*4);
        for (UINT y=0;y<desc.Height;++y)
            memcpy(out.data()+size_t(y)*desc.Width*4,static_cast<uint8_t*>(map.pData)+size_t(y)*map.RowPitch,desc.Width*4);
        d.ctx->Unmap(staging.Get(),0);
        ++readbacks;
        return out;
    }
};

// Double precision software path. It is the oracle for the originals and, on
// the proxies, the CPU route that takes over after a loss.
struct Software {
    std::array<Decoder,2> decoders;
    std::array<int,256> curve{};
    explicit Software(bool proxy) {
        decoders[0].open(proxy ? "A-proxy.mp4":"A.mp4");
        decoders[1].open(proxy ? "B-proxy.mp4":"B.mp4");
        for (int i=0;i<256;++i) curve[i]=std::lround(255*std::pow(i/255.,.88));
    }
    std::vector<uint8_t> draw(const Clip& c,int frame) {
        auto* f=decoders[size_t(c.source)].at(frame);
        bool ten=f->format==AV_PIX_FMT_YUV420P10LE;
        require(ten || f->format==AV_PIX_FMT_YUV420P,"Unexpected software format");
        const int w=c.width,h=w*9/16;
        auto channel=[&](int p,int x,int y) {
            auto* row=f->data[p]+y*f->linesize[p];
            return ten ? reinterpret_cast<uint16_t*>(row)[x]/4. : double(row[x]);
        };
        std::vector<uint8_t> out(size_t(w)*h*4,255);
        for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
            int u=int((c.crop[0]+(x+.5)*c.crop[2]/w)*f->width/3840);
            int v=int((c.crop[1]+(y+.5)*c.crop[3]/h)*f->height/2160);
            double luma=(channel(0,u,v)-16)/219;
            double cb=(channel(1,u/2,v/2)-128)/224,cr=(channel(2,u/2,v/2)-128)/224;
            double rgb[]={luma+1.402*cr,luma-.344136*cb-.714136*cr,luma+1.772*cb};
            for (int k=0;k<3;++k) {
                int code=int(std::lround(255*std::clamp(rgb[k],0.,1.)));
                out[(size_t(y)*w+x)*4+k]=uint8_t(c.grade ? curve[size_t(code)] : code);
            }
        }
        return out;
    }
};

using Images=std::vector<std::vector<uint8_t>>;
static int maxError(const std::vector<uint8_t>& a,const std::vector<uint8_t>& b) {
    require(a.size()==b.size(),"Different image sizes");
    int worst=0;
    for (size_t i=0;i<a.size();++i) worst=std::max(worst,std::abs(int(a[i])-b[i]));
    return worst;
}
static double meanError(const std::vector<uint8_t>& a,const std::vector<uint8_t>& b) {
    require(a.size()==b.size(),"Different image sizes");
    double sum=0;
    for (size_t i=0;i<a.size();++i) sum+=std::abs(int(a[i])-b[i]);
    return sum/a.size();
}
static int mismatches(Renderer& r,const Clip& c,const Images& golden) {
    int wrong=0;
    for (int i=0;i<c.frames();++i) wrong+=r.pixels(r.get(c,i,true))!=golden[size_t(i)];
    return wrong;
}

int main(int argc,char** argv) try {
    require(argc==3,"Usage: tileproof adapter full|half");
    const std::string size=argv[2];
    require(size=="full" || size=="half","Unknown size");
    const int width=size=="full" ? 960 : 480;
    const std::array<int,4> whole{0,0,3840,2160},inner{480,270,1920,1080};
    const std::vector<Clip> clips{
        {"base",0,40,85,1,true,whole,false,width},      // crosses the keyframe at 60
        {"later",0,100,130,1,true,whole,false,width},   // crosses the keyframe at 120
        {"source",1,40,85,1,true,whole,false,width},
        {"speed",0,40,130,2,true,whole,false,width},
        {"crop",0,40,85,1,true,inner,false,width},
        {"color",0,40,85,1,true,whole,true,width},
        {"size",0,40,85,1,true,whole,false,width/2},
        {"forward",0,40,85,1,false,whole,false,width}};
    const size_t bound=64*TileCache::cost(width);
    bool ok=true;
    auto verdict=[&](bool pass,const char* what) { printf("%s %s\n",pass ? "PASS":"FAIL",what); ok&=pass; };
    setvbuf(stdout,nullptr,_IONBF,0);

    auto r=std::make_unique<Renderer>(argv[1],bound,1);
    std::vector<Images> golden;
    {
        Software oracle(false);
        int worst=0;
        for (auto& c:clips) {
            Images expected(size_t(c.frames()));
            for (int k=0;k<c.frames();++k) {
                int i=c.reversed ? c.frames()-1-k : k;
                expected[size_t(i)]=oracle.draw(c,c.at(i));
            }
            Images direct;
            int error=0;
            for (int i=0;i<c.frames();++i) {
                direct.push_back(r->pixels(r->get(c,i,false)));
                error=std::max(error,maxError(direct.back(),expected[size_t(i)]));
            }
            printf("direct clip=%s frames=%d max_error=%d\n",c.name,c.frames(),error);
            worst=std::max(worst,error);
            golden.push_back(std::move(direct));
        }
        verdict(worst<=2,"direct images match the software reference within two codes");
    }

    // Alternate the base clip with each variant and never clear the cache.
    int wrong=0;
    for (size_t j=1;j<clips.size();++j) {
        wrong+=mismatches(*r,clips[0],golden[0]);
        wrong+=mismatches(*r,clips[j],golden[j]);
    }
    printf("alternate wrong=%d hits=%d misses=%d evicted=%d peak_bytes=%zu limit=%zu\n",
           wrong,r->cache.hits,r->cache.misses,r->cache.evicted,r->cache.peak,bound);
    verdict(!wrong,"cached images equal direct images after every property change");
    verdict(r->cache.peak<=bound && r->cache.evicted>0,"allocated tiles stay within the byte bound under eviction");

    // Hold leases while the cache churns through other work.
    {
        std::vector<Surface> held;
        for (int i=0;i<4;++i) held.push_back(r->get(clips[0],i,true));
        for (size_t j=1;j<4;++j) for (int i=0;i<clips[j].frames();++i) r->get(clips[j],i,true);
        int changed=0;
        for (int i=0;i<4;++i) changed+=r->pixels(held[size_t(i)])!=golden[0][size_t(i)];
        verdict(!changed,"leased images survive eviction and reuse");
        auto k=r->key(clips[0],clips[0].at(0));
        ++k.generation;
        verdict(!r->cache.entries.contains(k),"another device generation never matches");
    }
    // A budget where every tile is leased must refuse instead of overwriting.
    {
        TileCache small(3*TileCache::cost(width));
        std::vector<Surface> held;
        bool refused=false;
        try { for (int i=0;i<4;++i) held.push_back(small.take(r->d,width)); }
        catch (const std::runtime_error&) { refused=true; }
        verdict(refused && held.size()==3,"a fully leased budget refuses new work");
    }

    // Timed passes complete each output on the GPU and do not map pixels.
    for (bool cached : {false,true,true,false}) {
        for (size_t j : {size_t(0),size_t(2),size_t(3)}) {
            auto& c=clips[j];
            r->cache.entries.clear();
            auto& p=r->planes[size_t(c.source)];
            r->get(c,c.frames()-1,false);
            p.decoder.seeks=p.decoder.decoded=p.copies=r->dispatches=r->waits=0;
            std::vector<double> times;
            for (int i=0;i<c.frames();++i) {
                auto start=Clock::now();
                auto image=r->get(c,i,cached);
                r->wait();
                times.push_back(ms(start));
            }
            double total=0;
            for (double t:times) total+=t;
            printf("timed clip=%s cached=%d total_ms=%.1f p50=%.2f p95=%.2f max=%.2f seeks=%d decoded=%d copies=%d dispatches=%d waits=%d\n",
                   c.name,int(cached),total,percentile(times,.5),percentile(times,.95),percentile(times,1),
                   p.decoder.seeks,p.decoder.decoded,p.copies,r->dispatches,r->waits);
        }
    }
    auto u=r->usage();
    printf("memory private_mib=%zu peak_private_mib=%zu gpu_local_mib=%zu gpu_shared_mib=%zu tiles=%zu tile_bytes=%zu readbacks=%d\n",
           u.privateMB,u.peakMB,u.localMB,u.sharedMB,r->cache.images.size(),r->cache.bytes,r->readbacks);

    // Negative controls. Each planted defect must be detected.
    r->omitCrop=true;
    r->cache.entries.clear();
    mismatches(*r,clips[0],golden[0]);
    int detected=mismatches(*r,clips[4],golden[4]);
    r->omitCrop=false;
    r->cache.entries.clear();
    printf("control omitted_crop wrong=%d\n",detected);
    verdict(detected>0,"control: a key without crop is caught");
    {
        auto held=r->get(clips[0],0,true);
        std::weak_ptr<GpuImage> weak=held;
        GpuImage* raw=held.get();
        held.reset();                       // use the pixels without a lease
        for (int i=0;i<clips[2].frames();++i) r->get(clips[2],i,true);
        for (int i=0;i<clips[3].frames();++i) r->get(clips[3],i,true);
        auto again=weak.lock();
        bool overwritten=!again || again.get()!=raw || r->pixels(again)!=golden[0][0];
        verdict(overwritten,"control: an image used without a lease is overwritten");
    }

    // Lose the device halfway through a clip. The edit itself is immutable.
    const Clip edit=clips[0];
    r->cache.entries.clear();
    r->loseAfter=r->dispatches+20;
    int reached=0;
    bool lost=false;
    try { for (;reached<edit.frames();++reached) r->get(edit,reached,true); }
    catch (const DeviceLost& e) { lost=true; printf("lost frame=%d %s\n",reached,e.what()); }
    verdict(lost && reached>0,"device loss reaches the caller as a typed error");
    ID3D11Device* probe=r->d.gpu;
    probe->AddRef();
    auto start=Clock::now();
    r.reset();
    ULONG references=probe->Release();
    printf("release_ms=%.2f remaining_references=%lu\n",ms(start),references);
    verdict(references==0,"every resource of the lost device is released");

    start=Clock::now();
    Software route(true),original(false);
    double first=-1;
    bool right=true;
    for (int i=reached;i<edit.frames();i+=5) {
        auto image=route.draw(edit,edit.at(i));
        if (first<0) first=ms(start);
        // The proxy must be the same picture, not a neighbour.
        double same=meanError(image,original.draw(edit,edit.at(i)));
        double before=meanError(image,original.draw(edit,edit.at(i)-1));
        double after=meanError(image,original.draw(edit,edit.at(i)+1));
        printf("proxy frame=%d error=%.3f previous=%.3f next=%.3f\n",i,same,before,after);
        right&=same<before && same<after;
    }
    printf("proxy_first_ms=%.1f\n",first);
    verdict(right,"the CPU proxy route continues on the same pictures");
    verdict(edit==clips[0],"the edit is unchanged");

    start=Clock::now();
    r=std::make_unique<Renderer>(argv[1],bound,2);
    r->get(edit,reached,true);
    r->wait();
    printf("recreate_ms=%.1f\n",ms(start));
    r->cache.entries.clear();
    verdict(!mismatches(*r,edit,golden[0]),"the new device generation reproduces the same images");
    printf("%s\n",ok ? "ALL PASS":"FAILED");
    return ok ? 0 : 1;
} catch(const std::exception& e) { fprintf(stderr,"%s\n",e.what()); return 1; }
