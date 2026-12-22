// SPDX-License-Identifier: GPL-3.0-only
#include "monitor.hpp"
#include <thread>
#include <memory>
#include <deque>
#include <QCryptographicHash>

// Render ahead by a bounded number of frames. A miss means no completed CPU image at
// any point in its audio interval. Qt presentation is measured separately.
int main(int argc, char** argv) try {
    require(argc==4 || argc==5,"Usage: playback half|full|proxy seconds label [ahead]");
    int ahead=argc==5 ? std::stoi(argv[4]) : 1;
    require(ahead>=1 && ahead<=24, "Invalid queue bound");
    std::deque<std::pair<int,QImage>> queue;
    std::string mode = argv[1], label = argv[3];
    int seconds = std::stoi(argv[2]);
    require(seconds>=0 && seconds<=3600, "Invalid duration");
    std::unique_ptr<FILE,decltype(&fclose)> rows(fopen((label+".csv").c_str(),"wb"),fclose);
    require(rows!=nullptr,"Cannot write measurements");
    fprintf(rows.get(),"frame,begin_sample,end_sample,render_ms,private_mib,wall_ms\n");
    Engine engine(mode);
    Plan plan;
    auto first = engine.render(0,plan);
    auto hash = [](const QImage& image) {
        return QCryptographicHash::hash(QByteArrayView(reinterpret_cast<const char*>(image.constBits()),
                                           image.sizeInBytes()),QCryptographicHash::Sha256);
    };
    auto reference = hash(first);
    auto changed = plan;
    changed.roll = 6;
    require(hash(engine.render(61,changed))!=hash(engine.render(61,plan)), "Roll had no effect");
    require(plan.mix(61*1600+200)!=changed.mix(61*1600+200), "Audio did not follow roll");
    require(hash(engine.render(0,plan))==reference,"Reverse seek mismatch");
    Sound audio;
    if (seconds) audio.play(plan,0,true);
    auto start = Clock::now();
    int total = seconds ? seconds*30 : length;
    unsigned previous = 0;
    int delivered = 0;
    std::vector<double> timings;
    size_t peak = 0;
    for (int i=0;i<total;) {
        unsigned begin = 0;
        if (seconds) {
            do {
                begin = audio.position();
                require(begin>=previous && ms(start)<seconds*1000.+5000,"Audio clock stalled or regressed");
                if (int(begin/1600)+ahead>=i) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            } while (true);
            i = std::max(i,int(begin/1600));
            if (i>=total) break;
        }
        auto t = Clock::now();
        auto result = engine.render(i%length,plan);
        double cost = ms(t);
        previous = seconds ? audio.position() : 0;
        require(previous>=begin,"Clock regressed");
        if (seconds) {
            while (!queue.empty() && queue.front().first < int(previous/1600)) queue.pop_front();
            if (previous < boundary(i+1)) queue.emplace_back(i,std::move(result));
            require(int(queue.size())<=ahead+1,"Queue overflow");
        }
        if (previous < boundary(i+1)) delivered++;
        auto mem = privateMB();
        peak = std::max(peak,mem);
        fprintf(rows.get(),"%d,%u,%u,%.6f,%zu,%.6f\n",i,begin,previous,cost,mem,ms(start));
        if (i%30==0) fflush(rows.get());
        timings.push_back(cost);
        ++i;
    }
    double elapsed = ms(start);
    audio.stop();
    require(fflush(rows.get())==0 && !ferror(rows.get()) && !timings.empty(),"No results");
    printf("%s expected=%d rendered=%zu delivered=%d missing=%.3f%% ms=%.2f p50=%.3f p95=%.3f p99=%.3f peakMiB=%zu samples=%u\n",
           label.c_str(),total,timings.size(),delivered,100.*(total-delivered)/total,elapsed,
           percentile(timings,.5),percentile(timings,.95),percentile(timings,.99),peak,previous);
    return 0;
} catch(const std::exception& e) { fprintf(stderr,"%s\n",e.what()); return 1; }
