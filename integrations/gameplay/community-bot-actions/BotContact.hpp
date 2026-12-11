#pragma once
#include <cstdint>

namespace brt::bot_contact {
enum class Decision { Investigate, Confirm, Engage };
enum class Difficulty { Easy, Normal, Hard };
constexpr int64_t MemoryMs=800;
constexpr int64_t ReactionMs(Difficulty level,unsigned seed) {
    switch(level){
        case Difficulty::Easy:return 650+seed%301;
        case Difficulty::Hard:return 200+seed%101;
        default:return 400+seed%251;
    }
}
constexpr const char* Label(Difficulty level) {
    return level==Difficulty::Easy?"easy":level==Difficulty::Hard?"hard":"normal";
}
struct Contact {
    uint64_t actor{};
    int64_t first=-1,last=-1,lastEngaged=-1;
    Decision Observe(uint64_t id,int64_t now,bool sees,unsigned seed,Difficulty level){
        if(actor!=id){*this={};actor=id;}
        if(!id || !sees){first=last=-1;return Decision::Investigate;}
        if(last<0 || now<last || now-last>450)first=now;
        last=now;
        // 只在重新看见同一目标时使用记忆；遮挡期间没有开火许可。
        const bool remembered=lastEngaged>=0 && now>=lastEngaged && now-lastEngaged<=MemoryMs;
        if(!remembered && now-first<ReactionMs(level,seed))return Decision::Confirm;
        lastEngaged=now;
        return Decision::Engage;
    }
};
}
