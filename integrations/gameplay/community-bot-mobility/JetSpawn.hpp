#pragma once
#include "BotBirthKit.hpp"
#include <Windows.h>

namespace brt::player_dash {
using namespace SDK;
inline APBDashModule* JetDefaults() {
    using namespace brt::bot_birth;
    auto* manager=static_cast<UPBDataTableManager*>(
        USubsystemBlueprintLibrary::GetEngineSubsystem(UPBDataTableManager::StaticClass()));
    if(!manager)return nullptr;
    const auto* row=Find<FPBMobilityDefinitionRow>(manager->MobilityDefinitionDataTable.Get(),
        "PBMobilityDefinitionRow",Name("FCM-DASH"));
    auto* cls=row?UKismetSystemLibrary::LoadClassAsset_Blocking(row->MobilityClass):nullptr;
    if(!cls || !cls->IsSubclassOf(APBDashModule::StaticClass()) || !cls->DefaultObject)return nullptr;
    auto* jet=static_cast<APBDashModule*>(cls->DefaultObject);
    return jet->MovementConfig.MaxDashSpeed==1500.f && jet->DataConfig.UseTimes==2 &&
           jet->DataConfig.DashConstantTime==.15f ? jet : nullptr;
}
// 原生移动组件在装配时复制阶段时长。服务器只在同步生成这一件装备时提供调整值。
struct SpawnWindow {
    APBDashModule* prototype{};
    explicit SpawnWindow(bool enable) : prototype(enable ? JetDefaults() : nullptr) {
        if(prototype)prototype->DataConfig.DashConstantTime=.40f;
    }
    SpawnWindow(const SpawnWindow&)=delete;
    ~SpawnWindow(){
        if(prototype && prototype->DataConfig.DashConstantTime==.40f)
            prototype->DataConfig.DashConstantTime=.15f;
    }
};
inline bool NeedsWindow(APBCharacter* character,const FPBRoleNetworkConfig* loadout){
    if(!character || !loadout || !character->HasAuthority() || GetEnvironmentVariableW(L"BRT_LOCAL_SPAWN_ROOM",nullptr,0)!=41)return false;
    auto* state=character->PBPlayerState;
    if(!state){
        auto* controller=character->GetController();
        if(controller && controller->PlayerState && controller->PlayerState->IsA(APBPlayerState::StaticClass()))
            state=static_cast<APBPlayerState*>(controller->PlayerState);
    }
    if(!state || state->bIsABot)return false;
    const auto id=loadout->MobilityModuleData.MobilityModuleID;
    return brt::bot_birth::Base(id,loadout->CharacterID.ToString())==brt::bot_birth::Name("FCM-DASH");
}
}
