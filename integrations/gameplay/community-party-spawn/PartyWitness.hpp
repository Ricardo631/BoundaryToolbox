#pragma once
#include "Reconnect.hpp"
#include "OwnerLogin.hpp"
#include <chrono>
namespace brt::witness {
using namespace SDK;
using Clock=std::chrono::steady_clock;
struct Attempt {
    reconnect::Identity controller,transport,mode;
    std::string account,key;
    spawn::RoomHttp room;
    Clock::time_point end,next;
    bool accepted{};
};
inline std::vector<Attempt> attempts;
inline std::optional<std::string> Allow(AGameMode& mode, APBPlayerController& pc,const spawn::RoomHttp& room,const std::string& account){
    if(!GetEnvironmentVariableW(L"BRT_SHARED_ROOM",nullptr,0))return std::string{};
    if(!login::IsSteamAccount(account)||!pc.NetConnection||pc.NetConnection->PlayerController!=&pc)return {};
    reconnect::Identity c(&pc),t(pc.NetConnection);
    for(auto& a:attempts)if(a.controller==c && a.transport==t && a.account==account)
        return a.accepted?std::optional<std::string>{a.key}:std::nullopt;
    if(attempts.size()>=32)return {};
    auto key=reconnect::NewRequest();if(key.empty())return {};
    room.Challenge({room.RoomId(),key,account}); // 房间先验证 allowlist，才通知此连接。
    attempts.push_back({c,t,reconnect::Identity(&mode),account,key,room,Clock::now()+std::chrono::seconds(25),Clock::now()});
    return {};
}
inline void Tick() noexcept {
    static bool ticking{};if(ticking || attempts.empty())return;
    ticking=true;struct Reset{bool& v;~Reset(){v=false;}}reset{ticking};
    try{
        const auto now=Clock::now();
        std::erase_if(attempts,[&](const auto& a){return reconnect::Disconnected(a.controller,a.transport)||(!a.accepted && now>a.end);});
        auto list=attempts;
        for(const auto& copy:list){
            auto it=std::find_if(attempts.begin(),attempts.end(),[&](const auto& a){return a.key==copy.key;});
            if(it==attempts.end()||it->accepted||now<it->next)continue;
            it->next=now+std::chrono::seconds(1);
            auto* pc=static_cast<APBPlayerController*>(copy.controller.Object());
            auto* mode=static_cast<AGameMode*>(copy.mode.Object());
            if(!pc||!mode||reconnect::Disconnected(copy.controller,copy.transport))continue;
            if(copy.room.Challenge({copy.room.RoomId(),copy.key,copy.account})){
                it->accepted=true;BrtPreorderOwnerInventory(mode,pc);
            }else{
                auto raw=copy.room.RoomId()+":"+copy.key;
                const std::wstring wide(raw.begin(),raw.end());
                pc->ClientMessage(FString(wide.c_str()),UKismetStringLibrary::Conv_StringToName(L"BrtPartyWitness1"),0);
            }
        }
    }catch(const std::exception&) {}
}
}
