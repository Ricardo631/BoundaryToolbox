#pragma once
#include "JetSpawn.hpp"
#include "BotBirthKit.hpp"
#include <optional>

namespace brt::bot_mobility {
using namespace SDK;

inline std::optional<FPBRoleNetworkConfig> WithRecon(UPBDataTableManager* manager, const FPBCharacterDefinitionRow& role,
                                                    const FPBRoleNetworkConfig& stock, const std::string& owner) {
    using namespace brt::bot_birth;
    const auto id = Name(owner == "PROBE" ? "INFO-PROBE" : "INFO-SNAPSHOT");
    const auto hive = Name("MISSILE-HIVE");
    const auto left = stock.LeftLauncherData.ID;
    const auto right = stock.RightLauncherData.ID;
    if (Base(left, owner) == id || Base(right, owner) == id || role.CustomScope.PodScope.Num() > 64) return {};
    FName scoped{};
    for (auto allowed : role.CustomScope.PodScope)
        if (Base(allowed, owner) == id) {
            scoped = allowed;
            break;
        }
    if (scoped == FName{}) return {};
    const auto* definition = Find<FPBPodDefinitionRow>(manager->PodDefinitionDataTable.Get(), "PBPodDefinitionRow", id);
    const auto* cls = definition ? UKismetSystemLibrary::LoadClassAsset_Blocking(definition->PodClass) : nullptr;
    if (!cls || !cls->IsSubclassOf(APBLauncher::StaticClass()) ||
        brt::bot_pod::Classify(cls->GetName()) != brt::bot_pod::Kind::Recon) return {};

    const bool useLeft = left == FName{} || (right != FName{} && Base(left, owner) != hive);
    const auto old = useLeft ? left : right;
    const auto slot = useLeft ? EPBCharacterSlotType::LeftPod : EPBCharacterSlotType::RightPod;
    auto config = stock;
    auto& inventory = config.InventoryData;
    int found = -1;
    for (int i = 0; i < inventory.CharacterSlots.Num(); ++i) {
        if (inventory.CharacterSlots[i] != slot) continue;
        if (found >= 0 || Base(inventory.InventoryItems[i], owner) != Base(old, owner)) return {};
        found = i;
    }
    auto& pod = useLeft ? config.LeftLauncherData : config.RightLauncherData;
    pod = {old == FName{} || old == Base(old, owner) ? id : scoped, {}};
    if (found >= 0) {
        auto& item = inventory.InventoryItems[found];
        item = item == FName{} || item == Base(item, owner) ? id : scoped;
    } else if (old == FName{} && inventory.CharacterSlots.Num() > 0) {
        if (inventory.CharacterSlots.Num() >= 7) return {};
        inventory.CharacterSlots.Add(slot);
        inventory.InventoryItems.Add(scoped);
    }
    ServerLog("[BRT-BOT-POD] scouting loadout selected");
    return config;
}

inline std::optional<FPBRoleNetworkConfig> WithEquipment(APBCharacter* pawn, const FPBRoleNetworkConfig& stock) {
    if (!pawn || !pawn->HasAuthority()) return {};
    const auto* controller = pawn->GetController();
    if (controller && !controller->IsA(APBAIController::StaticClass())) return {};
    const auto* state = pawn->PBPlayerState;
    if (!state && controller && controller->PlayerState && controller->PlayerState->IsA(APBPlayerState::StaticClass()))
        state = static_cast<APBPlayerState*>(controller->PlayerState);
    if (!state || !state->bIsABot) return {};

    auto owner = stock.CharacterID.ToString();
    if (owner.starts_with("AI_")) owner.erase(0, 3);
    const bool scout = owner == "PROBE" || owner == "SNIPER";
    if (!scout && ((owner != "PEACE" && owner != "FIXER") ||
        !brt::bot_pod::BoostSeat(static_cast<unsigned>(state->Index)))) return {};

    using namespace brt::bot_birth;
    auto* manager = static_cast<UPBDataTableManager*>(
        USubsystemBlueprintLibrary::GetEngineSubsystem(UPBDataTableManager::StaticClass()));
    if (!manager) return {};
    const auto* role = Find<FPBCharacterDefinitionRow>(manager->CharacterDefinitionDataTable.Get(),
        "PBCharacterDefinitionRow", Name("AI_" + owner));
    const auto& inventory = stock.InventoryData;
    if (!role || !role->bIsBot || inventory.CharacterSlots.Num() != inventory.InventoryItems.Num() ||
        inventory.CharacterSlots.Num() > 7) return {};
    if (scout) return WithRecon(manager, *role, stock, owner);
    if (role->CustomScope.MobilityScope.Num() > 16) return {};
    const auto grapple = Name("FCM-GRAPPLE");
    const auto boost = Name("FCM-BOOST");
    const auto stockID = stock.MobilityModuleData.MobilityModuleID;
    if (Base(stockID, owner) != grapple) return {};
    FName scopedBoost{};
    for (auto allowed : role->CustomScope.MobilityScope)
        if (Base(allowed, owner) == boost) {
            scopedBoost = allowed;
            break;
        }
    if (scopedBoost == FName{}) return {};
    const auto* definition = Find<FPBMobilityDefinitionRow>(manager->MobilityDefinitionDataTable.Get(),
        "PBMobilityDefinitionRow", boost);
    if (!definition) return {};
    const auto* moduleClass = UKismetSystemLibrary::LoadClassAsset_Blocking(definition->MobilityClass);
    if (!moduleClass || !moduleClass->IsSubclassOf(APBOverBoostModule::StaticClass())) return {};

    int mobilitySlot = -1;
    for (int i = 0; i < inventory.CharacterSlots.Num(); ++i) {
        if (inventory.CharacterSlots[i] != EPBCharacterSlotType::Mobility) continue;
        if (mobilitySlot >= 0 || Base(inventory.InventoryItems[i], owner) != grapple) return {};
        mobilitySlot = i;
    }
    // 复制本次出生的配装，保留 ID 形式和原生装备器。
    auto config = stock;
    config.MobilityModuleData.MobilityModuleID = stockID == grapple ? boost : scopedBoost;
    if (mobilitySlot >= 0)
        config.InventoryData.InventoryItems[mobilitySlot] = inventory.InventoryItems[mobilitySlot] == grapple ? boost : scopedBoost;
    ServerLog("[BRT-BOT-POD] boost loadout selected");
    return config;
}
}
