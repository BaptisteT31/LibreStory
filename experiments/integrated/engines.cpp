// SPDX-License-Identifier: GPL-3.0-only
// Evaluate one immutable plan with persistent native FFmpeg and persistent MLT.
// Each engine stays open. Images carry their frame number, audio is seeded PCM.
#include "decode.hpp"
#include <windows.h>
#include <psapi.h>
#include <atomic>
#include <memory>
#include <random>
extern "C" {
#include <framework/mlt.h>
}

constexpr int W=1280,H=720,sourceFrames=900,spf=1600;

// Half-open source ranges. A negative speed plays the range backwards.
struct Segment { int start,length,source,speed; int fade; };
struct Sequence { std::vector<Segment> parts; int length=0; };

static Sequence shared() {
    // cut, cut with a ten-frame dissolve into the next clip, gap, reverse, cut
    Sequence s;
    s.parts={{0,120,30,1,0},{120,100,600,1,10},{210,100,200,1,0},{330,50,450,-1,0},{380,120,0,1,0}};
    s.length=500; // [310,330) is empty
    return s;
}

struct Output { std::vector<uint8_t> luma; std::vector<int16_t> pcm; };

static size_t privateMiB() {
    PROCESS_MEMORY_COUNTERS_EX c{};
    require(GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&c),sizeof c),"Memory counters");
    return c.PrivateUsage/1048576;
}

struct Engine {
    virtual ~Engine()=default;
    virtual void render(int n,Output& out)=0;
};

struct Pcm {
    AVFormatContext* file=nullptr;
    AVPacket* packet=av_packet_alloc();
    int stream=-1;
    int64_t base=-1;
    std::vector<int16_t> window;
    explicit Pcm(const char* path) {
        check(avformat_open_input(&file,path,nullptr,nullptr));
        check(avformat_find_stream_info(file,nullptr));
        stream=av_find_best_stream(file,AVMEDIA_TYPE_AUDIO,-1,-1,nullptr,0);
        check(stream);
        auto* p=file->streams[stream]->codecpar;
        require(p->codec_id==AV_CODEC_ID_PCM_S16LE && p->ch_layout.nb_channels==2 && p->sample_rate==48000,"PCM fixture expected");
    }
    ~Pcm() { av_packet_free(&packet); avformat_close_input(&file); }
    void read(int64_t from,int count,int16_t* out) {
        if (base<0 || from<base || from>base+int64_t(window.size()/2)+48000) {
            check(av_seek_frame(file,stream,av_rescale_q(from,{1,48000},file->streams[stream]->time_base),AVSEEK_FLAG_BACKWARD));
            window.clear();
            base=-1;
        }
        while (base<0 || base+int64_t(window.size()/2)<from+count) {
            check(av_read_frame(file,packet));
            if (packet->stream_index==stream) {
                if (base<0) base=av_rescale_q(packet->pts,file->streams[stream]->time_base,{1,48000});
                auto* data=reinterpret_cast<int16_t*>(packet->data);
                window.insert(window.end(),data,data+packet->size/2);
            }
            av_packet_unref(packet);
        }
        require(from>=base,"Audio seek landed late");
        memcpy(out,window.data()+2*(from-base),size_t(count)*4);
        if (window.size()>96000*2) { // Bound retained samples to two seconds.
            auto drop=std::min<int64_t>(from-base,int64_t(window.size()/2)-48000);
            if (drop>0) { window.erase(window.begin(),window.begin()+2*drop); base+=drop; }
        }
    }
};

struct Native : Engine {
    const Sequence& plan;
    // One reader per overlapping role, so a dissolve never thrashes a decoder.
    Decoder video[2];
    Pcm audio{"INDEX.mov"};
    std::vector<std::vector<uint8_t>> window;
    int windowStart=-1;
    explicit Native(const Sequence& p,std::function<bool()> cancelled={}) : plan(p) {
        for (auto& d:video) { d.open("INDEX.mov"); d.skipDisposable=true; d.cancelled=cancelled; }
    }
    static void copy(const AVFrame* f,std::vector<uint8_t>& out) {
        out.resize(W*H);
        for (int y=0;y<H;++y) memcpy(out.data()+y*W,f->data[0]+y*f->linesize[0],W);
    }
    void picture(const Segment& s,int slot,int n,std::vector<uint8_t>& out) {
        int k=n-s.start;
        if (s.speed>0) { copy(video[slot].at(s.source+k),out); return; }
        int target=s.source+s.length-1-k;
        int low=s.source+(target-s.source)/15*15,high=std::min(low+15,s.source+s.length);
        if (windowStart!=low) {
            windowStart=-1;
            window.clear();
            for (int i=low;i<high;++i) copy(video[slot].at(i),window.emplace_back());
            windowStart=low;
        }
        out=window.at(size_t(target-low));
    }
    void sound(const Segment& s,int n,int16_t* out) {
        int k=n-s.start;
        if (s.speed>0) { audio.read(int64_t(s.source+k)*spf,spf,out); return; }
        audio.read(int64_t(s.source+s.length-1-k)*spf,spf,out);
        for (int i=0,j=spf-1;i<j;++i,--j) for (int c=0;c<2;++c) std::swap(out[2*i+c],out[2*j+c]);
    }
    void render(int n,Output& out) override {
        out.pcm.assign(spf*2,0);
        const Segment* active[2]{};
        int count=0;
        for (auto& s:plan.parts) if (n>=s.start && n<s.start+s.length) active[count++]=&s;
        if (!count) { out.luma.assign(W*H,16); return; }
        int slot=int(active[0]-plan.parts.data())%2;
        picture(*active[0],slot,n,out.luma);
        sound(*active[0],n,out.pcm.data());
        if (count==1) return;
        std::vector<uint8_t> image;
        std::vector<int16_t> pcm(spf*2);
        picture(*active[1],1-slot,n,image);
        sound(*active[1],n,pcm.data());
        int fade=active[0]->fade,at=n-active[1]->start;
        int w=(2*at+1)*128/(2*fade);
        for (size_t i=0;i<image.size();++i) out.luma[i]=uint8_t((out.luma[i]*(128-w)+image[i]*w+64)>>7);
        for (int i=0;i<spf;++i) {
            double t=(at*spf+i+.5)/(fade*spf);
            for (int c=0;c<2;++c) out.pcm[size_t(2*i+c)]=int16_t(std::lround(out.pcm[size_t(2*i+c)]*(1-t)+pcm[size_t(2*i+c)]*t));
        }
    }
};

struct Mlt : Engine {
    mlt_profile profile;
    mlt_playlist list;
    std::vector<mlt_producer> producers;
    mlt_producer open(const char* service) {
        auto p=mlt_factory_producer(profile,nullptr,service);
        require(p,"MLT producer failed");
        producers.push_back(p);
        return p;
    }
    explicit Mlt(const Sequence& plan) {
        profile=mlt_profile_init(nullptr);
        profile->width=W; profile->height=H; profile->frame_rate_num=30; profile->frame_rate_den=1;
        profile->progressive=1; profile->sample_aspect_num=profile->sample_aspect_den=1;
        profile->display_aspect_num=16; profile->display_aspect_den=9; profile->colorspace=709;
        list=mlt_playlist_init();
        mlt_properties_set_data(MLT_PLAYLIST_PROPERTIES(list),"_profile",profile,0,nullptr,nullptr);
        int at=0;
        for (size_t i=0;i<plan.parts.size();++i) {
            auto& s=plan.parts[i];
            // A bare playlist blank has no picture. Black must be a real clip.
            if (s.start>at) {
                require(!mlt_playlist_append_io(list,open("color:0x000000ff"),0,s.start-at-1),"MLT gap");
                at=s.start;
            }
            auto p=open(s.speed>0 ? "avformat:INDEX.mov" : "timewarp:-1:INDEX.mov");
            int in=s.speed>0 ? s.source : sourceFrames-(s.source+s.length);
            require(!mlt_playlist_append_io(list,p,in,in+s.length-1),"MLT append");
            if (i && plan.parts[i-1].fade) {
                auto luma=mlt_factory_transition(profile,"luma",nullptr);
                auto mix=mlt_factory_transition(profile,"mix","-1");
                require(luma && mix,"MLT transitions unavailable");
                int clip=mlt_playlist_count(list)-2;
                require(!mlt_playlist_mix(list,clip,plan.parts[i-1].fade,luma),"MLT mix");
                require(!mlt_playlist_mix_add(list,clip+1,mix),"MLT audio mix");
                mlt_transition_close(luma);
                mlt_transition_close(mix);
            }
            at=s.start+s.length;
        }
    }
    ~Mlt() {
        mlt_playlist_close(list);
        for (auto p:producers) mlt_producer_close(p);
        mlt_profile_close(profile);
    }
    int duration() const { return mlt_producer_get_playtime(MLT_PLAYLIST_PRODUCER(list)); }
    static void pull(mlt_producer producer,int n,Output& out,bool sound=true) {
        mlt_producer_seek(producer,n);
        mlt_frame frame=nullptr;
        require(!mlt_service_get_frame(MLT_PRODUCER_SERVICE(producer),&frame,0) && frame,"MLT frame");
        std::unique_ptr<mlt_frame_s,void(*)(mlt_frame)> held(frame,mlt_frame_close);
        uint8_t* image=nullptr;
        mlt_image_format format=mlt_image_yuv420p;
        int w=W,h=H;
        require(!mlt_frame_get_image(frame,&image,&format,&w,&h,0) && image && format==mlt_image_yuv420p && w==W && h==H,"MLT image");
        out.luma.assign(image,image+W*H);
        if (!sound) return;
        void* data=nullptr;
        mlt_audio_format kind=mlt_audio_s16;
        int rate=48000,channels=2,samples=spf;
        require(!mlt_frame_get_audio(frame,&data,&kind,&rate,&channels,&samples),"MLT audio");
        out.pcm.assign(spf*2,0);
        if (data) {
            require(kind==mlt_audio_s16 && rate==48000 && channels==2 && samples==spf,"MLT audio format");
            memcpy(out.pcm.data(),data,spf*4);
        }
    }
    void render(int n,Output& out) override { pull(MLT_PLAYLIST_PRODUCER(list),n,out); }
};

static int identify(const std::vector<uint8_t>& luma) {
    int id=0;
    for (int bit=0;bit<10;++bit) {
        int sum=0;
        for (int y=60;y<100;y+=8) for (int x=0;x<64;x+=8) sum+=luma[size_t(y*W+bit*128+32+x)];
        id|=(sum/40>125)<<bit;
    }
    return id;
}

struct Verdict { int ids=0,wrongIds=0,gaps=0,wrongGaps=0,pcmFrames=0,wrongPcm=0,reversePcm=0,wrongReversePcm=0,fades=0,wrongFades=0; };

static void verify(const Sequence& plan,int n,const Output& out,const std::vector<int16_t>& pcm,Verdict& v) {
    std::vector<const Segment*> active;
    for (auto& s:plan.parts) if (n>=s.start && n<s.start+s.length) active.push_back(&s);
    if (active.empty()) {
        ++v.gaps;
        v.wrongGaps+=*std::max_element(out.luma.begin(),out.luma.end())>17 ||
                     std::any_of(out.pcm.begin(),out.pcm.end(),[](int16_t s){return s!=0;});
        return;
    }
    if (active.size()==2) {
        // Weights differ by design. Require a blend that lies between both images.
        ++v.fades;
        int a=active[0]->source+n-active[0]->start,b=active[1]->source+n-active[1]->start;
        bool ok=true;
        for (int bit=0;bit<10;++bit) {
            int level=out.luma[size_t(80*W+bit*128+64)],x=a>>bit&1,y=b>>bit&1;
            if (x==y) ok&=std::abs(level-(x ? 210:40))<8;
            else ok&=level>36 && level<214;
        }
        v.wrongFades+=!ok;
        return;
    }
    auto& s=*active[0];
    int k=n-s.start,want=s.speed>0 ? s.source+k : s.source+s.length-1-k;
    ++v.ids;
    v.wrongIds+=identify(out.luma)!=want;
    bool same=true;
    for (int i=0;i<spf && same;++i) for (int c=0;c<2;++c) {
        int64_t at=int64_t(want)*spf+(s.speed>0 ? i : spf-1-i);
        same&=out.pcm[size_t(2*i+c)]==pcm[size_t(2*at+c)];
    }
    if (s.speed>0) { ++v.pcmFrames; v.wrongPcm+=!same; } else { ++v.reversePcm; v.wrongReversePcm+=!same; }
}

static bool run(const char* name,Engine& engine,const Sequence& plan,double openMs,const std::vector<int16_t>& pcm) {
    Verdict v;
    Output out;
    std::vector<double> times,seeks;
    for (int pass=0;pass<3;++pass)
        for (int n=0;n<plan.length;++n) {
            auto t=Clock::now();
            engine.render(n,out);
            if (pass) times.push_back(ms(t));
            verify(plan,n,out,pcm,v);
        }
    std::mt19937 random(9);
    for (int i=0;i<205;++i) {
        int n=int(random()%unsigned(plan.length));
        auto t=Clock::now();
        engine.render(n,out);
        if (i>=5) seeks.push_back(ms(t));
        verify(plan,n,out,pcm,v);
    }
    double total=0;
    for (auto t:times) total+=t;
    printf("%s open_ms=%.1f fps=%.1f frame_p50=%.2f p95=%.2f p99=%.2f max=%.2f random_p50=%.2f p95=%.2f p99=%.2f private_mib=%zu\n",name,openMs,
           1000*double(times.size())/total,percentile(times,.5),percentile(times,.95),percentile(times,.99),percentile(times,1),
           percentile(seeks,.5),percentile(seeks,.95),percentile(seeks,.99),privateMiB());
    printf("%s wrong ids=%d/%d gaps=%d/%d fades=%d/%d pcm=%d/%d reverse_pcm=%d/%d\n",name,v.wrongIds,v.ids,v.wrongGaps,v.gaps,
           v.wrongFades,v.fades,v.wrongPcm,v.pcmFrames,v.wrongReversePcm,v.reversePcm);
    return !v.wrongIds && !v.wrongGaps && !v.wrongFades && !v.wrongPcm && !v.wrongReversePcm;
}

int main(int argc,char** argv) try {
    setvbuf(stdout,nullptr,_IONBF,0);
    require(argc==2,"Usage: engines native|mlt|vfr|cancel");
    std::string job=argv[1];
    std::vector<int16_t> pcm(size_t(sourceFrames)*spf*2);
    std::unique_ptr<FILE,decltype(&fclose)> raw(fopen("index.s16","rb"),fclose);
    require(raw && fread(pcm.data(),2,pcm.size(),raw.get())==pcm.size(),"Regenerate index.s16");
    auto plan=shared();
    bool ok=false;
    if (job=="native") {
        auto t=Clock::now();
        Native engine(plan);
        ok=run("native",engine,plan,ms(t),pcm);
    } else if (job=="mlt") {
        auto t=Clock::now();
        require(mlt_factory_init(getenv("MLT_REPOSITORY")),"MLT repository");
        mlt_log_set_level(MLT_LOG_ERROR);
        double init=ms(t);
        t=Clock::now();
        {
            Mlt engine(plan);
            double openMs=ms(t);
            printf("mlt factory_ms=%.1f duration=%d expected=%d\n",init,engine.duration(),plan.length);
            ok=run("mlt",engine,plan,openMs,pcm) && engine.duration()==plan.length;
        }
        mlt_factory_close();
    } else if (job=="vfr") {
        // Policy: hold the picture whose interval contains the output time.
        Decoder d;
        d.open("INDEXVFR.mkv",nullptr,4,true);
        const auto base=d.file->streams[d.stream]->time_base;
        const int total=int(av_rescale_q(d.times.back()-d.times.front(),base,{1,30}));
        std::vector<int> expected;
        for (int n=0;n<total;++n) {
            auto at=std::partition_point(d.times.begin(),d.times.end(),[&](int64_t t){
                return av_compare_ts(t-d.times.front(),base,n,{1,30})<=0;
            });
            expected.push_back(int(at-d.times.begin())-1);
        }
        int native=0,mlt=0,distant=0;
        std::vector<uint8_t> image;
        for (int n=0;n<total;++n) { Native::copy(d.at(expected[size_t(n)]),image); native+=identify(image)!=expected[size_t(n)]; }
        require(mlt_factory_init(getenv("MLT_REPOSITORY")),"MLT repository");
        mlt_log_set_level(MLT_LOG_ERROR);
        {
            Mlt holder(Sequence{});
            auto p=holder.open("avformat:INDEXVFR.mkv");
            Output out;
            for (int n=0;n<total;++n) {
                Mlt::pull(p,n,out,false);
                int distance=std::abs(identify(out.luma)-expected[size_t(n)]);
                mlt+=distance!=0;
                distant+=distance>1;
            }
            printf("vfr mlt_length=%d expected=%d\n",mlt_producer_get_length(p),total);
        }
        mlt_factory_close();
        printf("vfr outputs=%d native_wrong=%d mlt_different=%d mlt_more_than_one=%d\n",total,native,mlt,distant);
        ok=native==0;
    } else if (job=="cancel") {
        // Native work stops between packets. The MLT pull API used here has no
        // equivalent, so its bound is the slowest complete random frame.
        std::atomic<int64_t> when{0};
        std::vector<double> stops;
        Native engine(plan,[&]{ auto w=when.load(); return w && Clock::now().time_since_epoch().count()>=w; });
        Output out;
        std::mt19937 random(4);
        for (int i=0;i<300;++i) {
            when=0;
            engine.render(int(random()%500),out);
            auto at=Clock::now()+std::chrono::microseconds(random()%20000);
            when=at.time_since_epoch().count();
            try { engine.render(int(random()%500),out); }
            catch (const SeekError& e) {
                if (e.kind!=SeekError::Cancelled) throw;
                stops.push_back(ms(at));
            }
        }
        Verdict v;
        when=0;
        for (int n=0;n<plan.length;++n) { engine.render(n,out); verify(plan,n,out,pcm,v); }
        printf("cancel stops=%zu p50=%.3f p95=%.3f max=%.3f wrong_after=%d\n",stops.size(),percentile(stops,.5),percentile(stops,.95),
               percentile(stops,1),v.wrongIds+v.wrongPcm+v.wrongGaps+v.wrongReversePcm);
        ok=!stops.empty() && percentile(stops,.95)<=100 && !(v.wrongIds+v.wrongPcm+v.wrongGaps+v.wrongReversePcm);
    } else require(false,"Unknown job");
    printf("verdict=%s job=%s\n",ok ? "pass":"fail",job.c_str());
    return ok ? 0:2;
} catch(const std::exception& e) { fprintf(stderr,"%s\n",e.what()); return 1; }
