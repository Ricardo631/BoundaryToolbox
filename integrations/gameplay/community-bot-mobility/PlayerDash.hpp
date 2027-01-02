#pragma once
#include <Windows.h>
#include <array>
#include <string>

namespace brt::player_dash {
using namespace SDK;

inline APBDashModule* StockJet(APBCharacter* pawn) {
    if (!pawn || !pawn->PBPlayerState || pawn->PBPlayerState->bIsABot || !pawn->IsAlive()) return nullptr;
    auto* module = pawn->GetCurrentMobilityModule();
    if (!UKismetSystemLibrary::IsValid(module) || module->OwnerCharacter != pawn ||
        !module->IsA(APBDashModule::StaticClass())) return nullptr;
    auto* jet = static_cast<APBDashModule*>(module);
    // 原生双充能 J.E.T.；重算角色运动配置时，已延长的模块也要同步。
    const float t = jet->DataConfig.DashConstantTime;
    return jet->DataConfig.UseTimes == 2 && (t == 0.15f || t == 0.40f) &&
           jet->MovementConfig.MaxDashSpeed == 1500.f ? jet : nullptr;
}

inline void Extend(APBDashModule* jet) {
    // 装配窗口负责让原生复制阶段看到延长值；运行时不重写推力、质量或角色加速度。
    jet->DataConfig.DashConstantTime = 0.40f;
}

// 按同一角色和同一模块的实际扣次采样；连按时在第二段开始前结算第一段。
struct Sample {
    APBCharacter* owner{};
    APBDashModule* module{};
    int remaining{}, stage{};
    ULONGLONG since{};
    FVector start{};
    void Observe(APBDashModule* jet, ULONGLONG now) {
        if (!jet) { *this = {}; return; }
        auto* pawn = jet->OwnerCharacter;
        const int charges = jet->CurrentUseTimes;
        if (charges < 0 || charges > 2) { *this = {}; return; }
        if (module != jet || owner != pawn) {
            *this = {pawn, jet, charges};
            return;
        }
        const bool spent = remaining == charges + 1;
        remaining = charges;
        const auto elapsed = now - since;
        if (stage && (spent || elapsed >= 500)) {
            if (elapsed > 0 && elapsed <= 1000) {
                const auto end = pawn->K2_GetActorLocation();
                const auto x = end.X - start.X, y = end.Y - start.Y, z = end.Z - start.Z;
                const auto cm = std::sqrt(x*x + y*y + z*z);
                if (cm >= 0 && cm < 100000)
                    ServerLog("[BRT-DASH] stage=" + std::to_string(stage) + " ms=" + std::to_string(elapsed) +
                              " travel=" + std::to_string(static_cast<int>(cm)));
            }
            stage = 0;
        }
        if (spent) {
            stage = 2 - charges;
            since = now;
            start = pawn->K2_GetActorLocation();
        }
    }
};

inline void Server(UNetDriver* driver) {
    static const bool local = GetEnvironmentVariableW(L"BRT_LOCAL_SPAWN_ROOM",nullptr,0) > 1;
    if (!local || !driver || driver->ServerConnection) return;
    static thread_local std::array<Sample,16> samples{};
    const auto now = GetTickCount64();
    size_t i = 0;
    for (auto* connection : driver->ClientConnections) {
        auto* pc=connection ? connection->PlayerController : nullptr;
        auto* pawn=pc ? pc->Pawn : nullptr;
        auto* jet = pawn && pawn->IsA(APBCharacter::StaticClass()) ? StockJet(static_cast<APBCharacter*>(pawn)) : nullptr;
        if (jet) Extend(jet);
        if (i < samples.size()) samples[i++].Observe(jet, now);
    }
    while (i < samples.size()) samples[i++] = {};
}
}
