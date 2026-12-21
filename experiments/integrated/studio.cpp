// SPDX-License-Identifier: GPL-3.0-only
#include "monitor.hpp"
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

class Monitor : public QQuickPaintedItem {
    Q_OBJECT
    QImage current;
    int serial = -1;
public:
    std::atomic<int> painted{-1};
    void setImage(QImage image,int id) {
        current = std::move(image);
        serial = id;
        update();
    }
    void paint(QPainter* p) override {
        p->fillRect(boundingRect(),Qt::black);
        if (!current.isNull()) {
            p->setRenderHint(QPainter::SmoothPixmapTransform);
            p->drawImage(boundingRect(),current);
        }
        painted.store(serial);
    }
};

struct Job { int n, generation; Plan plan; };
struct Ready { int n; QImage pixels; double cost; };
class Studio : public QObject {
    Q_OBJECT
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
    Monitor* monitor = nullptr;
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
    std::jthread worker;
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
        pending=Job{n,generation,plan};
        wake.notify_one();
    }
    void show(const Ready& image) {
        last=image.n;
        renderMs=image.cost;
        cursor=last%length;
        monitor->setImage(image.pixels,last);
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
        Engine engine(mode);
        while (!stop.stop_requested()) {
            std::unique_lock lock(guard);
            if (!wake.wait(lock,stop,[this]{ return pending.has_value(); })) return;
            auto job = *pending;
            pending.reset();
            lock.unlock();
            auto t=Clock::now();
            auto image=engine.render(job.n%length,job.plan);
            auto elapsed=ms(t);
            QMetaObject::invokeMethod(this,[this,image,job,elapsed] {
                if (job.generation!=generation) { ++stale; return; }
                ++accepted;
                if (playing && ahead) {
                    ready.push_back({job.n,image,elapsed});
                    tick();
                } else {
                    seeking=false;
                    show({job.n,image,elapsed});
                    if (duration && !playing) automate();
                    else if (playAfterSeek) toggle();
                }
            },Qt::QueuedConnection);
        }
    } catch (const std::exception& e) {
        QMetaObject::invokeMethod(this,[this,msg=QString::fromUtf8(e.what())]{ fail(msg); });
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
            toggle();
        }
    }
    void startAudio() {
        sound.play(plan,origin,mute);
        priming=false;
        if (duration) {
            std::lock_guard lock(clockGuard);
            monitor->painted.store(-1);
            monitor->update();
            recording=true;
            printf("preroll=%d play_to_write_ms=%.2f\n",preroll,ms(playRequest));
        }
        timer.start(4);
        emit changed();
    }
    void tick() try {
        if (!playing) return;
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
        generation++;
        wanted=-1;
        emit changed();
    }
public:
    Studio(QQuickView& v,std::string quality,int seconds,int depth,int prime)
        : view(v),mode(quality),duration(seconds),ahead(depth),preroll(prime),mute(seconds>0) {
        timer.setTimerType(Qt::PreciseTimer);
        connect(&timer,&QTimer::timeout,this,&Studio::tick);
    }
    ~Studio() {
        worker.request_stop();
        if (worker.joinable()) worker.join();
    }
    void init() {
        monitor=view.rootObject()->findChild<Monitor*>("monitor");
        require(monitor,"Monitor missing");
        if (duration) {
            const auto suffix=preroll ? "-pre"+std::to_string(preroll) : std::string();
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
                    swaps.write(QByteArray::number(id)+','+QByteArray::number(pos)+','+QByteArray::number(delta)+'\n');
                } catch (const std::exception& e) {
                    QMetaObject::invokeMethod(this,[this,msg=QString::fromUtf8(e.what())]{ fail(msg); });
                }
            },Qt::DirectConnection);
            QTimer::singleShot((duration+20)*1000,this,[this]{fail("Timeout");});
        }
        worker=std::jthread([this](std::stop_token stop){decode(stop);});
        request(0);
    }
    int frame() const { return cursor; }
    int roll() const { return plan.roll; }
    bool running() const { return playing; }
    bool pip() const { return plan.pip; }
    bool grade() const { return plan.grade; }
    bool muted() const { return mute; }
    QString quality() const {
        return mode=="proxy" ? "720p proxy" : mode=="half" ? "4K  /  Half" : "4K  /  Full";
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
        ++generation;
        origin=cursor;
        playRequest=Clock::now();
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
    qmlRegisterType<Monitor>("LibreStory",1,0,"Monitor");
    int seconds=argc>2 ? std::stoi(argv[2]) : 0;
    require(seconds>=0 && seconds<=3600,"Invalid duration");
    QQuickView view;
    int ahead=argc>3 ? std::stoi(argv[3]) : 16;
    require(ahead>=0 && ahead<=24, "Invalid queue bound");
    int prime=argc>4 ? std::stoi(argv[4]) : 0;
    require(prime>=0 && prime<=ahead,"Invalid preroll");
    Studio studio(view,argc>1 ? argv[1] : "half",seconds,ahead,prime);
    view.setResizeMode(QQuickView::SizeRootObjectToView);
    view.setMinimumSize(QSize(900,650));
    view.resize(1120,758);
    view.setTitle("LibreStory  |  Multicam study");
    if (seconds) view.setFlag(Qt::WindowDoesNotAcceptFocus);
    view.rootContext()->setContextProperty("studio",&studio);
    view.setSource(QUrl::fromLocalFile(QFileInfo("../../experiments/integrated/Studio.qml").absoluteFilePath()));
    require(view.status()==QQuickView::Ready,"QML load failed");
    view.show();
    studio.init();
    int status=app.exec();
    QObject::disconnect(&view,nullptr,&studio,nullptr);
    view.hide();
    view.setSource(QUrl());
    return status;
} catch (const std::exception& e) { fprintf(stderr,"%s\n",e.what()); return 1; }
#include "studio.moc"
