#pragma once
#include <array>
#include <cmath>

namespace brt::bot_route {
struct Vec { float x,y,z; };
inline Vec Plus(Vec a,Vec b){return {a.x+b.x,a.y+b.y,a.z+b.z};}
inline Vec Scale(Vec a,float s){return {a.x*s,a.y*s,a.z*s};}
inline float Dot(Vec a,Vec b){return a.x*b.x+a.y*b.y+a.z*b.z;}
inline Vec Cross(Vec a,Vec b){return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}
inline Vec Unit(Vec a){const float n=std::sqrt(Dot(a,a));return n>0?Scale(a,1.f/n):Vec{};}
// 舱内直路通常是空的，四周舱壁才是可牵引表面。先看前方，再看相邻四面。
inline std::array<Vec,5> Rays(Vec direction) {
    const auto f=Unit(direction);
    const auto right=Unit(Cross(f,std::abs(f.z)<0.85f?Vec{0,0,1}:Vec{0,1,0}));
    const auto up=Cross(right,f);
    return {f,Unit(Plus(f,Scale(right,.32f))),Unit(Plus(f,Scale(right,-.32f))),
              Unit(Plus(f,Scale(up,.32f))),Unit(Plus(f,Scale(up,-.32f)))};
}
inline float Score(float forward,float sideSquared,float segment,float range,float clearance){
    if(!std::isfinite(forward)||!std::isfinite(sideSquared)||!(clearance>=0 && clearance<range)||
       !(forward>=900.f && forward<=segment && forward>clearance+300.f) ||
       !(sideSquared>=0 && sideSquared<=forward*forward*.13f) ||
       forward*forward+sideSquared>range*range)return -1;
    return forward-.75f*std::sqrt(sideSquared);
}
}
