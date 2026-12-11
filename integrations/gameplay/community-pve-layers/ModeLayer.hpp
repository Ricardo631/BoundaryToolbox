#pragma once
#include <cstdlib>
#include <string_view>

namespace brt::levels {
inline std::string_view ModeLayer(std::string_view mode) {
    if (mode == "BP_PBGameMode_Rush_PVE_Easy_C") return "Rush_PVE_Easy";
    if (mode == "BP_PBGameMode_Rush_PVE_Normal_C") return "Rush_PVE_Normal";
    if (mode == "BP_PBGameMode_Rush_PVE_Hard_C") return "Rush_PVE_Hard";
    // 本机实验服才按原版别名选择规则层；普通 PvP 专服不改变层加载策略。
    #ifdef _MSC_VER
    char buffer[128]{};
    size_t size{};
    if (getenv_s(&size,buffer,sizeof(buffer),"BRT_PVE_EXPERIMENTAL_MODE")!=0 || size<2) return {};
    const char* selected=buffer;
    #else
    const char* selected=std::getenv("BRT_PVE_EXPERIMENTAL_MODE");
    #endif
    if (!selected || mode!=selected) return {};
    if (mode=="PBGameMode_Capture_PVE_BP_C") return "DMTN_PVE";
    if (mode=="PBGameMode_Capture_BP_C") return "DMTN";
    if (mode=="PBGameMode_Rush_BP_C") return "Rush";
    if (mode=="PBGameMode_Purge_BP_C") return "Purge";
    if (mode=="PBGameMode_CapFlag_BP_C") return "CapFlag";
    if (mode=="PBGameMode_Conquest_BP_C") return "Conquest";
    if (mode=="PBGameMode_NavalBoardingRush_BP_C") return "NavalBoarding";
    if (mode=="BP_PBGameMode_GoldenGunRush_C") return "GoldenGun";
    if (mode=="BP_PBGameMode_Hardcore_C") return "Hardcore";
    return {};
}
inline std::string_view Layer(std::string_view path) {
    auto leaf = path.substr(path.find_last_of('/') + 1);
    auto package = leaf.substr(0, leaf.find('.'));
    auto cut = package.find("_MODE_");
    return cut == package.npos ? std::string_view{} : package.substr(cut + 6);
}
}
