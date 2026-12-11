#pragma once
#include "BotRoute.hpp"

namespace brt::bot_flank {
using namespace brt::bot_route;

// 基准是友方已确认的交战方向。路点须在侧面，且比候选者当前位置更有侧向空间。
inline float Score(Vec helper,Vec cover,Vec contact,Vec point) {
    const auto sub=[](Vec a,Vec b){return Plus(a,Scale(b,-1));};
    const auto facing=sub(contact,cover);
    const float range=std::sqrt(Dot(facing,facing));
    if(!(range>=900.f && range<=5000.f))return -1;
    const auto axis=Scale(facing,1.f/range), step=sub(point,helper), offset=sub(point,cover);
    const auto travel=std::sqrt(Dot(step,step)),depth=Dot(offset,axis);
    if(!(travel>=700.f && travel<=3600.f && depth>=-450.f && depth<=range+600.f))return -1;
    const auto toContact=sub(point,contact);
    const auto contactSq=Dot(toContact,toContact);
    if(!(contactSq>=900.f*900.f && contactSq<=3600.f*3600.f))return -1;
    const auto lateral=[&](Vec v){
        const auto delta=sub(v,Scale(axis,Dot(v,axis)));
        return std::sqrt(Dot(delta,delta));
    };
    const auto side=lateral(offset), current=lateral(sub(helper,cover));
    if(!(side>=700.f && side<=2400.f && side>=current+350.f))return -1;
    return side-.28f*travel-.18f*std::sqrt(contactSq);
}

inline float Progress(Vec origin,Vec goal,Vec now) {
    const auto start=Plus(goal,Scale(origin,-1)), current=Plus(goal,Scale(now,-1));
    return std::sqrt(Dot(start,start))-std::sqrt(Dot(current,current));
}
}
