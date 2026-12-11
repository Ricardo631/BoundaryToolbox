#pragma once
#include "RoomHttp.hpp"
#include "SDK/ProjectBoundary_parameters.hpp"
#include <chrono>
#include <thread>

namespace brt::career {
// 只消费专服为真人控制器构造的最终结果。工作线程不持有任何 UE 对象。
inline void Observe(SDK::UObject* object, void* args) {

    if (!args || !object || !object->IsA(SDK::APBPlayerController::StaticClass())) return;
    try {
        auto room = brt::spawn::RoomHttp::FromLocalServer();
        if (!room) return;
        auto* pc = static_cast<SDK::APBPlayerController*>(object);

        auto* world = SDK::UWorld::GetWorld();
        if (!world || !world->AuthorityGameMode || !world->GameState || !SDK::UKismetSystemLibrary::IsValid(pc->PlayerState) ||
            !pc->PlayerState->IsA(SDK::APBPlayerState::StaticClass())) return;
        auto* ps = static_cast<SDK::APBPlayerState*>(pc->PlayerState);
        if (ps->bIsABot || ps->bIsInactive || !ps->bHasEverPlayAsCharacterInMatch) return;
        bool listed = false;
        for (auto* member : world->GameState->PlayerArray) listed |= member == ps;
        if (!listed || ps->NumKills < 0 || ps->NumDeaths < 0) return;
        const auto& result = static_cast<SDK::Params::PBPlayerController_ClientMatchHasEnded*>(args)->MatchResult;
        auto team = ps->GetTeamId();
        const auto winner = result.MatchWinnerTeamID;
        const char* outcome = (team < 0 || winner < 0 || team >= result.TeamMatchScores.Num() || winner >= result.TeamMatchScores.Num())
            ? "unknown" : (team == winner ? "win" : "loss");
        auto body = brt::spawn::Json{{"player",ps->GetDefaultIDStr().ToString()},
            {"kills",ps->NumKills},{"deaths",ps->NumDeaths},{"outcome",outcome}};
        std::thread([room=*room,body=std::move(body)] {
            for (int attempt=0; attempt<3; ++attempt) {
                try { room.Settle(body); return; } catch (...) { std::this_thread::sleep_for(std::chrono::milliseconds(200)); }
            }
        }).detach();
    } catch (...) { /* 统计不可用不阻断游戏原生结算。 */ }
}
}
