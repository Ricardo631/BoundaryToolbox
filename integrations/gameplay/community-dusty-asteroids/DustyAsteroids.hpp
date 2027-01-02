#pragma once

#include "../SDK/Engine_classes.hpp"
#include "../SDK/ProjectBoundary_classes.hpp"
#include "../Logging/LogManager.h"
#include "DustyRecovery.hpp"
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
        if (!layer || !layer->LoadedLevel || !layer->LoadedLevel->bIsVisible || !UKismetSystemLibrary::IsValid(layer->LoadedLevel)) continue;
        auto* level = layer->LoadedLevel;
        if (!level->Outer || level->Outer->GetName() != "Dusty-Art4") continue;
        for (auto* actor : level->Actors) {
            if (actor && actor->Class && actor->Class->GetName() == "BP_PBRandomSpawnMapActor_Child_C" &&
                UKismetSystemLibrary::IsValid(actor) && actor->IsA(APBMapRandomSpawnActor::StaticClass())) return static_cast<APBMapRandomSpawnActor*>(actor);
        }
    }
    return nullptr;
}

inline void Tick(UWorld* world, bool server) {
    using namespace std::chrono;
    static steady_clock::time_point next{};
    static UWorld* previousWorld{};
    static APBMapRandomSpawnActor* previous{};
    static int seed{};
    static Recovery recovery;
    const auto clock = steady_clock::now();
    if (clock < next) return;
    next = clock + seconds(1);
    if (!world || !world->PersistentLevel || !world->GameState || world->GetName() != "Dusty") {
        previousWorld = nullptr;
        previous = nullptr;
        return;
    }

    auto* actor = Generator(world);
    if (!actor) { previous = nullptr; return; }
    const auto now = duration_cast<milliseconds>(clock.time_since_epoch()).count();
    if (world != previousWorld || actor != previous || actor->RandomSeed != seed) {
        previousWorld = world;
        previous = actor;
        seed = actor->RandomSeed;
        recovery.Bind(now);
        return;
    }
    if (recovery.finished || now < recovery.due || !actor->RootComponent || !actor->AvailableVolumeDataAsset) return;
    int regions = 0;
    for (auto* c : actor->RootComponent->AttachChildren)
        if (c && c->IsA(UPBSphereComponent::StaticClass())) ++regions;
    if (regions != 5) return;

    const auto log = [server, actor](const Field& f, const char* action) {
        const auto msg = std::string("[BRT-DUSTY] ") + (server ? "server " : "client ") + action +
            " seed=" + std::to_string(actor->RandomSeed) + " nodes=" + std::to_string(actor->AssetVolumeNodeArray.Num()) +
            " count=" + std::to_string(f.rocks) + " collision=" + std::to_string(f.collidable) +
            " layout=" + std::to_string(f.digest);
        if (server) ServerLog(msg); else ClientLog(msg);
    };
    auto field = Measure(world->PersistentLevel);
    switch (recovery.Observe(now, field.rocks > 0)) {
    case Step::Existing: log(field, "existing"); return;
    case Step::Generated: log(field, "generated"); return;
    case Step::Failed: log(field, "failed"); return;
    case Step::Wait: return;
    case Step::Inspect: break;
    }

    // 地图自行生成时不再干预；初始化也可能同步生成，下一次观测后再决定。
    if (recovery.NeedsInitialize(actor->AssetVolumeNodeArray.Num(), actor->AssetVolumeNodeIndexArray.Num())) {
        log(field, "pending");
        actor->Initialize();
        return;
    }
    if (!recovery.CanSpawn(actor->AssetVolumeNodeArray.Num(), actor->AssetVolumeNodeIndexArray.Num())) {
        log(field, "pending");
        return;
    }
    // 仅调用当前关卡蓝图的无参事件。旧版地图缺少该入口时保留原来的种子回调。
    auto* spawn = actor->Class->GetFunction("BP_PBRandomSpawnMapActor_C", "SpawnFun");
    if (!spawn) spawn = actor->Class->GetFunction("BP_PBRandomSpawnMapActor_Child_C", "SpawnFun");
    if (spawn && KnownSpawnFrame(spawn->Size)) {
        recovery.requested = true;
        log(field, "pending");
        const auto flag = UKismetStringLibrary::Conv_StringToName(L"LoadComplete");
        UKismetSystemLibrary::SetBoolPropertyByName(actor, flag, true);
        // 只支持已核对的地图事件，提供清零且对齐的存储；不假定未知版本兼容。
        alignas(16) unsigned char frame[RetailSpawnFrame]{};
        actor->ProcessEvent(spawn, frame);
    } else if (auto* ready = actor->Class->GetFunction("BP_PBRandomSpawnMapActor_C", "K2_RandomSeedReady");
        ready && ready->Size == 0) {
        recovery.requested = true;
        log(field, "pending");
        actor->ProcessEvent(ready, nullptr);
    }
    // 不在蓝图回调后解引用旧 actor；下次从可见的关卡重新确认模型数。
}
}
