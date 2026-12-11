#pragma once
#include <string>
#include <string_view>

namespace brt::respawn_kit {
// 原版 Release_Launch 留下的三个真人武器组合。只接受完整干员前缀，不放开活动或 HC 变体。
inline std::string_view TrialDefinition(std::string_view role, std::string_view selected) {
    if ((role == "PEACE" && selected == "PEACE_RU-TP82") ||
        (role == "SNIPER" && selected == "SNIPER_RU-TP82")) return "RU-TP82";
    if (role == "SNIPER" && selected == "SNIPER_RU-PTRD") return "RU-PTRD";
    return {};
}
// 只处理角色范围已批准、但零售定义表使用无干员前缀行名的物品。
inline std::string ScopedDefinition(std::string_view role, std::string_view selected) {
    if (role.empty() || selected.size() <= role.size()+1 || !selected.starts_with(role)
        || selected[role.size()] != '_') return {};
    return std::string(selected.substr(role.size()+1));
}
}
