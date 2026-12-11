#pragma once
#include <string_view>

namespace brt::bots {
constexpr bool PracticeMode(std::string_view expected,std::string_view actual) {
    if(expected.empty() || expected!=actual)return false;
    for(auto name:{"PBGameMode_Capture_PVE_BP_C","PBGameMode_Capture_BP_C","PBGameMode_Rush_BP_C",
        "PBGameMode_Purge_BP_C","PBGameMode_CapFlag_BP_C","PBGameMode_Conquest_BP_C",
        "PBGameMode_NavalBoardingRush_BP_C","BP_PBGameMode_Hardcore_C","BP_PBGameMode_GoldenGunRush_C"})
        if(actual==name)return true;
    return false;
}
}
