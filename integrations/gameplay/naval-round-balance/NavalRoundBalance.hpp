#pragma once
// SDK.hpp 只存在于固定的上游构建树；仓库里没有它，用 __has_include 让编辑器整份文件可解析。
#if __has_include("../SDK.hpp")
#include "../SDK.hpp"
#define BRT_NAVAL_ROUND_BALANCE_HAVE_SDK 1
#else
#define BRT_NAVAL_ROUND_BALANCE_HAVE_SDK 0
#endif
#include <Windows.h>
#include <algorithm>
#include <fstream>
#include <mutex>
#include <string>

#if BRT_NAVAL_ROUND_BALANCE_HAVE_SDK
namespace brt::naval_round_balance {
namespace {

std::ofstream& LogFile() noexcept
{
    static std::ofstream file = [] {
        std::ofstream out;
        try
        {
            CreateDirectoryA("logs", nullptr);
            out.open("logs/BRT-naval-balance-" + std::to_string(GetCurrentProcessId()) + ".log",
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
            file << "[BRT-NBAL] " << text << '\n';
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
    const DWORD length = GetEnvironmentVariableW(L"BRT_NAVAL_ROUND_BALANCE", value, 8);
    return length > 0 && length < 8 && value[0] == L'0';
}

bool IsNavalMode(SDK::APBGameMode* mode) noexcept
{
    if (!mode || !mode->Class)
        return false;
    return mode->Class->GetName().find("NavalBoarding") != std::string::npos;
}

bool CanStillSettle(const std::string& state) noexcept
{
    return state == "RoleSelection" || state == "CountdownToStart" || state == "InProgress";
}

struct TeamCount
{
    int humans[2]{0, 0};
    int unassigned{0};
};

TeamCount CountHumans(SDK::UWorld* world) noexcept
{
    TeamCount result;
    if (!world || !world->GameState)
        return result;

    auto& players = world->GameState->PlayerArray;
    for (int i = 0; i < players.Num(); ++i)
    {
        auto* state = players[i];
        if (!state || !state->IsA(SDK::APBPlayerState::StaticClass()))
            continue;

        auto* player = static_cast<SDK::APBPlayerState*>(state);
        if (player->bIsABot)
            continue;

        const int team = player->GetTeamNum();
        if (team == 0 || team == 1)
            ++result.humans[team];
        else
            ++result.unassigned;
    }
    return result;
}

} // namespace

// 登舰作战要求人机进空队，否则回合进入 InProgress 后几秒就会按“对面空队”判出结算。
// 这里只在一个人机都没有时，临时把名额挪到没有真人的那一队，调用模式自己的 SpawnBots，
// 然后立即把两个名额写回原值。模式后续读到的仍是它自己的配置。
inline void Tick(SDK::APBGameMode* mode, SDK::UWorld* world) noexcept
{
    using namespace SDK;

    if (!mode || !mode->HasAuthority() || Disabled() || !IsNavalMode(mode))
        return;

    static ULONGLONG retryAt = 0;
    static std::string phase;
    static int attempts = 0;

    const std::string state = mode->RoundState.ToString();
    if (state != phase)
    {
        phase = state;
        attempts = 0;
        retryAt = 0;
    }
    if (!CanStillSettle(state))
        return;
    if (mode->BotControllers.Num() > 0)
        return;
    if (attempts >= 5 || GetTickCount64() < retryAt)
        return;
    if (!mode->bEnableBots || mode->AIControllerClasses.Num() == 0)
        return;
    if (mode->TeamBotMaxNums.Num() < 2)
        return;

    const int saved[2] = {mode->TeamBotMaxNums[0], mode->TeamBotMaxNums[1]};
    const int seats = (std::max)(saved[0], saved[1]);
    if (seats <= 0)
        return;

    const TeamCount humans = CountHumans(world);
    if (humans.unassigned > 0)
        return;

    int target = -1;
    if (humans.humans[0] == 0 && humans.humans[1] == 0)
        target = saved[0] >= saved[1] ? 0 : 1;
    else if (humans.humans[0] == 0)
        target = 0;
    else if (humans.humans[1] == 0)
        target = 1;
    if (target < 0)
        return;

    attempts++;
    retryAt = GetTickCount64() + 750;

    mode->TeamBotMaxNums[target] = seats;
    mode->TeamBotMaxNums[1 - target] = 0;
    auto spawned = mode->SpawnBots(target, seats);
    mode->TeamBotMaxNums[0] = saved[0];
    mode->TeamBotMaxNums[1] = saved[1];

    Log("spawn phase=" + state +
        " team=" + std::to_string(target) +
        " seats=" + std::to_string(seats) +
        " humans=" + std::to_string(humans.humans[0]) + "/" + std::to_string(humans.humans[1]) +
        " returned=" + std::to_string(spawned.Num()) +
        " total=" + std::to_string(mode->BotControllers.Num()) +
        " try=" + std::to_string(attempts));
}

} // namespace brt::naval_round_balance
#endif // BRT_NAVAL_ROUND_BALANCE_HAVE_SDK
