#pragma once
#include "../SDK.hpp"
#include "../Logging/LogManager.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>

namespace brt::bot_probe {
using namespace SDK;

inline bool Valid(UObject* object) {
    return object && UKismetSystemLibrary::IsValid(object);
}

inline bool BotOwned(APBSensor* probe) {
    if (Valid(probe->OwnerPlayerState)) return probe->OwnerPlayerState->bIsABot;
    auto* pawn = probe->OwnerPawn;
    if (!Valid(pawn)) pawn = probe->GetInstigator();
    return Valid(pawn) && Valid(pawn->PlayerState) && pawn->PlayerState->bIsABot;
}

inline float LengthSquared(FVector point) {
    return point.X*point.X + point.Y*point.Y + point.Z*point.Z;
}

inline float DistanceSquared(FVector a, FVector b) {
    return LengthSquared({a.X-b.X, a.Y-b.Y, a.Z-b.Z});
}

inline bool Inside(APBSurviveVolume* volume, FVector point) {
    if (!Valid(volume) || volume->IsActorBeingDestroyed() || !Valid(volume->BrushComponent)) return false;
    FVector center{}, extent{}, closest{};
    volume->GetActorBounds(false, &center, &extent, false);
    constexpr float edge = 50.f;
    if (!(extent.X > 0 && extent.Y > 0 && extent.Z > 0 &&
          std::abs(center.X-point.X) <= extent.X+edge &&
          std::abs(center.Y-point.Y) <= extent.Y+edge &&
          std::abs(center.Z-point.Z) <= extent.Z+edge)) return false;
    const auto distance = volume->BrushComponent->GetClosestPointOnCollision(point, &closest, {});
    // 部分原版刷体只有包围盒。查询未提供距离时保留该边界。
    return distance <= edge;
}

struct PlayArea {
    FVector lower{}, upper{};
    int points{};

    void Include(FVector point) {
        if (!std::isfinite(LengthSquared(point))) return;
        if (points++ == 0) {
            lower = upper = point;
            return;
        }
        lower = {(std::min)(lower.X, point.X), (std::min)(lower.Y, point.Y), (std::min)(lower.Z, point.Z)};
        upper = {(std::max)(upper.X, point.X), (std::max)(upper.Y, point.Y), (std::max)(upper.Z, point.Z)};
    }

    bool Inside(FVector point) const {
        constexpr float margin = 3000.f;
        return point.X >= lower.X-margin && point.X <= upper.X+margin &&
               point.Y >= lower.Y-margin && point.Y <= upper.Y+margin &&
               point.Z >= lower.Z-margin && point.Z <= upper.Z+margin;
    }
};

inline const PlayArea& EstimateArea(UWorld* world) {
    static thread_local PlayArea area;
    static thread_local FWeakObjectPtr previous;
    static thread_local std::chrono::steady_clock::time_point refresh{};
    const auto current = UKismetSystemLibrary::Conv_ObjectToSoftObjectReference(world).WeakPtr;
    const auto now = std::chrono::steady_clock::now();
    if (current.ObjectIndex == previous.ObjectIndex && current.ObjectSerialNumber == previous.ObjectSerialNumber &&
        now < refresh) return area;
    previous = current;
    refresh = now + std::chrono::seconds(5);
    area = {};
    // 有些 PvE 层没有加载生存体积，用当前世界的玩法点估算外缘。
    for (auto* type : {APBTeamStart::StaticClass(), AWSWaypoint::StaticClass(), APBCapturableZoneV2::StaticClass()}) {
        TArray<AActor*> landmarks;
        UGameplayStatics::GetAllActorsOfClass(world, type, &landmarks);
        for (auto* actor : landmarks)
            if (Valid(actor) && !actor->IsActorBeingDestroyed()) area.Include(actor->K2_GetActorLocation());
    }
    return area;
}

struct Track {
    int index{}, serial{};
    FVector firstPoint{};
    bool seenInside{};
};

inline void Tick(UWorld* world) {
    static thread_local std::chrono::steady_clock::time_point next{};
    static thread_local std::array<Track,64> tracked{};
    const auto now = std::chrono::steady_clock::now();
    if (now < next) return;
    next = now + std::chrono::milliseconds(250);
    TArray<AActor*> actors;
    UGameplayStatics::GetAllActorsOfClass(world, APBSensor::StaticClass(), &actors);
    if (actors.Num() == 0) {
        tracked = {};
        return;
    }
    TArray<AActor*> volumes;
    std::array<Track,64> current{};
    unsigned count = 0;
    bool queried = false;
    const PlayArea* estimate = nullptr;
    for (auto* actor : actors) {
        if (!Valid(actor) || !actor->HasAuthority() || actor->IsActorBeingDestroyed()) continue;
        auto* probe = static_cast<APBSensor*>(actor);
        if (!BotOwned(probe)) continue;
        const auto reference = UKismetSystemLibrary::Conv_ObjectToSoftObjectReference(probe).WeakPtr;
        if (reference.ObjectSerialNumber <= 0) continue;
        const auto point = probe->K2_GetActorLocation();
        if (!queried) {
            UGameplayStatics::GetAllActorsOfClass(world, APBSurviveVolume::StaticClass(), &volumes);
            if (volumes.Num() == 0) estimate = &EstimateArea(world);
            queried = true;
        }
        const bool haveEstimate = estimate && estimate->points >= 2;
        bool inside = haveEstimate && estimate->Inside(point);
        for (auto* volume : volumes)
            if (Inside(static_cast<APBSurviveVolume*>(volume), point)) {
                inside = true;
                break;
            }
        Track track{reference.ObjectIndex, reference.ObjectSerialNumber, point, inside};
        for (const auto& prior : tracked)
            if (prior.serial == track.serial && prior.index == track.index) {
                track.firstPoint = prior.firstPoint;
                track.seenInside |= prior.seenInside;
                break;
            }
        // 显式越界需要有效地图边界。只对尚未附着且仍在飞的探针应用后备上限。
        const bool outside = !inside && (track.seenInside || haveEstimate);
        const bool flying = !probe->GetAttachParentActor() && LengthSquared(probe->GetVelocity()) > 25.f;
        const bool drifted = !inside && flying &&
            (probe->GetGameTimeSinceCreation() >= 25.f || DistanceSquared(track.firstPoint, point) >= 18000.f*18000.f);
        if (outside || drifted) {
            probe->K2_DestroyActor();
            ServerLog(outside ? "[BRT-BOT-POD] probe removed outside map" : "[BRT-BOT-POD] probe removed flight limit");
        } else if (count < current.size()) {
            current[count++] = track;
        }
    }
    tracked = current;
}
}
