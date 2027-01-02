#pragma once
#include "VoiceEvents.hpp"
#include "../SDK/PBSoundManager_BP_classes.hpp"
#include <chrono>
#include <cmath>

namespace brt::voice {
using namespace SDK;

inline bool Speak(UWorld* world, const std::string& path, std::int64_t now, std::int64_t& busyUntil) {
    if (path.empty()) return false;
    const std::wstring wide(path.begin(), path.end());
    const auto asset = UKismetSystemLibrary::MakeSoftObjectPath(FString(wide.c_str()));
    auto ref = UKismetSystemLibrary::Conv_SoftObjPathToSoftObjRef(asset);
    auto* object = UKismetSystemLibrary::LoadAsset_Blocking(ref);
    if (!object || !object->IsA(USoundBase::StaticClass()) || UWorld::GetWorld() != world) return false;
    auto* sound = static_cast<USoundBase*>(object);
    // 使用原生音频混音和音量设置，切图自动销毁，不保留跨帧组件指针。
    auto* ac = UGameplayStatics::SpawnSound2D(world, sound, 0.9f, 1.f, 0.f, nullptr, false, true);
    if (!ac) return false;
    const float seconds = sound->Duration;
    busyUntil = now + (std::isfinite(seconds) && seconds > 0 && seconds < 8 ?
        static_cast<std::int64_t>(seconds * 1000) : 1800);
    return true;
}

inline UAudioComponent* SelfVoice(APBPlayerController* pc) {
    auto* type = UPBSoundManager_BP_C::StaticClass();
    auto* system = type ? USubsystemBlueprintLibrary::GetGameInstanceSubsystem(pc, type) : nullptr;
    if (!system) system = USubsystemBlueprintLibrary::GetGameInstanceSubsystem(pc, UPBSoundManager::StaticClass());
    if (!system || !UKismetSystemLibrary::IsValid(system) || !system->IsA(UPBSoundManager::StaticClass())) return nullptr;
    auto* ac = static_cast<UPBSoundManager*>(system)->SelfData.SoundAC;
    return ac && UKismetSystemLibrary::IsValid(ac) && ac->Sound && UKismetSystemLibrary::IsValid(ac->Sound) && ac->VolumeMultiplier > 0.f && ac->IsPlaying() ? ac : nullptr;
}

inline void Tick(UWorld* world, UPBLocalPlayer* local) {
    using namespace std::chrono;
    static Events events;
    static Pending pending;
    static std::int64_t nextLauncher{};
    static const void* activeWorld{};
    static const void* connection{};
    static std::int64_t next{}, busyUntil{};
    static thread_local bool inside{};
    if (inside || BrtDeathMenu::reading) return;
    const auto now = duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
    if (now < next) return;
    next = now + 100;
    struct Guard { Guard() { inside = true; } ~Guard() { inside = false; } } guard;
    const auto& room = BrtDeathMenu::room;
    if (!world || !local || room.playWorld != world || room.localPlayer != local ||
        !room.connection || !world->NetDriver || room.connection != world->NetDriver->ServerConnection ||
        !world->GameState || room.modeClass != world->GameState->GameModeClass.Get() ||
        !world->GameState->IsA(APBGameState::StaticClass())) {
        activeWorld = nullptr;
        return;
    }
#pragma push_macro("GetCommandLine")
#undef GetCommandLine
    static const bool disabled = UKismetSystemLibrary::ParseParam(
        UKismetSystemLibrary::GetCommandLine(), L"BrtNoVoiceRepair");
#pragma pop_macro("GetCommandLine")
    if (disabled) return;
    if (activeWorld != world || connection != room.connection) {
        activeWorld = world;
        connection = room.connection;
        events = {};
        pending = {};
        busyUntil = nextLauncher = 0;
    }

    auto* base = local->PlayerController;
    if (!base || !base->IsA(APBPlayerController::StaticClass()) || base->Player != local ||
        !base->IsLocalPlayerController() || !base->PlayerState || !base->PlayerState->IsA(APBPlayerState::StaticClass()) ||
        !static_cast<APBGameState*>(world->GameState)->IsRoundInProgress()) {
        events.LeaveLife();
        pending = {};
        return;
    }
    auto* pc = static_cast<APBPlayerController*>(base);
    auto* state = static_cast<APBPlayerState*>(base->PlayerState);
    auto* pawn = BrtDeathMenu::RolePawn(pc, state, state->PossessedCharacterId);
    const char* who = pawn ? Operator(state->PossessedCharacterId.ToString()) : nullptr;
    if (!who || pc->bShowSelectRole || pc->IsInGameMenuOpened()) {
        events.LeaveLife();
        pending = {};
        return;
    }
    auto* gun = pawn->CurrentWeapon;
    const bool held = gun && UKismetSystemLibrary::IsValid(gun) && gun->GetPawnOwner() == pawn;
    const auto fire = held ? gun->CurrentState : EPBWeaponState::Idle;
    const bool reloading = fire >= EPBWeaponState::TacticalReload && fire <= EPBWeaponState::PostEmptyReload;
    if (events.last.pawn != pawn) pending = {};
    const auto incoming = events.Sample({pawn, state->NumKills, pawn->GetAirTightnessPercentage(),
        pawn->FixAirTightnessProgress > 0.f && pawn->FixAirTightnessProgress < 1.f, reloading}, now);

    // 原声优先。仅对立威听到的错误发射器台词替换，不全局静音两人的数据。
    auto* ac = SelfVoice(pc);
    const auto native = ac ? ac->Sound->GetName() : std::string{};
    const auto line = pending.Poll(incoming, now, now < busyUntil || ac != nullptr, native);
    if (ac && now >= nextLauncher && NeedsYangLauncher(who, native)) {
        nextLauncher = now + 2000;
        const auto path = YangLauncher(native, UKismetInternationalizationLibrary::GetCurrentLanguage().ToString());
        // 先确认新语音可播放，加载失败时不打断原声。
        if (Speak(world, path, now, busyUntil) && UKismetSystemLibrary::IsValid(ac) &&
            ac->Sound && ac->Sound->GetName() == native) {
            ac->Stop();
            ClientLog("[BRT-VOICE] started event=FiringGrenade operator=Yang");
        }
        return;
    }
    if (line == Line::None) return;
    const bool played = Speak(world, Cue(line, who), now, busyUntil);
    ClientLog(std::string("[BRT-VOICE] ") + (played ? "started " : "unavailable ") +
        "event=" + std::string(Event(line)) + " operator=" + who);
}
}
