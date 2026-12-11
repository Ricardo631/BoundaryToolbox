#pragma once
#include "../SDK.hpp"
#include "../Logging/LogManager.h"
#include "PracticeModes.hpp"
#include <Windows.h>

namespace brt::bots {
// 仅显式指定的本机练习房；不改规则类、角色得分、回合目标或类默认对象。
inline bool IsPracticeRoom(const SDK::APBGameMode* mode) {
    char expected[96]{};
    const DWORD len=GetEnvironmentVariableA("BRT_PVE_EXPERIMENTAL_MODE",expected,sizeof(expected));
    return len && len<sizeof(expected) && mode && !mode->IsDefaultObject() && mode->HasAuthority() &&
        PracticeMode(expected,mode->Class->GetName());
}

inline void PracticeRoster(SDK::APBGameMode* mode,bool friendly) {
    using namespace SDK;
    if(!IsPracticeRoom(mode))return;
    if(mode->TeamBotMaxNums.Num()>2 || mode->TeamBotNums.Num()>2 || !UC::FMemory::EngineRealloc){
        ServerLog("[BRT-BOTS] practice roster unavailable");return;
    }
    if(mode->AIControllerClasses.Num()==0){
        const auto path=UKismetSystemLibrary::MakeSoftClassPath(L"/Game/AI/Controller/BP_PBAIController_Normal.BP_PBAIController_Normal_C");
        auto* cls=UKismetSystemLibrary::LoadClassAsset_Blocking(UKismetSystemLibrary::Conv_SoftClassPathToSoftClassRef(path));
        if(!cls || !cls->IsSubclassOf(APBAIController::StaticClass())){
            ServerLog("[BRT-BOTS] practice roster unavailable");return;
        }
        mode->AIControllerClasses.Add(cls);
    }
    // 采用双队练习席位；游戏负责为真人腾位置、选择出生点及计分。
    while(mode->TeamBotNums.Num()<2)mode->TeamBotNums.Add(0);
    while(mode->TeamBotMaxNums.Num()<2)mode->TeamBotMaxNums.Add(0);
    mode->TeamBotMaxNums[0]=friendly?5:0; mode->TeamBotMaxNums[1]=5;
    mode->BotBackfillType=friendly?EPBBotBackfillType::FillWholeTeam:EPBBotBackfillType::Fixed;
    mode->bCanBotsJoinTeamContainsPlayers=friendly;
    mode->EnableBackfillPlayerIfBotsAlreadyInGame(true);
    // 目标玩法会在开场几秒内检查双方。用原版补位一次填完，避免首批角色还未出生便判空队。
    mode->BotBackfillTickInterval=0.25f;
    mode->MaxBotBackfillNumPerTick=10;
    mode->bEnableBots=true;
    ServerLog(friendly?"[BRT-BOTS] practice roster configured friendly=5 enemy=5":
                       "[BRT-BOTS] practice roster configured friendly=0 enemy=5");
}
}
