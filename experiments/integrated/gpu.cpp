// SPDX-License-Identifier: GPL-3.0-only
#include "gpu.hpp"
#include <numeric>
#include "reference.hpp"

int main(int argc,char** argv) try {
    require(argc==4,"Usage: gpu adapter full|half smoke|validate|stress|reverse|warm|checkwarm|seek|tiles|checktiles|checkstandby");
    std::string mode=argv[2],job=argv[3];
    require(mode=="full" || mode=="half","Bad size");
    Device d;
    d.open(argv[1]);
    protectDevice(d);
    GpuEngine engine(d,mode=="full" ? 3840:1920);
    Plan plan;
    plan.roll=-8;
    if (job=="seek") {
        for (auto n : {179,59,118,120,119,178,180,60,58,0}) {
            engine.a.read(d,n);
            engine.b.read(d,n);
            d.wait();
            require(engine.a.decoder.last==n && engine.b.decoder.last==n,"Incorrect seek");
        }
        printf("20 exact seeks, retries=%d\n",engine.a.decoder.retries+engine.b.decoder.retries);
        return 0;
    }
    if (job=="warm" || job=="checkwarm") {
        auto t=Clock::now();
        engine.prepareReverse();
        d.wait();
        printf("prepare_ms=%.3f tiles=%zu\n",ms(t),engine.reverse.decoded.size());
    }
    if (job=="tiles" || job=="checktiles") {
        auto t=Clock::now();
        engine.prepareTiles();
        d.wait();
        printf("prepare_ms=%.3f\n",ms(t));
    }
    if (job=="validate" || job=="checkwarm" || job=="checktiles") {
        verify(engine,plan);
        return 0;
    }
    if (job=="checkstandby") {
        // Play two loops with and without prepared streams at 30 fps pace.
        // Every output must be identical, including both sides of each jump.
        GpuEngine plain(d,engine.width);
        engine.enableStandby(true);
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width=engine.width;
        desc.Height=desc.Width*9/16;
        desc.MipLevels=desc.ArraySize=desc.SampleDesc.Count=1;
        desc.Format=DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.Usage=D3D11_USAGE_STAGING;
        desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
        ComPtr<ID3D11Texture2D> staging[2];
        for (auto& s:staging) dx(d.gpu->CreateTexture2D(&desc,nullptr,&s));
        int wrong=0;
        for (int i=0;i<720;++i) {
            GpuEngine* both[]={&engine,&plain};
            D3D11_MAPPED_SUBRESOURCE map[2]{};
            for (int k=0;k<2;++k) {
                auto image=both[k]->render(i%length,plan);
                d.ctx->CopyResource(staging[k].Get(),image->texture.Get());
                dx(d.ctx->Map(staging[k].Get(),0,D3D11_MAP_READ,0,&map[k]));
            }
            bool same=true;
            for (UINT y=0;y<desc.Height && same;++y)
                same=!memcmp(static_cast<char*>(map[0].pData)+size_t(y)*map[0].RowPitch,
                             static_cast<char*>(map[1].pData)+size_t(y)*map[1].RowPitch,size_t(desc.Width)*4);
            for (auto& s:staging) d.ctx->Unmap(s.Get(),0);
            if (!same) { ++wrong; printf("different frame=%d\n",i); }
        }
        int used=0;
        for (auto* s:{engine.nextA.get(),engine.nextB.get(),engine.nextC.get()}) {
            printf("standby used=%d late=%d failed=%d\n",s->used,s->late,s->failed);
            used+=s->used;
        }
        printf("compared=720 wrong=%d\n",wrong);
        require(!wrong && used>20,"Prepared streams changed the output or were not exercised");
        return 0;
    }
    if (job=="smoke") {
        for (auto n : {0,1,2,51,75}) {
            auto image=engine.render(n,plan);
            d.wait();
            dx(d.gpu->GetDeviceRemovedReason());
            printf("Rendered %d at %d\n",n,image->width);
        }
        return 0;
    }
    require(job=="stress" || job=="warm" || job=="tiles" || job=="reverse","Bad GPU job");
    auto name=job+"-gpu"+argv[1]+"-"+mode+".csv";
    std::unique_ptr<FILE,decltype(&fclose)> log(fopen(name.c_str(),"wb"),fclose);
    require(log!=nullptr,"Cannot open measurements");
    fprintf(log.get(),"pass,cached,frame,ms,overlay_seeks,overlay_decoded,overlay_copies\n");
    engine.render(0,plan);
    d.wait();
    for (int pass=0;pass<(job!="reverse"?1:4);++pass) {
        bool cached=job!="reverse" || pass==1 || pass==2;
        if (job=="reverse") engine.render(179,plan);
        d.wait();
        auto& decoder=engine.c.decoder;
        decoder.seeks=decoder.decoded=engine.c.copies=0;
        std::vector<double> times;
        for (int i=job!="reverse"?0:180;i<(job!="reverse"?360:195);i++) {
            auto start=Clock::now();
            auto result=engine.render(i,plan,true,cached);
            d.wait();
            dx(d.gpu->GetDeviceRemovedReason());
            double dt=ms(start);
            fprintf(log.get(),"%d,%d,%d,%.6f,%d,%d,%d\n",pass,int(cached),i,dt,decoder.seeks,decoder.decoded,engine.c.copies);
            times.push_back(dt);
        }
        double total=std::accumulate(times.begin(),times.end(),0.);
        printf("%s pass=%d cache=%d total_ms=%.2f fps=%.2f p50=%.3f p95=%.3f p99=%.3f seeks=%d decoded=%d copies=%d tiles=%zu outputs=%zu\n",
               name.c_str(),pass,int(cached),total,times.size()*1000/total,percentile(times,.5),
               percentile(times,.95),percentile(times,.99),decoder.seeks,decoder.decoded,engine.c.copies,
               engine.small.images.size(),engine.output.images.size());
        if (job=="reverse") require(decoder.seeks==(cached ? 1:15),"Unexpected seek count");
        if (job=="tiles") require(engine.c.copies==0 && decoder.decoded==0,"Unplanned overlay decode");
        fflush(log.get());
        fflush(stdout);
    }
    require(!ferror(log.get()),"GPU log write failed");
    return 0;
} catch(const std::exception& e) { fprintf(stderr,"%s\n",e.what()); return 1; }
