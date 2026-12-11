#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace brt::bot_aim {
struct Offset { float yaw{},pitch{}; };
struct Correction {
    unsigned targetShots=0, samples=0;
    int64_t requested=-1, firingSince=-1;
    int initialClip=-1, shots=0;
    float side=1.f,rise=1.f;

    void Begin(unsigned seed,unsigned sequence,int64_t ms,int clip) {
        *this={};
        // 每席每数轮短暂修正一次，不给连续交战固定同一侧。
        const unsigned pattern=seed^((sequence+1)*0x9e3779b9u);
        if(pattern%3!=0 || clip<2)return;
        targetShots=2+(pattern>>8)%3;requested=ms;initialClip=clip;
        side=(pattern&8)?1.f:-1.f;rise=(pattern&16)?1.f:-1.f;
    }

    Offset Sample(int64_t ms,int clip,float range) {
        if(!targetShots || ms<requested || ms-requested>2000 || clip<0 || clip>initialClip ||
           !std::isfinite(range) || range<250.f || range>6500.f)return {};
        const int observed=initialClip-clip;
        if(observed>0 && firingSince<0)firingSince=ms;
        if(firingSince>=0 && ms-firingSince>1250)return {};
        shots=observed;
        if(static_cast<unsigned>(shots)>=targetShots)return {};
        const float amplitude=(std::clamp)(std::atan2(120.f,range)*57.29578f,1.05f,5.5f);
        const float decay=1.f-0.68f*shots/targetShots;
        ++samples;
        return {side*amplitude*decay,rise*amplitude*decay*.38f};
    }
};
}
