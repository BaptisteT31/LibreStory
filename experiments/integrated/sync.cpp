// SPDX-License-Identifier: GPL-3.0-only
// Generate a one-hour, lossless flash/impulse program on the monitor's sample grid.
#include "plan.hpp"
#include <cstdio>
#include <memory>

int main() {
    using File = std::unique_ptr<FILE,decltype(&fclose)>;
    File video(fopen("flash.gray","wb"),fclose), audio(fopen("impulse.s16","wb"),fclose);
    if (!video || !audio) return 1;
    std::array<char,256> pixels{};
    int64_t cursor=0;
    for (int n=0; n<108000; n++) {
        const auto first=boundary(n,30000,1001), next=boundary(n+1,30000,1001);
        if (first!=cursor || next<=first) return 1;
        bool flash = n%899==7 || n==107999;
        pixels.fill(flash ? char(255) : 0);
        std::array<int16_t,1602> samples{};
        if (flash) samples[0]=30000;
        if (fwrite(pixels.data(),pixels.size(),1,video.get())!=1 ||
            fwrite(samples.data(),2*(next-first),1,audio.get())!=1) return 1;
        cursor=next;
    }
    return fflush(video.get()) || fflush(audio.get()) || cursor!=172972800 ? 1 : 0;
}
