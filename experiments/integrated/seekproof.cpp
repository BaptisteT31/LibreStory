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
    // Leaving a GOP two pictures before its end is what queues a stale picture.
    // Targets stay late in the file, so a restart costs work proportional to it.
    Scenario leave{"leave-gop",{}};
    for (size_t i=std::max<size_t>(1,first);i<anchors.size();++i)
        if (int n=anchors[i]-2;n>=6) { leave.requests.push_back(n); leave.requests.push_back(n-5); }
    if (!leave.requests.empty()) all.push_back(leave);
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

// Only these generated inputs satisfy the exact zero-origin CFR contract.
static bool indexed(const std::string& stem) {
    return stem!="A" && stem!="B" && stem!="LONG" && stem!="OPEN";
}

static void expect(SeekError::Kind kind,const char* label,const std::function<void()>& run) {
    try { run(); }
    catch (const SeekError& e) {
        if (e.kind!=kind) throw;
        printf("fault %s: %s\n",label,e.what());
        return;
    }
    throw std::runtime_error(std::string("No error for ")+label);
}

// Every terminal condition is explicit, and the decoder recovers afterwards.
static void faults(const std::string& path,const std::string& stem,AVBufferRef* device) {
    SequentialMap reference(path.c_str());
    Decoder d;
    d.open(path.c_str(),device,1,indexed(stem));
    const int end=d.count-1;
    auto exact=[&](int n) {
        auto pts=reference.times.at(size_t(n));
        auto* f=d.at(n);
        require(f->best_effort_timestamp==pts && digest(f)==reference.images.at(pts),"Wrong image after a fault");
    };
    exact(end/2);
    expect(SeekError::Range,"past-end",[&]{d.at(end+1);});
    expect(SeekError::Range,"negative",[&]{d.at(-1);});
    exact(end/2);
    for (int i=0;i<20;++i) {
        int calls=0;
        // The late target can sit only a few pictures into its GOP.
        d.cancelled=[&]{return ++calls>(i%2 ? i : i/5);};
        expect(SeekError::Cancelled,"cancelled",[&]{d.at(i%2 ? 40:end-5);});
        d.cancelled=nullptr;
        exact(i%2 ? end/3 : 45);
    }
    d.limits.frames=3;
    expect(SeekError::Frames,"frame-limit",[&]{d.at(40);});
    d.limits={};
    exact(40);
    d.limits.milliseconds=0;
    expect(SeekError::Time,"time-limit",[&]{d.at(end-20);});
    d.limits={};
    exact(end-20);
    // An indexed time with no picture must not look like a late seek.
    d.times=reference.times;
    d.times[30]+=1;
    expect(SeekError::Timestamp,"absent-target",[&]{d.at(30);});
    d.times.back()+=1;
    expect(SeekError::End,"end-of-stream",[&]{d.at(end);});
    d.times=reference.times;
    exact(end);
    exact(30);
    printf("verdict=pass mode=faults\n");
}

int main(int argc,char** argv) try {
    require(argc>=4,"Usage: seekproof cpu|cpu1|adapter file identity|strict|faults|unsupported|cold [bounded|skip|restart] [scenario]");
    std::string adapter=argv[1],path=argv[2],job=argv[3],policy=argc>4 ? argv[4] : "bounded",only=argc>5 ? argv[5] : "";
    require(job=="identity" || job=="strict" || job=="faults" || job=="unsupported" || job=="cold","Bad verdict mode");
    require(policy=="bounded" || policy=="restart" || policy=="skip","Bad policy");
    auto stem=path.substr(0,path.find_last_of('.'));
    std::unique_ptr<Device> device;
    if (!adapter.starts_with("cpu")) {
        device=std::make_unique<Device>();
        device->open(adapter.c_str());
    }
    auto* hardware=device ? device->ref : nullptr;
    if (job=="unsupported") {
        Decoder d;
        expect(SeekError::Timestamp,"unsupported-input",[&]{d.open(path.c_str(),hardware,4,true);});
        printf("verdict=pass mode=unsupported\n");
        return 0;
    }
    if (job=="faults") { faults(path,stem,hardware); return 0; }
    auto start=Clock::now();
    SequentialMap reference(path.c_str());
    printf("reference file=%s frames=%zu keys=%zu ms=%.0f\n",path.c_str(),reference.times.size(),reference.keys.size(),ms(start));
    if (job=="cold") {
        // Fresh demuxer and decoder for each seeded target. File cache is warm.
        std::mt19937 random(7);
        std::vector<double> times;
        for (int i=0;i<40;++i) {
            int n=int(random()%unsigned(reference.times.size()));
            Decoder d;
            d.skipDisposable=policy=="skip";
            auto t=Clock::now();
            d.open(path.c_str(),hardware,adapter=="cpu1" ? 1 : 4,indexed(stem));
            auto* f=d.at(n);
            if (device) device->wait();
            times.push_back(ms(t));
            require(digest(f)==reference.images.at(reference.times.at(size_t(n))),"Wrong cold image");
        }
        printf("verdict=pass mode=cold policy=%s opens=40 p50=%.2f p95=%.2f p99=%.2f\n",policy.c_str(),percentile(times,.5),
               percentile(times,.95),percentile(times,.99));
        return 0;
    }
    auto name="seekproof-"+adapter+"-"+stem+"-"+policy+(only.empty() ? "" : "-"+only)+".csv";
    std::unique_ptr<FILE,decltype(&fclose)> log(fopen(name.c_str(),"wb"),fclose);
    require(log!=nullptr,"Cannot open measurements");
    fprintf(log.get(),"scenario,step,previous,frame,ms,seeks,decoded,retries,stale,match\n");
    // One extra landing is legitimate for the leading pictures of an open GOP.
    // Decoding must stay within the GOP that holds the target and the one before.
    size_t gop=0,keyAt=0;
    for (size_t i=0;i<=reference.times.size();++i)
        if (i==reference.times.size() || std::binary_search(reference.keys.begin(),reference.keys.end(),reference.times[i])) {
            gop=std::max(gop,i-keyAt);
            keyAt=i;
        }
    const int ceiling=int(2*gop+16);
    int wrong=0,checked=0,retries=0,stale=0,ran=0,excess=0;
    for (auto& scenario:scenarios(reference)) {
        if (!only.empty() && scenario.name!=only) continue;
        ++ran;
        Decoder decoder;
        decoder.recovery=policy=="restart" ? Recovery::Restart : Recovery::Bounded;
        decoder.skipDisposable=policy=="skip";
        auto opened=Clock::now();
        decoder.open(path.c_str(),hardware,adapter=="cpu1" ? 1 : 4,indexed(stem));
        double openMs=ms(opened);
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
            excess+=decoder.retries-r>int(reference.leading.count(pts)) || decoder.decoded-f>ceiling;
            if (decoder.seeks!=s) { times.push_back(dt); work.push_back(decoder.decoded-f); }
            fprintf(log.get(),"%s,%zu,%d,%d,%.4f,%d,%d,%d,%d,%d\n",scenario.name.c_str(),i,previous,n,dt,
                    decoder.seeks-s,decoder.decoded-f,decoder.retries-r,decoder.stale-o,int(match));
            previous=n;
        }
        printf("%s open_ms=%.1f requests=%zu wrong=%d seeks=%d retries=%d stale=%d sought_p50=%.2f p95=%.2f p99=%.2f max_decoded=%d\n",
               scenario.name.c_str(),openMs,scenario.requests.size(),bad,decoder.seeks,decoder.retries,decoder.stale,
               percentile(times,.5),percentile(times,.95),percentile(times,.99),
               work.empty() ? 0 : *std::max_element(work.begin(),work.end()));
        fflush(stdout);
        wrong+=bad;
        retries+=decoder.retries;
        stale+=decoder.stale;
    }
    require(ran>0,"Unknown scenario for this input");
    require(fflush(log.get())==0 && !ferror(log.get()),"Measurement write failed");
    bool ok=wrong==0 && (job=="identity" || excess==0);
    printf("verdict=%s mode=%s policy=%s checked=%d wrong=%d replays=%d stale=%d excess=%d leading=%zu ceiling=%d\n",ok ? "pass":"fail",job.c_str(),policy.c_str(),checked,wrong,retries,stale,excess,reference.leading.size(),ceiling);
    return ok ? 0 : 2;
} catch(const std::exception& e) { fprintf(stderr,"%s\n",e.what()); return 1; }
