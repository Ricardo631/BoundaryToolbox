#pragma once
#include <string_view>
#include <cstdint>

namespace brt::bot_pod {
enum class Kind { Unsupported, Direct, Defence, Hive, Medical, Recon };
constexpr int Cooldown(Kind k) {
    return k==Kind::Defence ? 9 : k==Kind::Hive ? 12 : k==Kind::Medical ? 10 : k==Kind::Recon ? 16 : 14;
}
constexpr int FirstSlot(int previous,bool needMedical,int medicalSlot) {
    return needMedical && medicalSlot>=0 ? medicalSlot : previous==0 ? 1 : 0;
}
constexpr int Specialists(bool easy,int count) {
    return count<=1 ? 0 : easy ? (count>=4 ? 3 : count-1) : 1;
}
constexpr bool WorldPoint(float x,float y,float z) {
    constexpr float limit=2097152.f;
    return x>=-limit && x<=limit && y>=-limit && y<=limit && z>=-limit && z<=limit;
}
enum class RouteSource { None, Blackboard, Navigation };
constexpr RouteSource ChooseRoute(bool validBoardGoal,bool reached,bool navigating) {
    if(validBoardGoal && !reached)return RouteSource::Blackboard;
    return navigating ? RouteSource::Navigation : RouteSource::None;
}
constexpr bool LongRoute(float routeSq,float speedSq,float forwardDot,float velocityDot) {
    return routeSq>=900.f*900.f && speedSq>=0 &&
           forwardDot>0 && forwardDot*forwardDot>0.36f*routeSq &&
           (speedSq<60.f*60.f || (velocityDot>0 && velocityDot*velocityDot>0.16f*routeSq*speedSq));
}
enum class RunInput { Idle, Press, Hold, Release };
constexpr RunInput FastMove(bool held,bool blocked,bool forward,float distanceSq) {
    // 起步和松手采用不同距离，避免在阈值附近反复点按。
    if(held)return !blocked && forward && distanceSq>300.f*300.f ? RunInput::Hold : RunInput::Release;
    return !blocked && forward && distanceSq>=900.f*900.f ? RunInput::Press : RunInput::Idle;
}
constexpr bool UsefulAnchor(float distance,float routeLength,float nativeRange) {
    return routeLength>=1800 && distance>=900 && distance<=routeLength && distance<=nativeRange;
}
constexpr Kind Classify(std::string_view cls) {
    if (cls=="PBEMPGrenadeLauncher_BP_C" || cls=="PBGrenadeLauncher_CQB_BP_C" ||
        cls=="BP_PBImpulseGrenadeLauncher_C") return Kind::Direct;
    if (cls=="PBDeployableADSLauncher_BP_C") return Kind::Defence;
    if (cls=="APBAutoMissileLauncher_BP_C") return Kind::Hive;
    if (cls=="PBMedStationLauncher_BP_C") return Kind::Medical;
    if (cls=="PBSensorLauncher_BP_C" || cls=="PBSnapshotGrenadeLauncher_BP_C") return Kind::Recon;
    return Kind::Unsupported;
}
constexpr bool Damaged(float pressure) { return pressure >= 0 && pressure < 0.75f; }
constexpr bool Activate(Kind kind,bool enemyVisible,bool nearlyAimed,bool locked,bool needsMedical,bool covered) {
    switch (kind) {
    case Kind::Direct: return enemyVisible && nearlyAimed;
    case Kind::Defence: return enemyVisible;
    case Kind::Hive: return enemyVisible && locked;
    case Kind::Medical: return needsMedical && !covered;
    default: return false;
    }
}
constexpr bool ReconWindow(bool seesEnemy, bool hasMark, bool quiet, bool needsMedical, int unseenMilliseconds) {
    return !seesEnemy && !hasMark && quiet && !needsMedical && unseenMilliseconds >= 2500;
}
constexpr bool AlignedForModule(float distanceSq, float forwardDot) {
    return distanceSq >= 900.f*900.f && forwardDot>0 && forwardDot*forwardDot>0.36f*distanceSq;
}
constexpr bool BoostSeat(unsigned index) {
    return index % 3 != 0;
}
constexpr bool ReleaseGrapple(bool busy, bool expired, float destinationSq) {
    return busy || expired || destinationSq <= 300.f*300.f;
}
}
