// SPDX-License-Identifier: GPL-3.0-only
// Windows timing probe. Render the same virtualized timeline through two Qt hosts.
#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QPainter>
#include <QProcess>
#include <QQuickPaintedItem>
#include <QQuickWindow>
#include <QTextStream>
#include <QTimer>
#include <QWidget>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QDir>
#include <memory>
#include <algorithm>
#include <atomic>
#include <vector>

struct Clip { int track; int frame; int length; };
struct Scene {
    std::vector<Clip> clips;
    QImage video;
    int tick = 0, decoded = 0;
    QElapsedTimer clock;
    qint64 requested = 0;
    std::atomic<qint64> painted{0};
    std::atomic<int> paintedTick{-1};
    Scene() {
        for (int i = 0; i < 10000; ++i)
            clips.push_back({i % 12, i / 12 * 120, 80 + (i * 13 % 40)});
        clock.start();
    }
    void draw(QPainter &p) {
        p.fillRect(0,0,960,540,QColor("#15191e"));
        p.setFont(QFont("Segoe UI", 13, QFont::DemiBold));
        p.setPen(QColor("#f1f4f7"));
        p.drawText(28,38,QStringLiteral("LibreStory     /     Timeline benchmark"));
        p.setFont(QFont("Segoe UI", 10));
        p.setPen(QColor("#91a1b5"));
        p.drawText(28,78,QStringLiteral("10,000 clips     •     12 tracks"));
        p.drawText(28,103,QStringLiteral("Viewport updates     %1").arg(tick));
        p.drawText(28,127,QStringLiteral("Decoded frames       %1").arg(decoded));
        p.drawText(28,166,QStringLiteral("Independent playback load    /    1080p source"));
        if (!video.isNull()) p.drawImage(QRect(612,6,320,180),video);
        p.fillRect(0,192,960,348,QColor("#20262e"));
        const double scale = 0.45 + (tick / 100 % 3) * .22;
        const int offset = (tick * 41) % 95000;
        p.setFont(QFont("Consolas",9));
        for (int i=0; i<12; ++i) {
            const int y = 221 + 26 * i;
            p.setPen(QColor("#aebacd"));
            p.drawText(16,y+16,QString("%1%2").arg(i%2?"A":"V").arg(i/2+1));
            p.fillRect(58,y,900,23,QColor("#12171b"));
        }
        p.save();
        p.setClipRect(58,192,900,345);
        int start = (offset / 120) * 12;
        for (int i=start; i<int(clips.size()); ++i) {
            const auto &c=clips[i];
            const int x=58+int((c.frame-offset)*scale);
            if (x>=958) break;
            if (i%12==0) {
                p.setPen(QColor("#aebacd"));
                p.drawText(x,211,QString::number(c.frame/30)+"s");
            }
            const int y=221+26*c.track;
            p.fillRect(x,y,int(c.length*scale)-1,23,
                       QColor(c.track%2?"#19665f":"#305981"));
            p.setPen(QColor("#f1f4f7"));
            p.drawText(x+4,y+16,QString::number(i));
        }
        p.restore();
        p.fillRect(480,195,2,340,QColor("#ffb363"));
        painted.store(clock.nsecsElapsed());
        paintedTick.store(tick);
    }
};
class Canvas final : public QQuickPaintedItem {
public:
    Scene &s;
    bool monitorOnly = false;
    Canvas(Scene &s, QQuickItem *parent): QQuickPaintedItem(parent), s(s) {
        setSize({960,540});
        setOpaquePainting(true);
    }
    void paint(QPainter *p) override {
        if (monitorOnly) {
            p->fillRect(0,0,320,180,Qt::black);
            if (!s.video.isNull()) p->drawImage(0,0,s.video);
        } else s.draw(*p);
    }
};
class Raster final : public QWidget {
public:
    Scene &s;
    explicit Raster(Scene &s): s(s) { setAttribute(Qt::WA_OpaquePaintEvent); }
    void paintEvent(QPaintEvent *) override { QPainter p(this); s.draw(p); }
};

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    if (argc != 4) return 2;
    const bool qml = app.arguments()[1] == "qml";
    const bool quick = qml || app.arguments()[1] == "quick";
    const QString prefix = app.arguments()[3];
    Scene scene;
    QProcess decoder;
    QByteArray bytes;
    const int size=320*180*4;
    QObject::connect(&decoder,&QProcess::readyReadStandardOutput,&app,[&](){
        bytes.append(decoder.readAllStandardOutput());
        while (bytes.size()>=size) {
            scene.video=QImage(reinterpret_cast<const uchar*>(bytes.constData()),
                               320,180,QImage::Format_RGB32).copy();
            ++scene.decoded;
            bytes.remove(0,size);
        }
    });
    decoder.start("ffmpeg",{"-v","error","-nostdin","-re","-stream_loop","-1","-i",
                            app.arguments()[2],"-vf","scale=320:180","-pix_fmt","bgra",
                            "-f","rawvideo","pipe:1"});
    if (!decoder.waitForStarted(4000)) return 3;
    QFile file(prefix+".csv");
    if (!file.open(QFile::WriteOnly | QFile::Truncate)) return 4;
    QTextStream log(&file);
    log<<"update,decode_count,paint_us,completion_us\n";
    std::atomic<int> syncedTick{-1};
    QQuickWindow view;
    Raster raster(scene);
    QQmlEngine engine;
    std::unique_ptr<QQuickItem> root;
    if (qml) {
        QQmlComponent component(&engine, QUrl::fromLocalFile(QDir::current().absoluteFilePath("experiments/Timeline.qml")));
        if (!component.isReady()) {
            QFile err(prefix+".error");
            if (err.open(QFile::WriteOnly)) err.write(component.errorString().toUtf8());
            return 7;
        }
        root.reset(qobject_cast<QQuickItem*>(component.create()));
        if (!root) return 8;
        root->setParentItem(view.contentItem());
        auto lengths = engine.newArray(scene.clips.size());
        for (size_t i=0; i<scene.clips.size(); ++i)
            lengths.setProperty(i, scene.clips[i].length);
        root->setProperty("spans", QVariant::fromValue(lengths));
    }
    Canvas canvas(scene,view.contentItem());
    if (qml) {
        canvas.monitorOnly=true;
        canvas.setSize({320,180});
        canvas.setPosition({612,6});
        QObject::connect(&view,&QQuickWindow::afterSynchronizing,&view,[&](){
            syncedTick.store(scene.tick);
        },Qt::DirectConnection);
        QObject::connect(&view,&QQuickWindow::afterRendering,&view,[&](){
            scene.painted.store(scene.clock.nsecsElapsed());
            scene.paintedTick.store(syncedTick.load());
        },Qt::DirectConnection);
    }
    auto flags=Qt::Window | Qt::WindowDoesNotAcceptFocus | Qt::CustomizeWindowHint | Qt::WindowTitleHint;
    view.setFlags(flags);
    raster.setWindowFlags(flags);
    raster.setAttribute(Qt::WA_ShowWithoutActivating);
    view.setTitle(qml ? "LibreStory | QML" : "LibreStory | Qt Quick");
    raster.setWindowTitle("LibreStory | Qt Widgets");
    view.resize(960,540);
    raster.resize(960,540);
    bool pending = false;
    int firstFrame = 0;
    QTimer driver;
    driver.setTimerType(Qt::PreciseTimer);
    driver.setInterval(8);
    auto complete = [&]() {
        if (!pending || scene.paintedTick.load()!=scene.tick) return;
        pending=false;
        const auto now=scene.clock.nsecsElapsed();
        if (scene.tick==30) firstFrame=scene.decoded;
        if (scene.tick>30)
            log<<scene.tick<<','<<scene.decoded<<','<<(scene.painted.load()-scene.requested)/1000.
               <<','<<(now-scene.requested)/1000.<<'\n';
        if (scene.tick==1030) {
            driver.stop();
            log.flush();
            QFile meta(prefix+".txt");
            if (meta.open(QFile::WriteOnly)) {
                QTextStream stream(&meta);
                stream << qVersion() << " " << (scene.decoded-firstFrame) << " "
                       << (quick ? (view.rendererInterface()->graphicsApi()==QSGRendererInterface::Direct3D11
                           ? "D3D11" : "other Quick") : "widgets") << "\n";
            }
            auto image=quick ? view.grabWindow() : raster.grab().toImage();
            const bool valid=image.save(prefix+".png") && scene.decoded-firstFrame>30;
            app.exit(valid ? 0 : 5);
        }
    };
    QObject::connect(&view,&QQuickWindow::frameSwapped,&app,complete,Qt::QueuedConnection);
    QObject::connect(&driver,&QTimer::timeout,&app,[&](){
        if (pending || scene.decoded==0) return;
        scene.requested=scene.clock.nsecsElapsed();
        ++scene.tick;
        pending=true;
        if (qml) {
            root->setProperty("step", scene.tick);
            root->setProperty("frames", scene.decoded);
        }
        if (quick) canvas.update();
        else {
            raster.repaint();
            complete();
        }
    });
    if (quick) view.show(); else raster.show();
    driver.start();
    QTimer::singleShot(60000,&app,[&](){ app.exit(6); });
    int status=app.exec();
    decoder.kill();
    decoder.waitForFinished(3000);
    if (status) qWarning()<<decoder.readAllStandardError();
    return status;
}
