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
        painted.store(id);
    }
};

int main(int argc,char** argv) try {
    QGuiApplication app(argc,argv);
    int count=argc>1 ? std::stoi(argv[1]) : frames;
    require(count>=90 && count<=frames,"Invalid frame count");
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
    bool running=false,finished=false;
    Clock::time_point started;
    std::atomic_bool failed{false};
    auto stop=[&](const char* reason) {
        fprintf(stderr,"%s\n",reason);
        app.exit(1);
    };
    auto connection=QObject::connect(&view,&QQuickWindow::frameSwapped,&view,[&]{
        std::lock_guard lock(guard);
        int n=display.painted.load();
        if (!running || n<=last) return;
        try {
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
            int pos=sound.position();
            require(pos>=previous,"Device clock regressed");
            previous=pos;
            sound.pump(pos);
            int next=std::min(count-1,int((int64_t(pos)+384)*30000/(hz*1001LL)));
            if (next>display.id) {
                display.id=next;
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
                finished=true;
                app.quit();
            }
            require(ms(started)<1000.*sound.total/hz+90000,"Device timeout");
        } catch(const std::exception& e) { stop(e.what()); }
    });
    QTimer::singleShot(550,&app,[&]{
        std::lock_guard lock(guard);
        started=Clock::now();
        if (waveOutRestart(sound.out)) { stop("Cannot start device"); return; }
        running=true;
        tick.start(4);
    });
    int status=app.exec();
    QObject::disconnect(connection);
    { std::lock_guard lock(guard); running=false; }
    view.hide();
    return finished ? status : 1;
} catch(const std::exception& e) { fprintf(stderr,"%s\n",e.what()); return 1; }
