#pragma once
// SDK.hpp 只存在于固定的上游构建树；仓库里没有它，用 __has_include 让编辑器整份文件可解析。
#if __has_include("../SDK.hpp")
#include "../SDK.hpp"
#define BRT_NAVAL_HUD_ISOLATE_HAVE_SDK 1
#else
#define BRT_NAVAL_HUD_ISOLATE_HAVE_SDK 0
#endif
#include <Windows.h>
#include <fstream>
#include <mutex>
#include <string>

#if BRT_NAVAL_HUD_ISOLATE_HAVE_SDK
namespace brt::naval_hud_isolate {
namespace {

std::ofstream& LogFile() noexcept
{
    static std::ofstream file = [] {
        std::ofstream out;
        try
        {
            CreateDirectoryA("logs", nullptr);
            out.open("logs/BRT-naval-hud-" + std::to_string(GetCurrentProcessId()) + ".log",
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
            file << "[BRT-NHUD] " << text << '\n';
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
    const DWORD length = GetEnvironmentVariableW(L"BRT_NAVAL_HUD_ISOLATE", value, 8);
    return length > 0 && length < 8 && value[0] == L'0';
}

std::string Lower(std::string text)
{
    for (char& c : text)
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    return text;
}

bool NavalLevel(SDK::UWorld* world)
{
    using namespace SDK;
    if (!world)
        return false;
    const std::string level = Lower(UGameplayStatics::GetCurrentLevelName(world, true).ToString());
    return level.find("navalboarding") != std::string::npos || level.find("museum") != std::string::npos;
}

// 只折叠叶子 HUD；整套根控件可能同时装着当前角色仍在使用的面板。
bool IsContainer(const std::string& className)
{
    return className.find("mother") != std::string::npos ||
           className.find("helmetcontainer") != std::string::npos;
}

// 控件指向一具“没有控制器、也没有 PlayerState”的残留角色时，才认定它是多余的一份。
bool BelongsToStray(SDK::UUserWidget* widget, SDK::APawn* mine)
{
    using namespace SDK;
    auto* owner = widget->GetOwningPlayerPawn();
    if (!owner || owner == mine || !owner->IsA(APBCharacter::StaticClass()))
        return false;
    auto* character = static_cast<APBCharacter*>(owner);
    return character->Controller == nullptr &&
           character->PBPlayerState == nullptr &&
           character->PlayerState == nullptr;
}

constexpr int kMaxTracked = 64;
int gTracked[kMaxTracked]{};
int gTrackedCount = 0;

bool Tracked(int index) noexcept
{
    for (int i = 0; i < gTrackedCount; ++i)
        if (gTracked[i] == index)
            return true;
    return false;
}

void Track(int index) noexcept
{
    if (gTrackedCount < kMaxTracked && !Tracked(index))
        gTracked[gTrackedCount++] = index;
}

void Drop(int slot) noexcept
{
    gTracked[slot] = gTracked[--gTrackedCount];
}

struct ScanGuard
{
    bool& busy;
    explicit ScanGuard(bool& flag) : busy(flag) { busy = true; }
    ~ScanGuard() { busy = false; }
};

} // namespace

// 同一名玩家在登舰局里先后拿到两具角色时，每具角色各建一套 HUD。服务端修复会消掉复制体，
// 这里在客户端再兜一层：只把“归属于残留角色”的 HUD 叶子控件折叠，条件消失后恢复。
inline void ClientTick(SDK::UWorld* world, SDK::UPBLocalPlayer* local, float deltaSeconds) noexcept
{
    using namespace SDK;
    (void)local;
    (void)deltaSeconds;

    // Tick 由 ProcessEvent 钩子调用；下面的 UFUNCTION 调用会再次进入钩子，必须最先拦住递归。
    static thread_local bool busy = false;
    if (busy)
        return;
    ScanGuard guard(busy);

    if (!world || Disabled())
        return;

    static ULONGLONG nextScan = 0;
    const ULONGLONG now = GetTickCount64();
    if (now < nextScan)
        return;
    nextScan = now + 1000;

    if (!NavalLevel(world))
        return;

    auto* pc = UGameplayStatics::GetPlayerController(world, 0);
    if (!pc)
        return;
    auto* mine = pc->Pawn;
    if (!mine || !mine->IsA(APBCharacter::StaticClass()))
        return;

    auto* table = UObject::GObjects.GetTypedPtr();
    if (!table)
        return;
    const int total = table->Num();
    if (total <= 0 || total > 400000)
        return;

    int seen = 0;
    int folded = 0;
    for (int i = 0; i < total; ++i)
    {
        auto* object = table->GetByIndex(i);
        if (!object || !object->IsA(UUserWidget::StaticClass()))
            continue;

        const std::string className = Lower(object->Class ? object->Class->GetName() : std::string());
        if (className.find("hud") == std::string::npos || IsContainer(className))
            continue;
        ++seen;

        auto* widget = static_cast<UUserWidget*>(object);
        if (!BelongsToStray(widget, mine))
            continue;
        if (widget->Visibility != ESlateVisibility::Collapsed)
        {
            widget->SetVisibility(ESlateVisibility::Collapsed);
            Track(object->Index);
            ++folded;
        }
    }

    int restored = 0;
    for (int slot = gTrackedCount - 1; slot >= 0; --slot)
    {
        auto* object = table->GetByIndex(gTracked[slot]);
        if (!object || !object->IsA(UUserWidget::StaticClass()))
        {
            Drop(slot);
            continue;
        }

        auto* widget = static_cast<UUserWidget*>(object);
        if (BelongsToStray(widget, mine))
            continue;
        if (widget->Visibility == ESlateVisibility::Collapsed)
        {
            widget->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
            ++restored;
        }
        Drop(slot);
    }

    if (folded || restored)
        Log("seen=" + std::to_string(seen) +
            " folded=" + std::to_string(folded) +
            " restored=" + std::to_string(restored) +
            " tracked=" + std::to_string(gTrackedCount));
}

} // namespace brt::naval_hud_isolate
#endif // BRT_NAVAL_HUD_ISOLATE_HAVE_SDK
