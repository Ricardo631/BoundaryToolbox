#pragma once
#include "BotRoute.hpp"
#include <array>

namespace brt::team_move {
using namespace brt::bot_route;
// 以队友的局部坐标选侧后方位置，翻滚或垂直飞行时保留相对队形。
inline Vec Offset(Vec forward, Vec right, unsigned slot) {
    const auto up = Unit(Cross(forward,right));
    const float side = (slot & 1) ? 430.f : -430.f;
    const float height = (slot & 2) ? 320.f : -320.f;
    return Plus(Scale(forward,-480.f),Plus(Scale(right,side),Scale(up,height)));
}
struct Pair {
    struct Pick { int index=-1; float cost=1.e30f; };
    std::array<Pick,2> picks{};
    void Offer(int index, float distanceSq, bool reserved, bool continuing) {
        if(!(distanceSq>=0 && distanceSq<1.e25f))return;
        const float cost=reserved ? -1.f : distanceSq*(continuing ? .7f : 1.f);
        if(cost<picks[0].cost){picks[1]=picks[0];picks[0]={index,cost};}
        else if(cost<picks[1].cost)picks[1]={index,cost};
    }
    bool Selected(int i) const {return i>=0 && (picks[0].index==i || picks[1].index==i);}
};
}
