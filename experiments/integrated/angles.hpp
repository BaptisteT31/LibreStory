// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <vector>
#include <stdexcept>

// The third angle uses 15-frame slots, two gaps and one reverse clip.
inline int overlayIndex(int frame) {
    int slot=frame/15,offset=frame%15;
    if (slot==5 || slot==17) return -1;
    return (slot*71+11)%220 + (slot==12 ? 14-offset : offset);
}

template<class Frame> struct ReverseWindow {
    std::vector<Frame> decoded;
    int start=-1;
    template<class Read>
    Frame get(int target,int low,int high,Read read) {
        if (target<low || target>=high || low<0 || high-low>15)
            throw std::invalid_argument("Invalid reverse window");
        if (start!=low || int(decoded.size())!=high-low) {
            decoded.clear();
            start=-1;
            for (int i=low;i<high;++i) decoded.emplace_back(read(i));
            start=low;
        }
        return decoded.at(target-low);
    }
    void reset() { decoded.clear(); start=-1; }
    template<class Read>
    Frame angle(int n,bool cache,Read read) {
        auto index=overlayIndex(n);
        if (cache && n>=180 && n<195)
            return get(index,overlayIndex(194),overlayIndex(180)+1,read);
        reset();
        return index<0 ? Frame{} : read(index);
    }
};
