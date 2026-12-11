#pragma once
#include "BotPodPolicy.hpp"

namespace brt::bot_medical {
// 已接受治疗和站点覆盖都属于伤员，不属于观察他的干员。
template<class T> struct PatientChoice {
    T patient{};
    float distance=1000.f;
    template<class Covered>
    void Consider(T who,float range,float pressure,bool receiving,Covered covered) {
        if(!(range>=0 && range<=distance) || (patient && range==distance) ||
           !brt::bot_pod::Damaged(pressure) || receiving || covered(who))return;
        patient=who;distance=range;
    }
};
constexpr bool Active(bool scans,bool disabled,bool friendly,float radius) {
    return scans && !disabled && friendly && radius>0;
}
constexpr bool Covers(float distance,float radius) {
    return distance>=0 && distance<=radius;
}
enum class Support { None, Deploy, Approach };
constexpr Support Decide(bool equipped,bool untreated,bool carrierCovered,bool carrierDamaged,bool safeToApproach) {
    if(!equipped || !untreated)return Support::None;
    if(!carrierCovered)return Support::Deploy;
    return !carrierDamaged && safeToApproach ? Support::Approach : Support::None;
}
}
