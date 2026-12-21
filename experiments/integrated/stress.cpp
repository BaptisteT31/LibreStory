// SPDX-License-Identifier: GPL-3.0-only
// Stress the same monitor path with an independently cut third angle.
#include "monitor.hpp"
#include <QCryptographicHash>
#include <memory>

struct Stress {
    Engine engine;
    Source angle;
    Plan edit;
    explicit Stress(const std::string& mode) : engine(mode) {
        angle.decoder.open(mode=="proxy" ? "A-proxy.mp4" : "A.mp4");
        edit.roll=-8;
    }
    // Twenty-four 15-frame slots, two intentional gaps and one reverse clip.
    int overlay(int frame) const {
        int slot=frame/15,offset=frame%15;
        if (slot==5 || slot==17) return -1;
        return (slot*71+11)%220 + (slot==12 ? 14-offset : offset);
    }
    QImage render(int frame) {
        auto image=engine.render(frame,edit);
        int index=overlay(frame);
        if (index<0) return image;
        auto thumb=angle.read(index,engine.width/4);
        QPainter p(&image);
        int x=engine.width/32 + (frame%15)*engine.width/600;
        int y=image.height()-thumb.height()-engine.width/32;
        p.setOpacity(0.82);
        p.drawImage(x,y,thumb);
        p.end();
        return image;
    }
};

static QByteArray digest(const QImage& image) {
    return QCryptographicHash::hash(QByteArrayView(reinterpret_cast<const char*>(image.constBits()),
                                                  image.sizeInBytes()),QCryptographicHash::Sha256);
}

int main(int argc,char** argv) try {
    require(argc==2,"Usage: stress half|full|proxy");
    std::string mode=argv[1];
    Stress s(mode);
    auto name="stress-"+mode+".csv";
    std::unique_ptr<FILE,decltype(&fclose)> log(fopen(name.c_str(),"wb"),fclose);
    require(log!=nullptr,"Cannot open stress log");
    fprintf(log.get(),"frame,source,render_ms,private_mib\n");
    std::array<QByteArray,length> hashes;
    std::vector<double> timings;
    size_t peak=0;
    for (int i=0;i<length;i++) {
        auto start=Clock::now();
        auto image=s.render(i);
        timings.push_back(ms(start));
        auto mem=privateMB();
        peak=std::max(peak,mem);
        fprintf(log.get(),"%d,%d,%.6f,%zu\n",i,s.overlay(i),timings.back(),mem);
        if (i%15==0 || i==194) hashes[i]=digest(image);
    }
    require(fflush(log.get())==0 && !ferror(log.get()),"Incomplete stress log");
    // Discontinuous seeks must agree with the forward render at cuts, gaps
    // and both ends of the reverse clip. Replay with fresh decoder state.
    Stress replay(mode);
    for (int j=0;j<24;j++) {
        int n=(j*17+7)%24*15;
        auto actual=digest(replay.render(n));
        require(actual==hashes[n],"Seek disagreed with forward render");
        if (replay.overlay(n)<0)
            require(actual==digest(replay.engine.render(n,replay.edit)),"Gap retained stale pixels");
    }
    require(digest(replay.render(194))==hashes[194],"Reverse mismatch");
    double total=0;
    for (auto v:timings) total+=v;
    printf("%s 360 frames 25 seek checks fps=%.3f p50=%.3f p95=%.3f p99=%.3f peakMiB=%zu\n",
           mode.c_str(),360000./total,percentile(timings,.5),percentile(timings,.95),
           percentile(timings,.99),peak);
    return 0;
} catch(const std::exception& e) { fprintf(stderr,"%s\n",e.what()); return 1; }
