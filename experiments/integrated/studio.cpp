// SPDX-License-Identifier: GPL-3.0-only
#include "scene.hpp"
#include "layers.hpp"
#include <QGuiApplication>
#include <QQmlContext>
#include <QQuickPaintedItem>
#include <QQuickView>
#include <QTimer>
#include <QFileInfo>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <QFile>
#include <mutex>
#include <optional>
#include <set>
#include <thread>

struct Job { int n, generation; Plan plan; bool third; Clock::time_point asked=Clock::now(); };
// One row per planned frame of an automatic run. Milliseconds since playback.
struct Trace {
    double asked=-1,begin=-1,end=-1,queued=-1,shown=-1,swapped=-1;
    int decoded=0,seeks=0,depth=-1;
};
class Studio : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool layered READ layered CONSTANT)
    Q_PROPERTY(bool third READ third NOTIFY changed)
    Q_PROPERTY(int frame READ frame NOTIFY changed)
    Q_PROPERTY(int roll READ roll NOTIFY changed)
    Q_PROPERTY(bool running READ running NOTIFY changed)
    Q_PROPERTY(bool pip READ pip NOTIFY changed)
    Q_PROPERTY(bool grade READ grade NOTIFY changed)
    Q_PROPERTY(bool muted READ muted NOTIFY changed)
    Q_PROPERTY(QString quality READ quality CONSTANT)
    Q_PROPERTY(QString status READ status NOTIFY changed)
    Q_PROPERTY(QString cost READ cost NOTIFY changed)
    QQuickView& view;
    MonitorBase* monitor = nullptr;
    Device* device=nullptr;
    bool useThird=false, warm=false, tiles=false;
    std::string mode;
    Sound sound;
    Plan plan;
    int cursor=0, origin=0, generation=0, wanted=-1, last=-1, duration=0;
    int ahead=16, preroll=0;
    bool priming=false;
    Clock::time_point playRequest;
    std::deque<Ready> ready;
    int accepted=0, stale=0, replaced=0, stage=0;
    bool playing=false, mute=false, seeking=true, playAfterSeek=false;
    QString error;
    double renderMs=0;
    QTimer timer;
    std::mutex guard;
    std::condition_variable_any wake;
    std::optional<Job> pending;
    // Read by the worker while it decodes. The GUI thread owns the writes.
    std::atomic<int> live{0};
    std::atomic<int64_t> bumped{0};
    std::vector<double> stopMs;
    void bump() {
        bumped.store(Clock::now().time_since_epoch().count());
        live.store(++generation);
    }
    std::jthread worker;
    std::vector<Trace> traces;
    std::string tuning;
    Clock::time_point epoch;
    double since(Clock::time_point t) const { return std::chrono::duration<double,std::milli>(t-epoch).count(); }
    std::set<int> presented;
    std::vector<double> lag;
    QFile swaps;
    std::mutex clockGuard;
    bool recording=false;
    void fail(QString why) {
        error=why;
        fprintf(stderr,"%s\n",qPrintable(error));
        pause();
        if (duration) QCoreApplication::exit(1);
    }
    void request(int n) {
        if (n==wanted) return;
        wanted=n;
        std::lock_guard lock(guard);
        if (pending) ++replaced;
        pending=Job{n,generation,plan,useThird};
        wake.notify_one();
    }
    void show(const Ready& image) {
        last=image.n;
        renderMs=image.cost;
        cursor=last%length;
        monitor->setImage(image);
        if (playing && size_t(last)<traces.size()) traces[size_t(last)].shown=since(Clock::now());
        emit changed();
    }
    // At most one job in flight and one bounded queue per playback generation.
    // Keep the worker away from the audio API and scene graph.
    void fill(int now) {
        int next=ready.empty() ? last+1 : ready.back().n+1;
        if (next>now+ahead || (duration && next>=duration*30)) return;
        if (wanted>=next) return;
        request(std::max(next,now));
    }
    void decode(std::stop_token stop) try {
        std::unique_ptr<Engine> cpu;
        std::unique_ptr<Stress> three;
        std::unique_ptr<GpuEngine> gpu;
        if (device) {
            gpu=std::make_unique<GpuEngine>(*device,mode.ends_with("-half") ? 1920:3840);
            for (auto* plane:{&gpu->a,&gpu->b,&gpu->c}) {
                plane->decoder.recovery=tuning=="restart" ? Recovery::Restart : Recovery::Bounded;
                plane->decoder.skipDisposable=tuning!="restart" && tuning!="bounded";
            }
            if (tuning=="standby") gpu->enableStandby(true);
            if (tiles) {
                auto start=Clock::now();
                gpu->prepareTiles();
                printf("tiles_submit_ms=%.2f\n",ms(start));
            } else if (warm) {
                auto start=Clock::now();
                gpu->prepareReverse();
                printf("reverse_submit_ms=%.2f\n",ms(start));
            }
        }
        else if (layered()) {
            three=std::make_unique<Stress>(mode.substr(6));
            three->cache=true;
        } else cpu=std::make_unique<Engine>(mode);
        std::atomic<int> current{0};
        auto superseded=[&]{ return stop.stop_requested() || live.load()!=current.load(); };
        auto watch=[&](Decoder& d){ d.cancelled=superseded; };
        if (gpu) { watch(gpu->a.decoder); watch(gpu->b.decoder); watch(gpu->c.decoder); }
        if (three) { watch(three->engine.a.decoder); watch(three->engine.b.decoder); watch(three->angle.decoder); }
        if (cpu) { watch(cpu->a.decoder); watch(cpu->b.decoder); }
        struct Report {
            std::unique_ptr<GpuEngine>& gpu;
            ~Report() {
                if (gpu) for (auto* s:{gpu->nextA.get(),gpu->nextB.get(),gpu->nextC.get()})
                    if (s) printf("standby used=%d late=%d failed=%d\n",s->used,s->late,s->failed);
            }
        } report{gpu};
        while (!stop.stop_requested()) {
            std::unique_lock lock(guard);
            if (!wake.wait(lock,stop,[this]{ return pending.has_value(); })) return;
            auto job = *pending;
            pending.reset();
            lock.unlock();
            auto t=Clock::now();
            auto work=[&]{ return gpu ? std::pair{gpu->a.decoder.decoded+gpu->b.decoder.decoded+gpu->c.decoder.decoded,
                                                  gpu->a.decoder.seeks+gpu->b.decoder.seeks+gpu->c.decoder.seeks} : std::pair{0,0}; };
            auto before=work();
            Ready image{job.n,{},{},0};
            int n=job.n%length;
            current=job.generation;
            try {
            if (gpu) image.surface=gpu->render(n,job.plan,job.third);
            else if (three) {
                three->edit=job.plan;
                image.pixels=job.third ? three->render(n) : three->engine.render(n,job.plan);
            } else image.pixels=cpu->render(n,job.plan);
            } catch (const SeekError& e) {
                // The bump that cancelled this job also requests its successor.
                if (e.kind!=SeekError::Cancelled) throw;
                std::lock_guard held(guard);
                stopMs.push_back(ms(Clock::time_point(Clock::duration(bumped.load()))));
                continue;
            }
            image.cost=ms(t);
            auto done=Clock::now();
            auto after=work();
            QMetaObject::invokeMethod(this,[this,image,job,t,done,before,after] {
                if (job.generation!=generation) { ++stale; return; }
                if (playing && size_t(job.n)<traces.size()) {
                    auto& row=traces[size_t(job.n)];
                    row={since(job.asked),since(t),since(done),since(Clock::now()),-1,-1,
                         after.first-before.first,after.second-before.second,int(ready.size())};
                }
                ++accepted;
                if (playing && ahead) {
                    ready.push_back(image);
                    tick();
                } else {
                    seeking=false;
                    show(image);
                    if (duration && !playing) automate();
                    else if (playAfterSeek) toggle();
                }
            },Qt::QueuedConnection);
        }
    } catch (const std::exception& e) {
        QMetaObject::invokeMethod(this,[this,msg=QString::fromUtf8(e.what())]{ fail(msg); });
    }
    void writeTrace() {
        QFile out(swaps.fileName().replace("swaps-","trace-"));
        require(out.open(QIODevice::WriteOnly),"Cannot open trace");
        out.write("frame,asked,begin,end,queued,shown,swapped,decoded,seeks,depth\n");
        for (size_t i=0;i<traces.size();++i) {
            auto& r=traces[i];
            out.write(QString::asprintf("%zu,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%d,%d,%d\n",i,r.asked,r.begin,r.end,
                      r.queued,r.shown,r.swapped,r.decoded,r.seeks,r.depth).toLatin1());
        }
        require(out.flush(),"Cannot write trace");
    }
    void automate() {
        if (stage==0) {
            stage=1;
            edit(6);
            for (int i=0;i<80;i++) seek((i*73+17)%length);
            seek(61);
        } else if (stage==1) {
            if (cursor!=61 || plan.roll!=6) { fail("Stale edit"); return; }
            stage=2;
            edit(-6);
            seek(0);
        } else if (stage==2) {
            if (cursor || plan.roll || !(stale+replaced)) { fail("Undo failed"); return; }
            stage=3;
            traces.assign(size_t(duration*30),{});
            toggle();
        }
    }
    void startAudio() {
        sound.play(plan,origin,mute);
        priming=false;
        if (duration) {
            std::lock_guard lock(clockGuard);
            monitor->painted.store(-1);
            monitor->redraw();
            recording=true;
            printf("preroll=%d play_to_write_ms=%.2f\n",preroll,ms(playRequest));
        }
        timer.start(4);
        emit changed();
    }
    void tick() try {
        if (!playing) return;
        require(monitor->painted.load()!=-2,"Cannot import D3D11 surface");
        if (priming) {
            if (int(ready.size())<preroll) {
                fill(origin);
                return;
            }
            startAudio();
        }
        auto samples = sound.position();
        int n=origin+int(samples/1600);
        if (duration && n>=duration*30) {
            stage=4;
            pause();
            require(swaps.flush(),"Cannot flush swaps");
            writeTrace();
            { std::lock_guard held(guard);
              printf("stopped_decodes=%zu stop_ms_p95=%.3f max=%.3f\n",stopMs.size(),percentile(stopMs,.95),percentile(stopMs,1.)); }
            printf("mode=%s ahead=%d expected=%d distinct_swaps=%zu lag_ms_p50=%.3f p95=%.3f cancelled=%d discarded=%d accepted=%d privateMiB=%zu backend=%d\n",
                   mode.c_str(),ahead,duration*30,presented.size(),percentile(lag,.5),percentile(lag,.95),
                   replaced,stale,accepted,privateMB(),int(view.rendererInterface()->graphicsApi()));
            if (swaps.error()!=QFileDevice::NoError || lag.empty() || !view.grabWindow().save(QString::fromStdString(mode+".png")))
                fail("No presentation evidence");
            else QCoreApplication::quit();
            return;
        }
        if (!ahead) {
            if (n>last) request(n);
            return;
        }
        // Give the renderer 8 ms to submit before the audio boundary.
        int due=origin+int((samples+384)/1600);
        while (ready.size()>1 && ready[1].n<=due) ready.pop_front();
        if (!ready.empty() && ready.front().n<=due) {
            show(ready.front());
            ready.pop_front();
        }
        fill(n);
    } catch (const std::exception& e) { fail(e.what()); }
    void pause() {
        std::lock_guard lock(clockGuard);
        recording=false;
        priming=false;
        playing=false;
        playAfterSeek=false;
        timer.stop();
        sound.stop();
        ready.clear();
        bump();
        wanted=-1;
        emit changed();
    }
public:
    Studio(QQuickView& v,std::string quality,int seconds,int depth,int prime,Device* gpu,const std::string& policy,const std::string& tune)
        : view(v),mode(quality),duration(seconds),ahead(depth),preroll(prime),mute(seconds>0),tuning(tune) {
        device=gpu;
        warm=policy=="warm";
        tiles=policy=="tiles";
        useThird=layered();
        timer.setTimerType(Qt::PreciseTimer);
        connect(&timer,&QTimer::timeout,this,&Studio::tick);
    }
    ~Studio() {
        worker.request_stop();
        if (worker.joinable()) worker.join();
    }
    void init() {
        monitor=dynamic_cast<MonitorBase*>(view.rootObject()->findChild<QQuickItem*>("monitor"));
        require(monitor,"Monitor missing");
        if (duration) {
            auto suffix=preroll ? "-pre"+std::to_string(preroll) : std::string();
            if (device) suffix+=(tiles ? "-tiles-" : warm ? "-warm-" : "-cold-")+std::to_string(duration)+"-"+tuning;
            swaps.setFileName(QString::fromStdString("swaps-"+mode+"-"+std::to_string(ahead)+suffix+".csv"));
            require(swaps.open(QIODevice::WriteOnly),"Cannot open swap log");
            swaps.write("frame,clock_sample,lag_ms\n");
            connect(&view,&QQuickWindow::frameSwapped,this,[this]{
                std::lock_guard lock(clockGuard);
                if (!recording) return;
                int id=monitor->painted.load();
                if (id<0 || id>=duration*30 || !presented.insert(id).second) return;
                try {
                    unsigned pos=sound.position();
                    double delta=(int64_t(pos)-boundary(id))/48.;
                    lag.push_back(delta);
                    traces[size_t(id)].swapped=since(Clock::now());
                    swaps.write(QByteArray::number(id)+','+QByteArray::number(pos)+','+QByteArray::number(delta)+'\n');
                } catch (const std::exception& e) {
                    QMetaObject::invokeMethod(this,[this,msg=QString::fromUtf8(e.what())]{ fail(msg); });
                }
            },Qt::DirectConnection);
            QTimer::singleShot((duration+90)*1000,this,[this]{fail("Timeout");});
        }
        worker=std::jthread([this](std::stop_token stop){decode(stop);});
        request(0);
    }
    bool layered() const { return device || mode.starts_with("three-"); }
    bool third() const { return useThird; }
    int frame() const { return cursor; }
    int roll() const { return plan.roll; }
    bool running() const { return playing; }
    bool pip() const { return plan.pip; }
    bool grade() const { return plan.grade; }
    bool muted() const { return mute; }
    QString quality() const {
        auto label=mode.ends_with("proxy") ? "720p proxy" : mode.ends_with("half") ? "4K  /  Half" : "4K  /  Full";
        return device ? QString("%1   /   %2").arg(mode.starts_with("intel") ? "Intel":"NVIDIA").arg(label) : QString(label);
    }
    QString status() const {
        return !error.isEmpty() ? error : last<0 ? "Opening media" : seeking ? "Seeking" :
               priming ? "Buffering" : playing ? "Playing" : "Paused";
    }
    QString cost() const { return QString::number(renderMs,'f',1)+" ms"; }
    Q_INVOKABLE void seek(int n) {
        pause();
        seeking=true;
        cursor=std::clamp(n,0,length-1);
        request(cursor);
        emit changed();
    }
    Q_INVOKABLE void edit(int delta) {
        plan.roll=std::clamp(plan.roll+delta,-18,18);
        seek(cursor);
    }
    Q_INVOKABLE void layer() { if (layered()) { useThird=!useThird; seek(cursor); } }
    Q_INVOKABLE void inset() { plan.pip=!plan.pip; seek(cursor); }
    Q_INVOKABLE void color() { plan.grade=!plan.grade; seek(cursor); }
    Q_INVOKABLE void silence() {
        if (duration) return;
        bool resume=playing;
        pause();
        mute=!mute;
        if (resume) toggle();
        emit changed();
    }
    Q_INVOKABLE void toggle() try {
        if (playing) { pause(); return; }
        if (!error.isEmpty()) return;
        if (seeking) { playAfterSeek=!playAfterSeek; return; }
        playAfterSeek=false;
        bump();
        origin=cursor;
        playRequest=Clock::now();
        epoch=playRequest;
        playing=true;
        priming=preroll>0;
        last=origin;
        wanted=last;
        if (!priming) startAudio();
        if (ahead) fill(origin);
        emit changed();
    } catch(const std::exception& e) {
        fprintf(stderr,"%s\n",e.what());
        pause();
        if (duration) fail(e.what());
        else { error=e.what(); emit changed(); }
    }
signals:
    void changed();
};

int main(int argc,char** argv) try {
    QGuiApplication app(argc,argv);
    setvbuf(stdout,nullptr,_IONBF,0);
    std::string mode=argc>1 ? argv[1] : "half";
    std::unique_ptr<Device> device;
    UINT vendor=0;
    if (mode=="intel" || mode=="nvidia" || mode=="intel-half" || mode=="nvidia-half") {
        vendor=mode.starts_with("intel") ? 0x8086:0x10de;
        device=std::make_unique<Device>();
        qmlRegisterType<GpuMonitor>("LibreStory",1,0,"Monitor");
    } else qmlRegisterType<Monitor>("LibreStory",1,0,"Monitor");
    int seconds=argc>2 ? std::stoi(argv[2]) : 0;
    require(seconds>=0 && seconds<=3600,"Invalid duration");
    QQuickView view;
    if (device) {
        auto id=adapterId(vendor);
        view.setGraphicsDevice(QQuickGraphicsDevice::fromAdapter(id.LowPart,id.HighPart));
    }
    int ahead=argc>3 ? std::stoi(argv[3]) : 16;
    require(ahead>=0 && ahead<=24, "Invalid queue bound");
    int prime=argc>4 ? std::stoi(argv[4]) : 0;
    require(prime>=0 && prime<=ahead,"Invalid preroll");
    std::string policy=argc>5 ? argv[5] : "warm";
    require(policy=="warm" || policy=="cold" || policy=="tiles","Unknown preparation policy");
    std::string tuning=argc>6 ? argv[6] : "skip";
    require(tuning=="restart" || tuning=="bounded" || tuning=="skip" || tuning=="standby","Unknown decoder tuning");
    Studio studio(view,mode,seconds,ahead,prime,device.get(),policy,tuning);
    view.setResizeMode(QQuickView::SizeRootObjectToView);
    view.setMinimumSize(QSize(900,650));
    view.resize(1120,758);
    view.setTitle("LibreStory  |  Multicam study");
    if (seconds) view.setFlag(Qt::WindowDoesNotAcceptFocus);
    view.rootContext()->setContextProperty("studio",&studio);
    view.setSource(QUrl::fromLocalFile(QFileInfo("../../experiments/integrated/Studio.qml").absoluteFilePath()));
    require(view.status()==QQuickView::Ready,"QML load failed");
    if (device) {
        QObject::connect(&view,&QQuickWindow::sceneGraphInitialized,&studio,[&]{
            try {
                adoptQtDevice(view,*device,vendor);
                QMetaObject::invokeMethod(&studio,[&]{
                    try { studio.init(); }
                    catch (const std::exception& e) { fprintf(stderr,"%s\n",e.what()); app.exit(1); }
                },Qt::QueuedConnection);
            } catch (const std::exception& e) {
                fprintf(stderr,"%s\n",e.what());
                QMetaObject::invokeMethod(&app,[&]{app.exit(1);},Qt::QueuedConnection);
            }
        },Qt::DirectConnection);
    } else studio.init();
    view.show();
    int status=app.exec();
    QObject::disconnect(&view,nullptr,&studio,nullptr);
    view.hide();
    view.setSource(QUrl());
    return status;
} catch (const std::exception& e) { fprintf(stderr,"%s\n",e.what()); return 1; }
#include "studio.moc"
