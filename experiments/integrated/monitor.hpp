// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "decode.hpp"
#include "plan.hpp"
#include <QPainter>
#include <QImage>
#include <windows.h>
#include <mmsystem.h>
#include <psapi.h>

struct Sound {
    HWAVEOUT handle = nullptr;
    WAVEHDR buffer{};
    std::vector<int16_t> pcm;
    bool prepared = false;
    Sound() = default;
    Sound(const Sound&) = delete;
    ~Sound() { stop(); }
    void stop() {
        if (!handle) return;
        waveOutReset(handle);
        if (prepared) waveOutUnprepareHeader(handle,&buffer,sizeof(buffer));
        waveOutClose(handle);
        prepared = false;
        handle = nullptr;
    }
    void play(const Plan& plan, int start, bool silent) {
        stop();
        WAVEFORMATEX fmt{WAVE_FORMAT_PCM,2,48000,192000,4,16,0};
        pcm.resize(2*boundary(length));
        for (int i=0; i<boundary(length); i++) {
            auto sample = plan.mix((i+boundary(start))%boundary(length));
            pcm[i*2] = pcm[i*2+1] = silent ? 0 : sample;
        }
        require(waveOutOpen(&handle,WAVE_MAPPER,&fmt,0,0,CALLBACK_NULL)==0,"No 48 kHz audio device");
        buffer = {};
        buffer.lpData = reinterpret_cast<char*>(pcm.data());
        buffer.dwBufferLength = DWORD(pcm.size()*2);
        buffer.dwFlags = WHDR_BEGINLOOP | WHDR_ENDLOOP;
        buffer.dwLoops = 0xffffffff;
        prepared = waveOutPrepareHeader(handle,&buffer,sizeof(buffer))==0;
        require(prepared && waveOutWrite(handle,&buffer,sizeof(buffer))==0,"Audio write failed");
    }
    unsigned position() const {
        MMTIME pos{};
        pos.wType = TIME_SAMPLES;
        require(waveOutGetPosition(handle,&pos,sizeof(pos))==0,"Audio clock failed");
        if (pos.wType == TIME_BYTES) return pos.u.cb/4;
        require(pos.wType == TIME_SAMPLES,"Sample clock unavailable");
        return pos.u.sample;
    }
};

struct Source {
    Decoder decoder;
    SwsContext* scale = nullptr;
    ~Source() { sws_freeContext(scale); }
    QImage read(int n,int width) {
        auto* f = decoder.at(n);
        QImage img(width,width*9/16,QImage::Format_RGB32);
        if (img.isNull()) throw std::bad_alloc();
        scale = sws_getCachedContext(scale,f->width,f->height,AVPixelFormat(f->format),
                                      width,img.height(),AV_PIX_FMT_BGRA,SWS_BILINEAR,
                                      nullptr,nullptr,nullptr);
        require(scale,"Scaler unavailable");
        uint8_t* dst[] = {img.bits(),nullptr,nullptr,nullptr};
        int stride[] = {int(img.bytesPerLine()),0,0,0};
        require(sws_scale(scale,f->data,f->linesize,0,f->height,dst,stride)==img.height(),"Scale failed");
        return img;
    }
};

struct Engine {
    Source a,b;
    int width;
    std::array<unsigned char,256> lut{};
    explicit Engine(std::string mode) : width(mode=="full" ? 3840 : 1920) {
        bool proxy = mode=="proxy";
        require(proxy || mode=="full" || mode=="half","Unknown quality");
        a.decoder.open(proxy ? "A-proxy.mp4":"A.mp4");
        b.decoder.open(proxy ? "B-proxy.mp4":"B.mp4");
        for (int i=0;i<256;i++) lut[i] = std::lround(255*std::pow(i/255.,0.88));
    }
    QImage render(int n,Plan plan) {
        require(n>=0 && n<length,"Timeline range");
        double w = plan.weight(n);
        bool showB = plan.scene(n)%2;
        double dissolve = showB ? 1.-w : w;
        auto& main = showB ? b : a;
        auto& other = showB ? a : b;
        QImage img = main.read(plan.source(n),width);
        int small = width/4;
        if (dissolve>0 || plan.pip) {
            auto layer = other.read(plan.source(n),dissolve>0 ? width : small);
            QPainter p(&img);
            if (dissolve>0) {
                p.setOpacity(dissolve);
                p.drawImage(0,0,layer);
                p.setOpacity(1);
            }
            if (plan.pip) {
                QRect dst(width-small-width/32,width/32,small,small*9/16);
                p.fillRect(dst.adjusted(-3,-3,3,3),QColor("#f4f4ef"));
                p.setRenderHint(QPainter::SmoothPixmapTransform);
                p.drawImage(dst,layer);
            }
        }
        if (plan.grade) {
            auto* p = img.bits();
            for (auto* end=p+img.sizeInBytes(); p<end; p+=4) {
                p[0]=lut[p[0]]; p[1]=lut[p[1]]; p[2]=lut[p[2]];
            }
        }
        return img;
    }
};
inline size_t privateMB() {
    PROCESS_MEMORY_COUNTERS_EX c{};
    require(GetProcessMemoryInfo(GetCurrentProcess(),reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&c),
                                 sizeof(c)), "Process telemetry failed");
    return c.PrivateUsage/1048576;
}
