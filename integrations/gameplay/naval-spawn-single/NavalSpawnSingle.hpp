#pragma once
// SDK.hpp 只存在于固定的上游构建树；仓库里没有它，用 __has_include 让编辑器整份文件可解析。
#if __has_include("../SDK.hpp")
#include "../SDK.hpp"
#define BRT_NAVAL_SPAWN_SINGLE_HAVE_SDK 1
#else
#define BRT_NAVAL_SPAWN_SINGLE_HAVE_SDK 0
#endif
#include <Windows.h>
#include <fstream>
#include <mutex>
#include <string>

#if BRT_NAVAL_SPAWN_SINGLE_HAVE_SDK
namespace brt::naval_spawn_single {
namespace {

std::ofstream& LogFile() noexcept
{
    static std::ofstream file = [] {
        std::ofstream out;
        try
        {
            CreateDirectoryA("logs", nullptr);
            out.open("logs/BRT-naval-spawn-" + std::to_string(GetCurrentProcessId()) + ".log",
                     std::ios::out | std::ios::trunc);
        }
        catch (...)
        {
        }
        return out;
    }();
    return file;
}

std::mutex& LogGate() noexcept
{
    static std::mutex gate;
    return gate;
}

void Log(const std::string& text) noexcept
{
    try
    {
        const std::lock_guard<std::mutex> lock(LogGate());
        std::ofstream& file = LogFile();
        if (file.is_open())
        {
            file << "[BRT-NSPAWN] " << text << '\n';
            file.flush();
        }
    }
    catch (...)
    {
    }
}

bool Disabled() noexcept
{
    wchar_t value[8]{};
    const DWORD length = GetEnvironmentVariableW(L"BRT_NAVAL_SPAWN_SINGLE", value, 8);
    return length > 0 && length < 8 && value[0] == L'0';
}

bool NavalMode(SDK::APBGameMode* mode) noexcept
{
    return mode && mode->Class &&
           mode->Class->GetName().find("NavalBoarding") != std::string::npos;
}

bool RoundOver(const std::string& state) noexcept
{
    return state.find("PostRound") != std::string::npos ||
           state.find("End") != std::string::npos;
}

SDK::APBGameMode* CurrentNavalMode()
{
    using namespace SDK;
    auto* world = UWorld::GetWorld();
    if (!world || !world->AuthorityGameMode ||
        !world->AuthorityGameMode->IsA(APBGameMode::StaticClass()))
        return nullptr;
    auto* mode = static_cast<APBGameMode*>(world->AuthorityGameMode);
    return NavalMode(mode) ? mode : nullptr;
}

// 真人和人机都至少带一个控制器或 PlayerState；两者都没有的对象是残留角色。
bool Unclaimed(SDK::APBCharacter* character) noexcept
{
    return character && character->Controller == nullptr &&
           character->PBPlayerState == nullptr &&
           character->PlayerState == nullptr;
}

SDK::APBPlayerController* HumanController(SDK::UWorld* world)
{
    using namespace SDK;
    TArray<AActor*> controllers;
    UGameplayStatics::GetAllActorsOfClass(world, APBPlayerController::StaticClass(), &controllers);
    const int total = controllers.Num();
    for (int i = 0; i < total && i < 64; ++i)
    {
        auto* actor = controllers[i];
        if (!actor || !actor->IsA(APBPlayerController::StaticClass()))
            continue;
        auto* pc = static_cast<APBPlayerController*>(actor);
        if (!pc->PlayerState || !pc->PlayerState->IsA(APBPlayerState::StaticClass()))
            continue;
        if (static_cast<APBPlayerState*>(pc->PlayerState)->bIsABot)
            continue;
        return pc;
    }
    return nullptr;
}

} // namespace

// 登舰开赛时模式会再发一次出生请求。控制器手里已经握着一具自己的角色时，这次请求
// 只会多生成一具没人接管的复制体；吞掉它，死亡后 Pawn 先变空，复活请求照常放行。
inline bool SwallowRestart(SDK::APBPlayerController* pc) noexcept
{
    using namespace SDK;
    if (!pc || Disabled())
        return false;

    auto* mode = CurrentNavalMode();
    if (!mode || RoundOver(mode->RoundState.ToString()))
        return false;

    auto* pawn = pc->Pawn;
    if (!pawn || !pawn->IsA(APBCharacter::StaticClass()))
        return false;
    auto* character = static_cast<APBCharacter*>(pawn);
    if (character->Controller != pc)
        return false;

    Log("guard pc=" + std::to_string(pc->Index) +
        " pawn=" + std::to_string(character->Index) +
        " phase=" + mode->RoundState.ToString());
    return true;
}

// 开局演出角色往往先出生、还没有被接管；开赛时模式又发一具正式角色。若能直接把演出角色
// 交给玩家，整局就只剩一具角色、一套 HUD。已经握着角色（或已经开赛）时，清掉多余的无主角色。
inline void Tick(SDK::UWorld* world) noexcept
{
    using namespace SDK;
    if (!world || Disabled())
        return;

    static ULONGLONG nextScan = 0;
    const ULONGLONG now = GetTickCount64();
    if (now < nextScan)
        return;
    nextScan = now + 250;

    auto* mode = CurrentNavalMode();
    if (!mode)
        return;

    TArray<AActor*> actors;
    UGameplayStatics::GetAllActorsOfClass(world, APBCharacter::StaticClass(), &actors);
    const int total = actors.Num();
    if (total <= 0 || total > 128)
        return;

    auto* human = HumanController(world);
    if (!human)
        return;

    APBCharacter* held = (human->Pawn && human->Pawn->IsA(APBCharacter::StaticClass()))
                             ? static_cast<APBCharacter*>(human->Pawn)
                             : nullptr;
    APBCharacter* spare = nullptr;
    for (int i = 0; i < total; ++i)
    {
        auto* actor = actors[i];
        if (!actor || !actor->IsA(APBCharacter::StaticClass()))
            continue;
        auto* character = static_cast<APBCharacter*>(actor);
        if (character == held || !Unclaimed(character))
            continue;
        if (!spare || character->Index < spare->Index)
            spare = character;
    }

    static int watched = -1;
    static ULONGLONG watchedAt = 0;
    if (!spare)
    {
        watched = -1;
        return;
    }
    if (spare->Index != watched)
    {
        watched = spare->Index;
        watchedAt = now;
        Log("watch index=" + std::to_string(spare->Index) +
            " held=" + std::to_string(held ? held->Index : -1) +
            " started=" + std::to_string(mode->HasMatchStarted() ? 1 : 0));
        return;
    }
    if (now - watchedAt < 750)
        return;
    watched = -1;

    if (held || mode->HasMatchStarted())
    {
        Log("drop index=" + std::to_string(spare->Index) +
            " held=" + std::to_string(held ? held->Index : -1));
        spare->K2_DestroyActor();
        return;
    }

    Log("adopt index=" + std::to_string(spare->Index) + " pc=" + std::to_string(human->Index));
    human->Possess(spare);
    if (human->Pawn == spare)
    {
        auto* state = (human->PlayerState && human->PlayerState->IsA(APBPlayerState::StaticClass()))
                          ? static_cast<APBPlayerState*>(human->PlayerState)
                          : nullptr;
        if (!spare->PBPlayerState)
            spare->PBPlayerState = state;
        if (!spare->PlayerState)
            spare->PlayerState = state;
    }
    Log(std::string("adopt result=") + (human->Pawn == spare ? "ok" : "failed") +
        " pawn=" + std::to_string(human->Pawn ? human->Pawn->Index : -1) +
        " phase=" + mode->RoundState.ToString());
}

} // namespace brt::naval_spawn_single
#endif // BRT_NAVAL_SPAWN_SINGLE_HAVE_SDK
