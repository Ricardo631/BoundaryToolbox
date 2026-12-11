#pragma once
#include "../Client/MarkedHeadRadar.hpp"
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <vector>

namespace brt::transit {
using namespace SDK;
using Clock=std::chrono::steady_clock;

inline const char* Candidate(APlayerController* pc) {
    auto* sub=USubsystemBlueprintLibrary::GetLocalPlayerSubSystemFromPlayerController(pc,UPBInteractionManager::StaticClass());
    if(!UKismetSystemLibrary::IsValid(sub))return "unknown";
    auto* cfg=static_cast<UPBInteractionManager*>(sub)->GetPrimaryInteraction();
    if(!UKismetSystemLibrary::IsValid(cfg))return "none";
    if(cfg->InteractionEventType==EPBInteractionEventType::AttachExpressTransit)return "attach";
    if(cfg->InteractionEventType==EPBInteractionEventType::DetachExpressTransit)return "detach";
    return "other";
}

// 只记两张已知地图的枚举、数量和交互结果，不记按键名称、位置或玩家标识。
inline void Tick(APBCharacter* pawn,std::string_view event,Clock::time_point now=Clock::now()) {
    static std::optional<BrtSparrowReticle::Instance> lastPawn;
    static Clock::time_point nextMap{}, nextKeys{}, nextTap{}, follow{}, nextCandidate{};
    if(!pawn)return;
    if(BrtSparrowReticle::Event(event,"NotifyBeKilled") || BrtSparrowReticle::Event(event,"ReceiveUnpossessed") ||
       BrtSparrowReticle::Event(event,"ReceiveEndPlay")){
        if(lastPawn && lastPawn->Resolve()==pawn){lastPawn.reset();follow={};}
        return;
    }
    if(!BrtSparrowReticle::Event(event,"ReceiveTick"))return;
    auto* ctrl=pawn->GetController();
    if(!UKismetSystemLibrary::IsValid(ctrl) || !ctrl->IsLocalPlayerController())return;
    auto* pc=static_cast<APlayerController*>(ctrl);
    if(pc->K2_GetPawn()!=pawn || !pawn->IsAlive()){
        if(lastPawn && lastPawn->Resolve()==pawn){lastPawn.reset();follow={};}
        return;
    }
    static const char* previous="unknown";
    static int map=-1, seq[2]{}, mapped=-1;
    static bool mapsF=false;
    static std::vector<FKey> keys;
    static std::ofstream files[2];
    static int rows[2]{};
    const bool changed=!lastPawn || lastPawn->Resolve()!=pawn;
    bool entered=changed;
    if(changed || now>=nextMap){
        const auto level=BrtHeadRadar::InScope(pawn) ? UGameplayStatics::GetCurrentLevelName(pawn,true).ToString() : "";
        const int newMap=level=="OSS"?0:level=="DataCenter"?1:-1;
        entered=changed || newMap!=map;
        if(entered){nextTap={};follow={};nextKeys={};nextCandidate={};previous="unknown";}
        lastPawn.emplace(pawn);map=newMap;nextMap=now+std::chrono::seconds(2);
    }
    if(map<0 || rows[map]>=128)return;
    static const auto action=UKismetStringLibrary::Conv_StringToName(L"InteractExpressTransit");
    static const auto f=[] { FKey key{};key.KeyName=UKismetStringLibrary::Conv_StringToName(L"F");return key; }();
    if(now>=nextKeys){
        nextKeys=now+std::chrono::seconds(2);mapped=-1;mapsF=false;keys.clear();
        auto* sub=USubsystemBlueprintLibrary::GetEngineSubsystem(UPBOptions::StaticClass());
        if(UKismetSystemLibrary::IsValid(sub)){
            const auto actual=static_cast<UPBOptions*>(sub)->GetKeysFromActionName(action);
            if(actual.Num()>=0 && actual.Num()<=32){
                for(const auto& k:actual)if(UKismetInputLibrary::Key_IsValid(k)){
                    keys.push_back(k);if(k.KeyName==f.KeyName)mapsF=true;
                }
                mapped=static_cast<int>(keys.size());
            }
        }
    }
    const bool pressedF=pc->WasInputKeyJustPressed(f);
    bool pressedMapped=false;
    for(const auto& k:keys)if(pc->WasInputKeyJustPressed(k)){pressedMapped=true;break;}
    // 两次读数属于同一条命、同一次窗口内的操作。连续点按不覆盖待复查的一次。
    const bool after=follow!=Clock::time_point{} && now>=follow;
    const bool tap=!after && (pressedF || pressedMapped) && now>=nextTap && follow==Clock::time_point{};
    if(!tap && !after && !entered){
        if(now>=nextCandidate){previous=Candidate(pc);nextCandidate=now+std::chrono::milliseconds(200);}
        return;
    }
    if(tap){++seq[map];follow=now+std::chrono::milliseconds(600);nextTap=now+std::chrono::seconds(1);}
    if(after)follow={};
    const auto observedMap=map==0?"OSS":"DataCenter";
    auto& file=files[map];
    if(!file.is_open()){
        const auto saved=UKismetSystemLibrary::GetProjectSavedDirectory().ToWString();if(saved.empty())return;
        const auto logs=std::filesystem::path(saved)/L"Logs";
        std::error_code ec;std::filesystem::create_directories(logs,ec);if(ec)return;
        file.open(logs/(map==0?L"BRT-transit-OSS.log":L"BRT-transit-DataCenter.log"),std::ios::trunc);
        if(!file)return;
    }
    TArray<AActor*> actors,overlaps;
    UGameplayStatics::GetAllActorsOfClass(pawn,APBExpressTransit::StaticClass(),&actors);
    pawn->GetOverlappingActors(&overlaps,APBExpressTransit::StaticClass());
    const char* primary=Candidate(pc);
    char line[244]{};
    std::snprintf(line,sizeof(line),"[BRT-TRANSIT] map=%s sample=%s attempt=%d actors=%d overlap=%d prev=%s primary=%s mapped=%d f-bound=%d f-edge=%d action-edge=%d",
        observedMap,tap?"press":after?"follow":"scope",seq[map],actors.Num(),overlaps.Num(),previous,primary,mapped,
        mapped<0?-1:int(mapsF),int(pressedF),int(pressedMapped));
    file<<line<<'\n';++rows[map];if(rows[map]==128)file<<"[BRT-TRANSIT] limit\n";file.flush();
    previous=primary;nextCandidate=now+std::chrono::milliseconds(200);
}
}
