#pragma once
#include "../SDK/Engine_parameters.hpp"
#include "../SDK/ProjectBoundary_classes.hpp"
#include <chrono>
#include <cmath>
#include <cwchar>
#include <string>

namespace brt::capture {
using namespace SDK;
inline FName Tag() {
    static const auto tag=UKismetStringLibrary::Conv_StringToName(L"BrtLocalCaptureV2");
    return tag;
}
inline UPBWorldManagerV2* Manager(UWorld* world) {
    auto* sub=USubsystemBlueprintLibrary::GetWorldSubsystem(world,UPBWorldManagerV2::StaticClass());
    return UKismetSystemLibrary::IsValid(sub)?static_cast<UPBWorldManagerV2*>(sub):nullptr;
}
inline void Server(UWorld* world, UNetDriver* driver) {
    static const bool local=GetEnvironmentVariableW(L"BRT_LOCAL_SPAWN_ROOM",nullptr,0)==41;
    if(!local || !world || !driver || world->NetDriver!=driver || driver->ServerConnection ||
       !world->AuthorityGameMode)return;
    using Clock=std::chrono::steady_clock;
    static Clock::time_point next{};
    const auto now=Clock::now();
    if(now<next)return;
    next=now+std::chrono::milliseconds(200);
    auto* manager=Manager(world);
    if(!manager || driver->ClientConnections.Num()==0)return;
    const auto zones=manager->GetCapturableZoneArray();
    if(zones.Num()>16)return;
    std::wstring packet;
    for(auto* z:zones){
        if(!UKismetSystemLibrary::IsValid(z) || !std::isfinite(z->OccupationPoint) ||
           !std::isfinite(z->OccupationTimeChangeValue))continue;
        const auto path=UKismetSystemLibrary::GetPathName(z).ToWString();
        if(path.empty() || path.size()>256 || path.find_first_of(L"\t\r\n")!=path.npos)continue;
        wchar_t row[128]{};
        swprintf_s(row,L"%d %d %.4f %.4f %u %u %u",z->OccupationCampID,z->OccupyingCampID,
            z->OccupationPoint,z->OccupationTimeChangeValue,unsigned(z->bContested),unsigned(z->bIsShown),unsigned(z->bIsActived));
        packet+=row;packet+=L'\t';packet+=path;packet+=L'\n';
    }
    if(packet.empty())return;
    for(auto* connection:driver->ClientConnections){
        auto* pc=connection?connection->PlayerController:nullptr;
        if(pc && pc->Player==connection && pc->PlayerState && !pc->PlayerState->bIsABot)
            pc->ClientMessage(FString(packet.c_str()),Tag(),0);
    }
}

// 只接收已确认的本机房间的据点快照；不改变专服占点、计分或结算。
template<class Verify>
inline bool Receive(UObject* object, std::string_view event, void* args, Verify verify) {
    if(event!="Function Engine.PlayerController.ClientMessage" || !args)return false;
    const auto* msg=static_cast<const Params::PlayerController_ClientMessage*>(args);
    if(msg->Type!=Tag())return false;
    auto* world=UWorld::GetWorld();
    if(!world || world->AuthorityGameMode || !world->GameState || !object || !object->IsA(APBPlayerController::StaticClass()))return true;
    auto* pc=static_cast<APBPlayerController*>(object);
    auto* pawn=pc->K2_GetPawn();
    if(!pc->IsLocalPlayerController() || !pawn || !pawn->IsA(APBCharacter::StaticClass()) ||
       !verify(static_cast<APBCharacter*>(pawn),world->GameState))return true;
    const auto packet=msg->S.ToWString();
    if(packet.empty() || packet.size()>6144)return true;
    auto* manager=Manager(world);
    if(!manager)return true;
    const auto zones=manager->GetCapturableZoneArray();
    if(zones.Num()>16)return true;
    // 有些地图把所有点的原版 ZoneID 都留为 0，必须用同一子关卡内的对象路径匹配。
    std::wstring paths[16];
    for(int i=0;i<zones.Num();++i)
        if(UKismetSystemLibrary::IsValid(zones[i]) && !zones[i]->HasAuthority())
            paths[i]=UKismetSystemLibrary::GetPathName(zones[i]).ToWString();
    for(size_t begin=0;begin<packet.size();){
        const auto end=packet.find(L'\n',begin);
        if(end==std::wstring::npos || end-begin>383)break;
        const auto line=packet.substr(begin,end-begin);begin=end+1;
        const auto tab=line.find(L'\t');
        if(tab==line.npos || tab+1>=line.size())continue;
        unsigned contested{},shown{},active{};
        int camp{},occupying{},parsed{};
        float point{},rate{};
        if(swscanf_s(line.c_str(),L"%d %d %f %f %u %u %u%n",&camp,&occupying,&point,
            &rate,&contested,&shown,&active,&parsed)!=7 || parsed!=int(tab) ||
            camp< -1 || camp>2 || occupying< -1 || occupying>2 ||
            !std::isfinite(point) || !std::isfinite(rate) || std::abs(point)>10000.f || std::abs(rate)>10000.f ||
            contested>1 || shown>1 || active>1)continue;
        const auto path=std::wstring_view(line).substr(tab+1);
        for(int i=0;i<zones.Num();++i){
            if(paths[i]!=path)continue;
            auto* z=zones[i];
            if(!UKismetSystemLibrary::IsValid(z))continue;
            const bool visibility=z->bIsShown!=bool(shown);
            z->OccupationPoint=point;z->OccupationTimeChangeValue=rate;
            z->OccupyingCampID=occupying;z->OccupationCampID=camp;
            // ZoneStatus 由客户端据当地阵营推导。用专服的 INVALID 覆盖会重复触发原版播报。
            z->bContested=bool(contested);z->bIsActived=bool(active);z->bIsShown=bool(shown);
            if(visibility)z->OnRep_IsShown();
            break;
        }
    }
    return true;
}
}
