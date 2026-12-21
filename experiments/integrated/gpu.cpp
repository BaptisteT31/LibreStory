// SPDX-License-Identifier: GPL-3.0-only
#include "gpu.hpp"
#include <numeric>
#include "reference.hpp"

int main(int argc,char** argv) try {
    require(argc==4,"Usage: gpu adapter full|half smoke|validate|stress|reverse|warm|checkwarm|seek|tiles|checktiles");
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
