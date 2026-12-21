// SPDX-License-Identifier: GPL-3.0-only
// Stress the same monitor path with an independently cut third angle.
#include "layers.hpp"
#include <QCryptographicHash>
#include <memory>

static QByteArray digest(const QImage& image) {
    return QCryptographicHash::hash(QByteArrayView(reinterpret_cast<const char*>(image.constBits()),
                                                  image.sizeInBytes()),QCryptographicHash::Sha256);
}

int main(int argc,char** argv) try {
    require(argc==2 || (argc==3 && std::string(argv[2])=="cache"),"Usage: stress half|full|proxy [cache]");
    std::string mode=argv[1];
    Stress s(mode);
    s.cache=argc==3;
    auto name="stress-"+mode+(s.cache ? "-cache.csv" : ".csv");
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
        fprintf(log.get(),"%d,%d,%.6f,%zu\n",i,overlayIndex(i),timings.back(),mem);
        if (i%15==0 || i==194 || (s.cache && i>=180 && i<=194)) hashes[i]=digest(image);
    }
    require(fflush(log.get())==0 && !ferror(log.get()),"Incomplete stress log");
    // Discontinuous seeks must agree with the forward render at cuts, gaps
    // and both ends of the reverse clip. Replay with fresh decoder state.
    Stress replay(mode);
    for (int j=0;j<24;j++) {
        int n=(j*17+7)%24*15;
        auto actual=digest(replay.render(n));
        require(actual==hashes[n],"Seek disagreed with forward render");
        if (overlayIndex(n)<0)
            require(actual==digest(replay.engine.render(n,replay.edit)),"Gap retained stale pixels");
    }
    require(digest(replay.render(194))==hashes[194],"Reverse mismatch");
    if (s.cache) {
        for (int i=181;i<194;++i)
            require(digest(replay.render(i))==hashes[i],"Cached reverse image mismatch");
        printf("Compared all 15 cached images with uncached replay, third angle seeks=%d decoded=%d\n",
               s.angle.decoder.seeks,s.angle.decoder.decoded);
    }
    double total=0;
    for (auto v:timings) total+=v;
    printf("%s 360 frames 25 seek checks fps=%.3f p50=%.3f p95=%.3f p99=%.3f peakMiB=%zu\n",
           mode.c_str(),360000./total,percentile(timings,.5),percentile(timings,.95),
           percentile(timings,.99),peak);
    return 0;
} catch(const std::exception& e) { fprintf(stderr,"%s\n",e.what()); return 1; }
