#pragma once

#include "../SDK/Engine_classes.hpp"
#include "../SDK/ProjectBoundary_classes.hpp"
#include "../Logging/LogManager.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace brt::dusty {
using namespace SDK;

// 以原版地图静态模型的厘米坐标生成无顺序指纹，供房主与后来加入的玩家核对。
struct Field {
    int rocks = 0;
    int collidable = 0;
    uint32_t digest = 2166136261u;
};
inline Field Measure(ULevel* level) {
    Field field;
    std::vector<uint32_t> positions;
    for (auto* actor : level->Actors) {
        if (!actor || !actor->Class || actor->Class->GetName().rfind("BP_PBAsteroid_", 0) != 0) continue;
        const auto pos = actor->K2_GetActorLocation();
        auto key = static_cast<uint32_t>(std::lround(pos.X));
        key = 16777619u * key ^ static_cast<uint32_t>(std::lround(pos.Y));
        key = 16777619u * key ^ static_cast<uint32_t>(std::lround(pos.Z));
        positions.push_back(key);
        if (actor->GetActorEnableCollision()) ++field.collidable;
    }
    std::sort(positions.begin(), positions.end());
    field.rocks = static_cast<int>(positions.size());
    for (const auto key : positions) field.digest = field.digest * 16777619u ^ key;
    return field;
}

inline APBMapRandomSpawnActor* Generator(UWorld* world) {
    for (auto* layer : world->StreamingLevels) {
        if (!layer || !layer->LoadedLevel || !layer->LoadedLevel->bIsVisible) continue;
        auto* level = layer->LoadedLevel;
        if (!level->Outer || level->Outer->GetName() != "Dusty-Art4") continue;
        for (auto* actor : level->Actors) {
            if (actor && actor->Class && actor->Class->GetName() == "BP_PBRandomSpawnMapActor_Child_C" &&
                actor->IsA(APBMapRandomSpawnActor::StaticClass())) return static_cast<APBMapRandomSpawnActor*>(actor);
        }
    }
    return nullptr;
}

inline void Tick(UWorld* world, bool server) {
    using Clock = std::chrono::steady_clock;
    static Clock::time_point next{}, since{};
    static UWorld* previousWorld = nullptr;
    static APBMapRandomSpawnActor* previous = nullptr;
    static int observedSeed = 0;
    static bool sent = false;
    const auto now = Clock::now();
    if (now < next) return;
    next = now + std::chrono::seconds(1);
    if (world != previousWorld) {
        previousWorld = world;
        previous = nullptr;
        sent = false;
    }
    if (!world || !world->PersistentLevel || !world->GameState || world->GetName() != "Dusty") return;
    // 场景始终由游戏自己的生成器建模，等当前世界的流式区域实际注册完毕后再补一次通知。
    auto* actor = Generator(world);
    if (!actor) { previous = nullptr; sent = false; return; }
    if (actor != previous || actor->RandomSeed != observedSeed) {
        previous = actor;
        observedSeed = actor->RandomSeed;
        since = now;
        sent = false;
        return;
    }
    if (sent || now - since < std::chrono::seconds(3) || !actor->AvailableVolumeDataAsset || !actor->RootComponent) return;
    int regions = 0;
    for (auto* component : actor->RootComponent->AttachChildren)
        if (component && component->IsA(UPBSphereComponent::StaticClass())) ++regions;
    if (regions != 5) return;
    const auto log = [server, actor](const Field& f, const char* action) {
        const auto msg = std::string("[BRT-DUSTY] ") + (server ? "server " : "client ") + action +
            " seed=" + std::to_string(actor->RandomSeed) + " nodes=" + std::to_string(actor->AssetVolumeNodeArray.Num()) +
            " count=" + std::to_string(f.rocks) + " collision=" + std::to_string(f.collidable) +
            " layout=" + std::to_string(f.digest);
        if (server) ServerLog(msg); else ClientLog(msg);
    };
    auto field = Measure(world->PersistentLevel);
    if (field.rocks) { sent = true; log(field, "existing"); return; }
    // 精确绑定零售蓝图覆盖的事件，仅这个固定、无参数的关卡回调。
    auto* ready = actor->Class->GetFunction("BP_PBRandomSpawnMapActor_C", "K2_RandomSeedReady");
    if (!ready) return;
    if (!actor->AssetVolumeNodeArray.Num() || !actor->AssetVolumeNodeIndexArray.Num()) actor->InitLoadAsset();
    if (!actor->AssetVolumeNodeArray.Num() || actor->AssetVolumeNodeArray.Num() != actor->AssetVolumeNodeIndexArray.Num()) return;
    sent = true;
    actor->ProcessEvent(ready, nullptr);
    log(Measure(world->PersistentLevel), "generated");
}
}
