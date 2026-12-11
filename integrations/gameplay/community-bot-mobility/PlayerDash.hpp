#pragma once
#include <Windows.h>

namespace brt::player_dash {
using namespace SDK;

inline APBDashModule* StockJet(APBCharacter* pawn) {
    if (!pawn || !pawn->PBPlayerState || pawn->PBPlayerState->bIsABot || !pawn->IsAlive()) return nullptr;
    auto* module = pawn->GetCurrentMobilityModule();
    if (!UKismetSystemLibrary::IsValid(module) || module->OwnerCharacter != pawn ||
        !module->IsA(APBDashModule::StaticClass())) return nullptr;
    auto* jet = static_cast<APBDashModule*>(module);
    // 保留活动装备的参数；只延长零售 J.E.T. 的等速推进段。
    return jet->DataConfig.DashConstantTime == 0.15f && jet->MovementConfig.MaxDashSpeed == 1500.f ? jet : nullptr;
}

inline void Extend(APBDashModule* jet) { jet->DataConfig.DashConstantTime = 0.40f; }

inline void Server(UNetDriver* driver) {
    static const bool local = GetEnvironmentVariableW(L"BRT_LOCAL_SPAWN_ROOM",nullptr,0) > 1;
    if (!local || !driver || driver->ServerConnection) return;
    for (auto* connection : driver->ClientConnections) {
        auto* pc=connection ? connection->PlayerController : nullptr;
        auto* pawn=pc ? pc->Pawn : nullptr;
        if (!pawn || !pawn->IsA(APBCharacter::StaticClass())) continue;
        if (auto* jet=StockJet(static_cast<APBCharacter*>(pawn))) Extend(jet);
    }
}
}
