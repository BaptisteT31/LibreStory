// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "monitor.hpp"
#include "angles.hpp"

struct Stress {
    Engine engine;
    Source angle;
    Plan edit;
    bool cache=false;
    ReverseWindow<QImage> reverse;
    explicit Stress(const std::string& mode) : engine(mode) {
        angle.decoder.open(mode=="proxy" ? "A-proxy.mp4" : "A.mp4");
        edit.roll=-8;
    }
    QImage render(int frame) {
        auto image=engine.render(frame,edit);
        auto thumb=reverse.angle(frame,cache,[this](int i){return angle.read(i,engine.width/4);});
        if (thumb.isNull()) return image;
        QPainter p(&image);
        int x=engine.width/32 + (frame%15)*engine.width/600;
        int y=image.height()-thumb.height()-engine.width/32;
        p.setOpacity(0.82);
        p.drawImage(x,y,thumb);
        p.end();
        return image;
    }
};
