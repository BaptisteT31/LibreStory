// SPDX-License-Identifier: GPL-3.0-only
#include "monitor.hpp"
#include "angles.hpp"
#include <QCryptographicHash>
#include <memory>

int main(int argc,char** argv) try {
    require(argc==2,"Usage: reverse half|full|proxy");
    std::string mode=argv[1];
    require(mode=="half" || mode=="full" || mode=="proxy","Unknown mode");
    const int width=mode=="full" ? 960 : 480;
    std::unique_ptr<FILE,decltype(&fclose)> log(fopen(("reverse-"+mode+".csv").c_str(),"wb"),fclose);
    require(log!=nullptr,"Cannot open log");
    fprintf(log.get(),"pass,cached,frame,ms,seeks,decoded,bytes\n");
    std::array<QByteArray,15> golden;
    for (int pass=0;pass<4;++pass) {
        Source src;
        src.decoder.open(mode=="proxy" ? "A-proxy.mp4" : "A.mp4");
        ReverseWindow<QImage> window;
        bool cached=pass==1 || pass==2;
        auto read=[&](int i){return src.read(i,width);};
        read(overlayIndex(179));
        src.decoder.seeks=src.decoder.decoded=0;
        double total=0;
        int64_t peak=0;
        for (int i=180;i<195;++i) {
            auto t=Clock::now();
            QImage frame=window.angle(i,cached,read);
            auto elapsed=ms(t);
            total+=elapsed;
            int64_t bytes=int64_t(window.decoded.size())*frame.sizeInBytes();
            peak=std::max(peak,bytes);
            auto hash=QCryptographicHash::hash(QByteArrayView(reinterpret_cast<const char*>(frame.constBits()),
                       frame.sizeInBytes()),QCryptographicHash::Sha256);
            if (!pass) golden[i-180]=hash;
            else require(golden[i-180]==hash,"Reverse pixel mismatch");
            fprintf(log.get(),"%d,%d,%d,%.6f,%d,%d,%lld\n",pass,int(cached),i,elapsed,
                    src.decoder.seeks,src.decoder.decoded,(long long)bytes);
        }
        require(src.decoder.seeks==(cached ? 1:15),"Unexpected seek count");
        window.angle(195,cached,read);
        require(window.decoded.empty(),"Reverse window did not expire");
        printf("%s pass=%d cached=%d ms=%.2f window=%lld\n",mode.c_str(),pass,int(cached),total,(long long)peak);
    }
    require(!fflush(log.get()) && !ferror(log.get()),"Incomplete log");
    return 0;
} catch(const std::exception& e) { fprintf(stderr,"%s\n",e.what()); return 1; }
