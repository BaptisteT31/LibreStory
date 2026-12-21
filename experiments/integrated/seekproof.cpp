// SPDX-License-Identifier: GPL-3.0-only
// Compare every sought image with an independent sequential decode, and report
// recovery work separately from correctness.
#include "device.hpp"
#include "angles.hpp"
#include "identity.hpp"
#include "plan.hpp"
#include <random>

struct Scenario { std::string name; std::vector<int> requests; };

static std::vector<Scenario> scenarios(const SequentialMap& map) {
    const int count=int(map.times.size());
    std::vector<int> anchors;
    for (auto pts:map.keys) {
        auto at=std::find(map.times.begin(),map.times.end(),pts);
        if (at!=map.times.end()) anchors.push_back(int(at-map.times.begin()));
    }
    std::vector<Scenario> all;
    all.push_back({"ends",{0,count-1,0,count-1,count-1,0,0}});
    Scenario edges{"boundaries",{}};
    // Cap the work on long inputs, always retaining the last boundaries.
    size_t first=anchors.size()>8 ? anchors.size()-8 : 0;
    for (size_t i=first;i<anchors.size();++i)
        for (int delta:{1,-1,0,2,-2})
            if (int n=anchors[i]+delta;n>=0 && n<count) edges.requests.push_back(n);
    all.push_back(edges);
    if (anchors.size()>1) {
        // Reverse stepping through a late GOP boundary, with repeats.
        Scenario reverse{"reverse",{}};
        for (int n=std::min(count-1,anchors.back()+7);n>=std::max(0,anchors.back()-8);--n) {
            reverse.requests.push_back(n);
            if (n%5==0) reverse.requests.push_back(n);
        }
        all.push_back(reverse);
    }
    std::mt19937 random(20261221);
    Scenario seeded{"seeded",{}};
    for (int i=0;i<200;++i) seeded.requests.push_back(int(random()%unsigned(count)));
    all.push_back(seeded);
    if (count==240) {
        all.push_back({"pair-118-11",{118,11}});
        all.push_back({"pair-194-15",{194,15}});
        // Which distance from the previous GOP boundary leaves extra output?
        Scenario phase{"phase",{}};
        for (int last=100;last<=125;++last) { phase.requests.push_back(last); phase.requests.push_back(11); }
        all.push_back(phase);
        Scenario slot{"slot-before-loop",{}},third{"third-angle-loop",{}},mains{"main-loop",{}};
        for (int i=345;i<375;++i) if (int n=overlayIndex(i%length);n>=0) slot.requests.push_back(n);
        for (int i=0;i<2*length;++i) if (int n=overlayIndex(i%length);n>=0) third.requests.push_back(n);
        for (int i=0;i<2*length;++i) mains.requests.push_back(Plan{}.source(i%length));
        all.push_back(slot);
        all.push_back(third);
        all.push_back(mains);
    }
    return all;
}

int main(int argc,char** argv) try {
    require(argc>=4,"Usage: seekproof cpu|cpu1|adapter file identity|strict [scenario] (trace on one scenario)");
    std::string adapter=argv[1],path=argv[2],job=argv[3],only=argc>4 ? argv[4] : "";
    require(job=="identity" || job=="strict","Bad verdict mode");
    std::unique_ptr<Device> device;
    if (!adapter.starts_with("cpu")) {
        device=std::make_unique<Device>();
        device->open(adapter.c_str());
    }
    auto start=Clock::now();
    SequentialMap reference(path.c_str());
    printf("reference file=%s frames=%zu keys=%zu ms=%.0f\n",path.c_str(),reference.times.size(),reference.keys.size(),ms(start));
    auto stem=path.substr(0,path.find_last_of('.'));
    auto name="seekproof-"+adapter+"-"+stem+(only.empty() ? "" : "-"+only)+".csv";
    std::unique_ptr<FILE,decltype(&fclose)> log(fopen(name.c_str(),"wb"),fclose);
    require(log!=nullptr,"Cannot open measurements");
    fprintf(log.get(),"scenario,step,previous,frame,ms,seeks,decoded,retries,stale,match\n");
    int wrong=0,checked=0,retries=0,stale=0,ran=0;
    for (auto& scenario:scenarios(reference)) {
        if (!only.empty() && scenario.name!=only) continue;
        ++ran;
        Decoder decoder;
        decoder.open(path.c_str(),device ? device->ref : nullptr,adapter=="cpu1" ? 1 : 4);
        require(decoder.count==int(reference.times.size()),"Container and decoded frame counts differ");
        if (!only.empty()) decoder.trace=[](const TraceEvent& e) {
            printf("trace %s a=%lld b=%lld key=%d\n",e.name,(long long)e.a,(long long)e.b,int(e.key));
        };
        std::vector<double> times;
        std::vector<int> work;
        int bad=0,previous=-1;
        for (size_t i=0;i<scenario.requests.size();++i) {
            int n=scenario.requests[i];
            int s=decoder.seeks,f=decoder.decoded,r=decoder.retries,o=decoder.stale;
            auto t=Clock::now();
            auto* frame=decoder.at(n);
            if (device) device->wait();
            double dt=ms(t);
            // Readback and hashing stay outside the timed interval.
            auto pts=reference.times.at(size_t(n));
            bool match=frame->best_effort_timestamp==pts && digest(frame)==reference.images.at(pts);
            bad+=!match;
            ++checked;
            if (decoder.seeks!=s) { times.push_back(dt); work.push_back(decoder.decoded-f); }
            fprintf(log.get(),"%s,%zu,%d,%d,%.4f,%d,%d,%d,%d,%d\n",scenario.name.c_str(),i,previous,n,dt,
                    decoder.seeks-s,decoder.decoded-f,decoder.retries-r,decoder.stale-o,int(match));
            previous=n;
        }
        printf("%s requests=%zu wrong=%d seeks=%d retries=%d stale=%d sought_p50=%.2f p95=%.2f p99=%.2f max_decoded=%d\n",
               scenario.name.c_str(),scenario.requests.size(),bad,decoder.seeks,decoder.retries,decoder.stale,
               percentile(times,.5),percentile(times,.95),percentile(times,.99),
               work.empty() ? 0 : *std::max_element(work.begin(),work.end()));
        fflush(stdout);
        wrong+=bad;
        retries+=decoder.retries;
        stale+=decoder.stale;
    }
    require(ran>0,"Unknown scenario for this input");
    require(fflush(log.get())==0 && !ferror(log.get()),"Measurement write failed");
    bool ok=wrong==0 && (job=="identity" || retries==0);
    printf("verdict=%s mode=%s checked=%d wrong=%d replays=%d stale=%d\n",ok ? "pass":"fail",job.c_str(),checked,wrong,retries,stale);
    return ok ? 0 : 2;
} catch(const std::exception& e) { fprintf(stderr,"%s\n",e.what()); return 1; }
