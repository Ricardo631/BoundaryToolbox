#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace brt::voice {
enum class Line { None, Opening, KilledEnemy, Breach, Repair, Reload };

inline const char* Operator(std::string id) {
    // FName 保留的大小写不固定。
    for (auto& c : id)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    if (id.starts_with("ITEM_CHARACTER_")) id.erase(0, 15);
    if (id == "SNIPE" || id == "SNIPER") return "Yang";
    if (id == "PEACE") return "Sergey";
    if (id == "PROBE") return "Lucas";
    if (id == "SPIKER" || id == "SPIKE") return "YaoEr";
    if (id == "DOC" || id == "FIXER") return "YaoYi";
    if (id == "FORT") return "Ilse";
    return nullptr;
}

inline std::string_view Event(Line line) {
    switch (line) {
    case Line::Opening: return "MatchStart";
    case Line::KilledEnemy: return "KillEnemy";
    case Line::Breach: return "BeHitDown";
    case Line::Repair: return "EMUDamaged";
    case Line::Reload: return "Reloading";
    default: return {};
    }
}

// 每个干员的 SoundCue 由游戏选择语种和变体。不提取、打包或重写音频。
inline std::string Cue(Line line, const char* who) {
    if (!who || Event(line).empty()) return {};
    const std::string action(Event(line));
    const auto name = "V_Self_" + action + "_" + who;
    return "/Game/Sounds/Voice/Self/" + action + "/" + name + "." + name;
}

inline bool NeedsYangLauncher(std::string_view who, std::string_view sound) {
    if (who != "Yang") return false;
    return sound == "V_Self_FiringGrenade_Yang" || sound == "V_Self_FiringGrenade_Sergey" ||
        sound == "V_Self_FiringLaunch_Sergey_Zh_02" || sound == "V_Self_FiringLaunch_Sergey_Zh_03" ||
        sound == "V_Self_FiringLauncher_Sergey_En_01" || sound == "V_Self_FiringLauncher_Sergey_En_03";
}

// 父级 Cue 可能随机选到另一位干员，替换时直接选取立威独有的语音。
inline std::string YangLauncher(std::string_view sound, std::string_view language) {
    const bool zh = sound.find("_Zh_") != sound.npos ||
        (sound.find("_En_") == sound.npos && language.starts_with("zh"));
    const std::string name = zh ? "V_Self_FiringLauncher_Yang_Zh_01" : "V_Self_FiringLauncher_Yang_En_01";
    return "/Game/Sounds/Voice/Self/FiringGrenade/Yang/" + name + "." + name;
}

// 先给原生语音一个短窗口。忙时仅保留最近一条，超时或原声已经响起就丢弃。
struct Pending {
    Line line{};
    std::int64_t since{};

    Line Poll(Line incoming, std::int64_t now, bool busy, std::string_view native) {
        if (incoming != Line::None) { line = incoming; since = now; }
        if (line == Line::None) return Line::None;
        if (now - since >= 2000 || native.find(Event(line)) != native.npos) {
            line = Line::None;
            return Line::None;
        }
        if (busy || !native.empty() || now - since < 150) return Line::None;
        const auto result = line;
        line = Line::None;
        return result;
    }
};

struct Frame {
    const void* pawn;
    int kills;
    float air; // 0..1
    bool repairing, reloading;
};

struct Events {
    Frame last{};
    bool opened{}, armed{};
    std::int64_t nextKill{}, nextBreach{}, nextRepair{}, nextReload{};

    void LeaveLife() { last = {}; armed = false; }

    Line Sample(Frame frame, std::int64_t now) {
        if (!frame.pawn) { LeaveLife(); return Line::None; }
        const auto prev = last;
        last = frame;
        if (prev.pawn != frame.pawn) {
            armed = frame.air >= 0.25f;
            if (opened) return Line::None;
            opened = true;
            return Line::Opening;
        }
        // 只认自己的计分与气密性边沿，不使用敌方存活数估计击杀。
        if (frame.air >= 0.25f) armed = true;
        if (armed && frame.air >= 0 && frame.air <= 0.05f) {
            armed = false;
            if (now >= nextBreach) { nextBreach = now + 8000; return Line::Breach; }
        }
        if (prev.kills >= 0 && frame.kills > prev.kills && now >= nextKill) {
            nextKill = now + 700; return Line::KilledEnemy;
        }
        if (frame.repairing && !prev.repairing && now >= nextRepair) {
            nextRepair = now + 15000; return Line::Repair;
        }
        if (frame.reloading && !prev.reloading && now >= nextReload) {
            nextReload = now + 2000; return Line::Reload;
        }
        return Line::None;
    }
};
}
