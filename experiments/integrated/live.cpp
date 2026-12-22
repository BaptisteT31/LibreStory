// SPDX-License-Identifier: GPL-3.0-only
// Play the timing fixture at device speed. No capture, loopback or mixer changes.
#include "monitor.hpp"
#include <QFile>
#include <QGuiApplication>
#include <QQuickPaintedItem>
#include <QQuickWindow>
#include <QTimer>
#include <QScreen>
#include <atomic>
#include <mutex>
#include <avrt.h>

// One scheduling hypothesis per run. The process keeps its normal priority.
struct Boost {
    HANDLE task=nullptr;
    void enter() {
        DWORD index=0;
        task=AvSetMmThreadCharacteristicsW(L"Playback",&index);
        require(task,"MMCSS registration failed");
    }
};

constexpr int frames=108000, hz=48000;
constexpr int64_t at(int n) { return boundary(n,30000,1001); }

struct Stream {
    struct Block {
        WAVEHDR hdr{};
        std::array<int16_t,hz*2> data{};
        bool prepared=false;
    };
    std::vector<Block> ring{5};
    HWAVEOUT out=nullptr;
    QFile raw{"impulse.s16"};
    int written=0, pulses=0, underruns=0, minimum=5*hz, next=0;
    int total;
    std::vector<int> marks;
    explicit Stream(int count) : total(int(at(count))) {
        require(raw.open(QIODevice::ReadOnly) && raw.size()==at(frames)*2,"Regenerate audio fixture");
    }
    void open() {
        WAVEFORMATEX fmt{WAVE_FORMAT_PCM,2,hz,hz*4,4,16,0};
        require(!waveOutOpen(&out,WAVE_MAPPER,&fmt,0,0,CALLBACK_NULL),"Cannot open device");
        require(!waveOutPause(out),"Cannot pause endpoint");
        pump(0);
    }
    void pump(int cursor) {
        if (written && written<total) {
            minimum=std::min(minimum,written-cursor);
            if (cursor>=written) ++underruns;
        }
        while (written<total) {
            auto& block=ring[next];
            auto& h=block.hdr;
            if (block.prepared) {
                if (!(h.dwFlags&WHDR_DONE)) break;
                require(!waveOutUnprepareHeader(out,&h,sizeof h),"Cannot recycle buffer");
                block.prepared=false;
            }
            int size=std::min(hz,total-written);
            std::array<int16_t,hz> mono;
            require(raw.read(reinterpret_cast<char*>(mono.data()),2*size)==2*size,"Short PCM read");
            for (int i=0;i<size;i++) {
                if (mono[i]) {
                    require(mono[i]==30000,"Unexpected PCM");
                    marks.push_back(written+i);
                    ++pulses;
                }
                // One signed 16-bit LSB for the program's marker. Leave system volume alone.
                block.data[2*i]=block.data[2*i+1]=mono[i] ? 1 : 0;
            }
            h={};
            h.lpData=reinterpret_cast<char*>(block.data.data());
            h.dwBufferLength=4*size;
            require(!waveOutPrepareHeader(out,&h,sizeof h),"Cannot prepare PCM");
            block.prepared=true;
            require(!waveOutWrite(out,&h,sizeof h),"Device write failed");
            written+=size;
            next=(next+1)%int(ring.size());
        }
    }
    int position() const {
        MMTIME t{};
        t.wType=TIME_SAMPLES;
        require(!waveOutGetPosition(out,&t,sizeof t),"Position failed");
        if (t.wType==TIME_BYTES) return int(t.u.cb/4);
        require(t.wType==TIME_SAMPLES,"Sample clock required");
        return int(t.u.sample);
    }
    bool done() const {
        if (written!=total) return false;
        for (auto& b:ring) if (b.prepared && !(b.hdr.dwFlags&WHDR_DONE)) return false;
        return true;
    }
    ~Stream() {
        if (!out) return;
        waveOutReset(out);
        for (auto& b:ring) if (b.prepared) waveOutUnprepareHeader(out,&b.hdr,sizeof b.hdr);
        waveOutClose(out);
    }
};

struct Display : QQuickPaintedItem {
    QByteArray pixels;
    int id=-1;
    std::atomic<int> painted{-1};
    std::atomic<int64_t> paintedAt{0};
    explicit Display(QQuickItem* parent) : QQuickPaintedItem(parent) {
        QFile raw("flash.gray");
        require(raw.open(QIODevice::ReadOnly),"Regenerate video fixture");
        pixels=raw.readAll();
        require(pixels.size()==frames*256,"Short video fixture");
        setSize({288,80});
    }
    bool flash(int i) const { return i>=0 && pixels[i*256]!=0; }
    void paint(QPainter* p) override {
        p->fillRect(boundingRect(),QColor("#171a21"));
        p->setPen(QColor("#cfd8e8"));
        p->drawText(16,26,"LibreStory    /    A-V clock");
        if (id>=0) {
            int sec=int(at(id)/hz);
            p->drawText(16,57,QString("%1:%2:%3     %4 / %5")
                .arg(sec/3600).arg(sec/60%60,2,10,QChar('0')).arg(sec%60,2,10,QChar('0'))
                .arg(id+1).arg(frames));
            QImage frame(reinterpret_cast<const uchar*>(pixels.constData()+id*256),16,16,16,QImage::Format_Grayscale8);
            p->drawImage(QRect(244,26,28,28),frame);
            p->fillRect(0,77,int(288.*id/frames),3,QColor("#72e4c3"));
        }
        paintedAt.store(Clock::now().time_since_epoch().count());
        painted.store(id);
    }
};

int main(int argc,char** argv) try {
    QGuiApplication app(argc,argv);
    int count=argc>1 ? std::stoi(argv[1]) : frames;
    require(count>=90 && count<=frames,"Invalid frame count");
    std::string policy=argc>2 ? argv[2] : "normal";
    require(policy=="normal" || policy=="mmcss","Unknown scheduling policy");
    const int poll=argc>3 ? std::stoi(argv[3]) : 4;
    require(poll>=1 && poll<=4,"Invalid clock poll interval");
    QString label=count==frames ? "hour" : "short";
    QFile log(label+".csv"),state(label+".txt");
    require(log.open(QIODevice::WriteOnly) && state.open(QIODevice::WriteOnly),"Cannot log playback");
    log.write("frame,target_sample,sample,elapsed_us,flash,queued_until\n");
    Stream sound(count);
    QQuickWindow view;
    view.setFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
    view.setTitle("LibreStory audio clock");
    auto area=view.screen()->availableGeometry();
    view.setGeometry(area.right()-305,area.bottom()-98,288,80);
    Display display(view.contentItem());
    int last=-1,previous=0,swaps=0,flashes=0,issued=0;
    std::mutex guard;
    // Where each displayed frame spent its time, in microseconds.
    struct Stage { int n; int64_t due,posted,painted,swapped; };
    std::vector<Stage> stages;
    stages.reserve(size_t(count));
    std::atomic<int64_t> postedAt{0};
    double tickGap=0;
    Clock::time_point tickLast;
    bool renderBoosted=false;
    if (policy=="mmcss") Boost().enter();
    bool running=false,finished=false;
    Clock::time_point started;
    std::atomic_bool failed{false};
    auto stop=[&](const char* reason) {
        fprintf(stderr,"%s\n",reason);
        app.exit(1);
    };
    auto connection=QObject::connect(&view,&QQuickWindow::frameSwapped,&view,[&]{
        if (policy=="mmcss" && !renderBoosted) {
            renderBoosted=true;
            try { Boost().enter(); } catch (...) { failed=true; }
        }
        std::lock_guard lock(guard);
        int n=display.painted.load();
        if (!running || n<=last) return;
        try {
            auto zero=started.time_since_epoch().count();
            stages.push_back({n,at(n)*1000000/hz,(postedAt.load()-zero)/1000,
                              (display.paintedAt.load()-zero)/1000,int64_t(ms(started)*1000)});
            int pos=sound.position();
            qint64 us=qint64(ms(started)*1000);
            bool flash=display.flash(n);
            QByteArray row=QByteArray::number(n)+','+QByteArray::number(at(n))+','+
                QByteArray::number(pos)+','+QByteArray::number(us)+','+QByteArray::number(int(flash))+
                ','+QByteArray::number(sound.written)+'\n';
            if (log.write(row)!=row.size()) failed=true;
            last=n;
            ++swaps;
            flashes+=flash;
            if ((n%30==0 || flash) && !log.flush()) failed=true;
        } catch (...) { failed=true; }
    },Qt::DirectConnection);
    sound.open();
    view.show();
    QTimer tick;
    tick.setTimerType(Qt::PreciseTimer);
    QObject::connect(&tick,&QTimer::timeout,&app,[&]{
        try {
            std::lock_guard lock(guard);
            require(!failed,"Render clock or log failed");
            tickGap=std::max(tickGap,ms(tickLast));
            tickLast=Clock::now();
            int pos=sound.position();
            require(pos>=previous,"Device clock regressed");
            previous=pos;
            sound.pump(pos);
            int next=std::min(count-1,int((int64_t(pos)+384)*30000/(hz*1001LL)));
            if (next>display.id) {
                display.id=next;
                postedAt.store(Clock::now().time_since_epoch().count());
                ++issued;
                display.update();
            }
            if (sound.done()) {
                tick.stop();
                running=false;
                int expected=0;
                for (int i=0;i<count;i++) if (display.flash(i)) {
                    require(expected<int(sound.marks.size()) && sound.marks[expected]==at(i),"Marker mismatch");
                    ++expected;
                }
                require(expected==sound.pulses && pos>=sound.total-480,"Short device playback");
                QByteArray result=QString("frames=%1 issued=%2 swaps=%3 pulses=%4 flashes=%5 samples=%6 elapsed_ms=%7 min_queue=%8 empty=%9 backend=%10\n")
                    .arg(count).arg(issued).arg(swaps).arg(expected).arg(flashes).arg(pos)
                    .arg(ms(started),0,'f',3).arg(sound.minimum).arg(sound.underruns)
                    .arg(int(view.rendererInterface()->graphicsApi())).toUtf8();
                require(state.write(result)==result.size() && state.flush() && log.flush(),"Log flush failed");
                printf("%s",result.constData());
                QFile detail(label+"-stages.csv");
                require(detail.open(QIODevice::WriteOnly),"Cannot log stages");
                detail.write("frame,due_us,posted_us,painted_us,swapped_us\n");
                for (auto& s:stages)
                    detail.write(QString::asprintf("%d,%lld,%lld,%lld,%lld\n",s.n,(long long)s.due,
                                 (long long)s.posted,(long long)s.painted,(long long)s.swapped).toLatin1());
                require(detail.flush(),"Cannot write stages");
                printf("policy=%s poll_ms=%d max_tick_gap_ms=%.3f\n",policy.c_str(),poll,tickGap);
                finished=true;
                app.quit();
            }
            require(ms(started)<1000.*sound.total/hz+90000,"Device timeout");
        } catch(const std::exception& e) { stop(e.what()); }
    });
    QTimer::singleShot(550,&app,[&]{
        std::lock_guard lock(guard);
        started=tickLast=Clock::now();
        if (waveOutRestart(sound.out)) { stop("Cannot start device"); return; }
        running=true;
        tick.start(poll);
    });
    int status=app.exec();
    QObject::disconnect(connection);
    { std::lock_guard lock(guard); running=false; }
    view.hide();
    return finished ? status : 1;
} catch(const std::exception& e) { fprintf(stderr,"%s\n",e.what()); return 1; }
