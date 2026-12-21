// SPDX-License-Identifier: GPL-3.0-only
#include "decode.hpp"
#include <d3d11.h>
#include <wrl/client.h>
#include <memory>
#include <cstring>
extern "C" {
#include <libavutil/hwcontext_d3d11va.h>
}
using Microsoft::WRL::ComPtr;

static void dx(HRESULT hr) {
    if (FAILED(hr)) throw std::runtime_error("D3D error "+std::to_string(hr));
}
struct Device {
    AVBufferRef* ref = nullptr;
    ID3D11Device* gpu;
    ID3D11DeviceContext* ctx;
    ComPtr<ID3D11Query> done;
    ~Device() { av_buffer_unref(&ref); }
    void open(const char* index) {
        check(av_hwdevice_ctx_create(&ref,AV_HWDEVICE_TYPE_D3D11VA,index,nullptr,0));
        auto* hw = reinterpret_cast<AVHWDeviceContext*>(ref->data);
        auto* d = static_cast<AVD3D11VADeviceContext*>(hw->hwctx);
        gpu = d->device;
        ctx = d->device_context;
        ComPtr<IDXGIDevice> dev;
        ComPtr<IDXGIAdapter> adapter;
        DXGI_ADAPTER_DESC desc{};
        dx(gpu->QueryInterface(IID_PPV_ARGS(&dev)));
        dx(dev->GetAdapter(&adapter));
        dx(adapter->GetDesc(&desc));
        printf("adapter=%s vendor=%04x device=%04x\n",index,desc.VendorId,desc.DeviceId);
        D3D11_QUERY_DESC query{D3D11_QUERY_EVENT,0};
        dx(gpu->CreateQuery(&query,&done));
    }
    void wait() const {
        ctx->End(done.Get());
        ctx->Flush();
        auto start=Clock::now();
        HRESULT hr;
        while ((hr=ctx->GetData(done.Get(),nullptr,0,0))==S_FALSE) {
            require(ms(start)<3000,"D3D timeout");
            YieldProcessor();
        }
        dx(hr);
    }
    ComPtr<ID3D11Texture2D> texture(DXGI_FORMAT format, bool staging=false) const {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=3840;
        desc.Height=2160;
        desc.ArraySize=desc.MipLevels=desc.SampleDesc.Count=1;
        desc.Format=format;
        desc.Usage=staging ? D3D11_USAGE_STAGING : D3D11_USAGE_DEFAULT;
        desc.CPUAccessFlags=staging ? D3D11_CPU_ACCESS_READ : 0;
        ComPtr<ID3D11Texture2D> t;
        dx(gpu->CreateTexture2D(&desc,nullptr,&t));
        return t;
    }
};

// Independently pack the planar CPU reference into DXGI NV12 or P010.
template<typename T> void pack(const AVFrame* f, T* out) {
    auto line = [&](int p,int y) { return reinterpret_cast<const T*>(f->data[p]+f->linesize[p]*y); };
    constexpr int shift=sizeof(T)==2 ? 6 : 0;
    for (int y=0;y<2160;y++) {
        auto* src=line(0,y);
        for (int x=0;x<3840;x++) *out++=T(src[x]<<shift);
    }
    for (int y=0;y<1080;y++) {
        auto* u=line(1,y);
        auto* v=line(2,y);
        for (int x=0;x<1920;x++) {
            *out++=T(u[x]<<shift);
            *out++=T(v[x]<<shift);
        }
    }
}

static void test(Device& device, std::string file,std::string label) {
    Decoder cpu,hw;
    cpu.open(file.c_str());
    hw.open(file.c_str(),device.ref);
    bool ten = cpu.codec->pix_fmt==AV_PIX_FMT_YUV420P10LE;
    auto format=ten ? DXGI_FORMAT_P010 : DXGI_FORMAT_NV12;
    int pitch=3840*(ten ? 2 : 1);
    auto local=device.texture(format);
    auto upload=device.texture(format);
    auto staging=device.texture(format,true);
    auto* ctx=device.ctx;
    std::vector<uint8_t> reference(pitch*3240), bytes(reference.size());
    std::vector<double> copy, download, send;
    std::unique_ptr<FILE,decltype(&fclose)> log(fopen((label+".csv").c_str(),"wb"),fclose);
    require(log!=nullptr,"Cannot open measurements");
    fprintf(log.get(),"frame,local_ms,readback_ms,upload_ms\n");
    auto read = [&](ID3D11Texture2D* src) {
        ctx->CopyResource(staging.Get(),src);
        D3D11_MAPPED_SUBRESOURCE m{};
        dx(ctx->Map(staging.Get(),0,D3D11_MAP_READ,0,&m));
        for (int y=0;y<3240;y++)
            memcpy(bytes.data()+y*pitch,static_cast<uint8_t*>(m.pData)+y*m.RowPitch,pitch);
        ctx->Unmap(staging.Get(),0);
    };
    for (int n=0;n<100;n++) {
        auto* sw=cpu.at(n);
        require(sw->width==3840 && sw->height==2160 &&
                sw->format==(ten ? AV_PIX_FMT_YUV420P10LE : AV_PIX_FMT_YUV420P),"Unexpected CPU format");
        if (ten) pack(sw,reinterpret_cast<uint16_t*>(reference.data()));
        else pack(sw,reference.data());
        auto* f=hw.at(n);
        require(f->format==AV_PIX_FMT_D3D11,"Software fallback");
        auto* tex=reinterpret_cast<ID3D11Texture2D*>(f->data[0]);
        UINT slice=UINT(reinterpret_cast<uintptr_t>(f->data[1]));
        D3D11_TEXTURE2D_DESC desc{};
        tex->GetDesc(&desc);
        require(desc.Format==format && desc.MipLevels==1 && slice<desc.ArraySize,"Unexpected DXGI source");
        D3D11_BOX visible{0,0,0,3840,2160,1};
        device.wait();
        auto start=Clock::now();
        ctx->CopySubresourceRegion(local.Get(),0,0,0,0,tex,slice,&visible);
        device.wait();
        auto a=ms(start);
        start=Clock::now();
        read(local.Get());
        auto b=ms(start);
        require(bytes==reference,"Hardware decode or copy mismatch");
        start=Clock::now();
        ctx->UpdateSubresource(upload.Get(),0,nullptr,bytes.data(),pitch,0);
        device.wait();
        auto c=ms(start);
        std::fill(bytes.begin(),bytes.end(),0);
        read(upload.Get());
        require(bytes==reference,"Upload mismatch");
        if (n>=10) {
            fprintf(log.get(),"%d,%.6f,%.6f,%.6f\n",n,a,b,c);
            copy.push_back(a);
            download.push_back(b);
            send.push_back(c);
        }
    }
    require(fflush(log.get())==0 && !ferror(log.get()),"Cannot write measurements");
    printf("%s bytes=%zu verified=100 median/p95(ms) local %.3f/%.3f read %.3f/%.3f upload %.3f/%.3f\n",
           label.c_str(),bytes.size(),percentile(copy,.5),percentile(copy,.95),
           percentile(download,.5),percentile(download,.95),percentile(send,.5),percentile(send,.95));
}
int main(int argc,char** argv) try {
    require(argc==2,"Usage: transfer adapter_index");
    Device d;
    d.open(argv[1]);
    for (auto file : {"A","B"})
        test(d,std::string(file)+".mp4",std::string("gpu-")+argv[1]+"-"+file);
    return 0;
} catch(const std::exception& e) { fprintf(stderr,"%s\n",e.what()); return 1; }
