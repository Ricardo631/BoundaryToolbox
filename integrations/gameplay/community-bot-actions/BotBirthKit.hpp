#pragma once
#include "../SDK.hpp"
#include "../Logging/LogManager.h"
#include "BotPodPolicy.hpp"
#include <algorithm>
#include <random>
#include <string>

namespace brt::bot_birth {
using namespace SDK;
inline FName Name(const std::string& s) {
    const std::wstring w(s.begin(),s.end());
    return UKismetStringLibrary::Conv_StringToName(FString(w.c_str()));
}
template<class T> inline T* Find(UDataTable* t,const char* type,FName id) {
    if(!t || id==FName{} || !t->RowStruct || t->RowStruct->GetName()!=type)return nullptr;
    for(auto& r:t->RowMap)if(r.Key()==id)return reinterpret_cast<T*>(r.Value());
    return nullptr;
}
// 只解析实际所属的干员或武器前缀。抽样之前仍须通过原表的槽位范围。
inline FName Base(FName id,const std::string& owner) {
    auto s=id.ToString(),prefix=owner+"_";
    if(s.starts_with(prefix) && s.size()>prefix.size())return Name(s.substr(prefix.size()));
    return id;
}
inline int Draw(int count) {
    static thread_local std::mt19937 rng(std::random_device{}());
    return std::uniform_int_distribution<int>(0,count-1)(rng);
}
inline FName SkinForSlot(const TMap<EPBPartSlotType,FName>& map,EPBPartSlotType slot) {
    for(const auto& entry:map) if(entry.Key()==slot)return entry.Value();
    return {};
}
inline bool GunSkin(UPBDataTableManager* m,const FPBWeaponDefinitionRow& row,FName gun,FPBWeaponNetworkConfig& cfg) {
    const auto& scope=row.CustomScope.SuitScope;
    if(scope.Num()<1 || scope.Num()>64)return false;
    const int start=Draw(scope.Num());
    for(int s=0;s<scope.Num();++s) {
        const auto id=scope[(start+s)%scope.Num()];
        const auto* suit=Find<FPBWeaponSuiteDefinitionRow>(m->WeaponSuitDefinitionDataTable.Get(),"PBWeaponSuiteDefinitionRow",id);
        if(!suit)continue;
        bool changed=false;
        for(int i=0;i<cfg.WeaponPartConfigs.Num();++i) {
            const auto slot=cfg.WeaponPartSlotTypeArray[i];
            auto& part=cfg.WeaponPartConfigs[i];
            const auto wanted=SkinForSlot(suit->PartSlotAndIDMap,slot);
            const auto skin=SkinForSlot(suit->PartSlotAndSkinIDMap,slot);
            if(wanted==FName{} || skin==FName{} || part.WeaponPartSpecialSkinID!=FName{} ||
                Base(wanted,gun.ToString())!=Base(part.WeaponPartID,gun.ToString()) ||
                part.WeaponPartSkinID==skin ||
                !Find<FPBWeaponPartSkinDefinitionRow>(m->WeaponPartSkinDefinitionDataTable.Get(),"PBWeaponPartSkinDefinitionRow",skin))continue;
            part.WeaponPartSkinID=skin;
            part.WeaponPartSkinPaintingID={};
            changed=true;
        }
        if(changed){ServerLog("[BRT-BOT-KIT] gun-suit selected="+id.ToString());return true;}
    }
    return false;
}
template<class T> inline UDataTable* SkinTable(const TSoftObjectPtr<T>& asset) {
    if(auto* loaded=asset.Get())return loaded;
    TSoftObjectPtr<UObject> ref{};
    static_cast<FSoftObjectPtr&>(ref)=static_cast<const FSoftObjectPtr&>(asset);
    auto* loaded=UKismetSystemLibrary::LoadAsset_Blocking(ref);
    return loaded && loaded->IsA(UDataTable::StaticClass())?static_cast<UDataTable*>(loaded):nullptr;
}
inline void OperatorSkin(UPBDataTableManager* m,const FPBCharacterDefinitionRow& role,APBCharacter* pawn) {
    const auto& scope=role.CustomScope.SpaceSuitSkinScope;
    auto& cfg=pawn->CharacterSkinConfig;
    if(scope.Num()<1 || scope.Num()>64 || cfg.SkinIDArray.Num()!=cfg.SkinClassArray.Num() ||
        cfg.SkinIDArray.Num()<1 || cfg.SkinIDArray.Num()>5)return;
    // 只修改确认为此干员服装的现有槽，不把徽章、头饰或真人档案当作服装。
    int index=-1;
    for(int i=0;i<cfg.SkinIDArray.Num();++i)for(auto candidate:scope)if(cfg.SkinClassArray[i]==EPBSkinClass::Skin && candidate!=FName{} && candidate==cfg.SkinIDArray[i]) {
        if(index>=0)return;
        index=i;break;
    }
    if(index<0)return;
    auto* redirects=SkinTable(m->SpaceSuitPaintingRedirectionDataTable);
    auto* definitions=SkinTable(m->SkinPaintingDefinitionDataTable);
    if(!redirects || !definitions)return;
    const int start=Draw(scope.Num());
    for(int i=0;i<scope.Num();++i) {
        const auto id=scope[(start+i)%scope.Num()];
        const auto* suit=Find<FPBCharacterSuiteDefinitionRow>(m->CharacterSkin_OperatorDefinitionDataTable.Get(),"PBCharacterSuiteDefinitionRow",id);
        if(!suit || suit->SpaceSuitSkinPaintingIDArray.Num()>512)continue;
        FName paint{};
        const auto& paints=suit->SpaceSuitSkinPaintingIDArray;
        if(paints.Num()) {
            int seed=Draw(paints.Num());
            for(int j=0;j<paints.Num();++j) {
                auto c=paints[(seed+j)%paints.Num()];
          const auto* redirect=Find<FPBSpaceSuitPaintingRedirectionRow>(redirects,"PBSpaceSuitPaintingRedirectionRow",c);
          if(redirect && Find<FPBSkinPaintingDefinitionRow>(definitions,"PBSkinPaintingDefinitionRow",redirect->SkinPaintingDefinitionID)){paint=c;break;}
            }
        }
        // 网络配置使用本服装的涂装 ID；通用材质 ID 只用于核验资源。
        if(paint==FName{} || (id==cfg.SkinIDArray[index] && paint==cfg.SkinPaintingID))continue;
        cfg.SkinIDArray[index]=id;
        cfg.SkinPaintingID=paint;
        UNetPushModelHelpers::MarkPropertyDirty(pawn,Name("CharacterSkinConfig"));
        pawn->OnRep_CharacterSkinConfig();
        pawn->ForceNetUpdate();
        ServerLog("[BRT-BOT-KIT] operator-suit="+id.ToString()+" paint="+paint.ToString());
        return;
    }
}
inline const TArray<FName>* Parts(const FPBWeaponCustomScope& s,EPBPartSlotType slot) {
    // 仅改变已存在的消焰器和瞄具槽，不改变供弹、枪机和特殊射击方式。
    if(slot==EPBPartSlotType::Muzzle)return &s.MuzzleScope;
    if(slot==EPBPartSlotType::Sight_Optical)return &s.SightOpticalScope;
    return nullptr;
}
inline void Gun(UPBDataTableManager* m,const FPBCharacterDefinitionRow& role,const std::string& owner,APBCharacter* pawn) {
    auto* gun=pawn->CurrentWeapon;
    if(!gun || gun->GetPawnOwner()!=pawn || (pawn->PendingWeapon && pawn->PendingWeapon!=gun) || !gun->HasAuthority()){ServerLog("[BRT-BOT-KIT] skip parts: weapon transition");return;}
    const auto id=gun->GetWeaponId();
    auto def=Base(id,owner);bool allowed=false;
    for(auto v:role.CustomScope.WeaponScope)if(v==id || Base(v,owner)==def){allowed=true;break;}
    if(!allowed){ServerLog("[BRT-BOT-KIT] skip parts: role scope "+id.ToString());return;}
    auto* row=Find<FPBWeaponDefinitionRow>(m->WeaponDefinitionDataTable.Get(),"PBWeaponDefinitionRow",def);
    if(!row){ServerLog("[BRT-BOT-KIT] skip parts: weapon definition "+def.ToString());return;}
    // AI 实机复制的是 PartNetworkConfig，复制到本次调用的独立数组。
    auto cfg=gun->PartNetworkConfig;
    int n=cfg.WeaponPartConfigs.Num();
    if(!n || n>12 || n!=cfg.WeaponPartSlotTypeArray.Num() || Base(cfg.WeaponID,owner)!=def){ServerLog("[BRT-BOT-KIT] skip parts: incomplete "+id.ToString());return;}
    unsigned seen=0;bool changed=false;
    for(int i=0;i<n;++i) {
        auto slot=cfg.WeaponPartSlotTypeArray[i];unsigned bit=unsigned(slot);
        if(bit>12 || (seen&(1u<<bit)))return;seen|=1u<<bit;
        auto* pool=Parts(row->CustomScope,slot);
        if(!pool || pool->Num()<2 || pool->Num()>128)continue;
        auto choice=(*pool)[Draw(pool->Num())];
        const auto current=cfg.WeaponPartConfigs[i].WeaponPartID;
        auto base=Base(choice,def.ToString()),prior=Base(current,def.ToString());
        if(prior==base || !Find<FPBWeaponPartDefinitionRow>(m->WeaponPartDefinitionDataTable.Get(),"PBWeaponPartDefinitionRow",base))continue;
        // 保留原生配置使用的 ID 形式；不同配件不继承旧配件外观。
        if(current==FName{})continue;
        cfg.WeaponPartConfigs[i]={};cfg.WeaponPartConfigs[i].WeaponPartID=current==prior?base:choice;changed=true;
    }
    changed=GunSkin(m,*row,def,cfg) || changed;
    if(!changed){ServerLog("[BRT-BOT-KIT] unchanged parts "+id.ToString());return;}
    const int total=gun->GetCurrentAmmo(),clip=gun->GetCurrentAmmoInClip();
    // 已部署原枪只更新现有配置槽，使用原生复制通知，不重新初始化整把枪。
    for(int i=0;i<n;++i)gun->PartNetworkConfig.WeaponPartConfigs[i]=cfg.WeaponPartConfigs[i];
    gun->OnRep_PartNetworkConfig();
    gun->SetCurrentAmmo((std::min)(total,gun->GetCurrentAmmo()));
    gun->SetCurrentAmmoInClip((std::min)(clip,gun->GetCurrentAmmoInClip()));
    gun->ForceNetUpdate();
    const auto& actual=gun->PartNetworkConfig;
    if(actual.WeaponPartConfigs.Num()!=n || actual.WeaponPartSlotTypeArray.Num()!=n)return;
    for(int i=0;i<n;++i)if(actual.WeaponPartSlotTypeArray[i]!=cfg.WeaponPartSlotTypeArray[i] ||
        actual.WeaponPartConfigs[i].WeaponPartID!=cfg.WeaponPartConfigs[i].WeaponPartID)return;
    std::string slots;for(int i=0;i<n;++i)if(Parts(row->CustomScope,cfg.WeaponPartSlotTypeArray[i]))slots+=" "+actual.WeaponPartConfigs[i].WeaponPartID.ToString();
    ServerLog("[BRT-BOT-KIT] parts role="+owner+" weapon="+id.ToString()+slots);
}
inline void Pod(UPBDataTableManager* m,const FPBCharacterDefinitionRow& role,const std::string& owner,APBCharacter* pawn) {
    auto* v=pawn->CurrentVehicle;
    if(!v || v->GetCharacter()!=pawn || !v->HasAuthority() || pawn->CurrentLauncher)return;
    const auto signature=owner=="PROBE"?Name("INFO-PROBE"):owner=="SNIPER"?Name("INFO-SNAPSHOT"):
        owner=="FIXER"?Name("TAC-MED"):owner=="FORT"?Name("TAC-ADS"):FName{};
    if(signature!=FName{})for(auto* pod:{v->LeftLauncher,v->RightLauncher})
        if(pod && pod->GetOwnerPawn()==pawn && Base(pod->SavedData.ID,owner)==signature)return;
    bool left=v->LeftLauncher && (!v->RightLauncher || Draw(2)==0);
    // 探测器和蜂巢使用不同挂点。优先替换另一侧。
    if(owner=="PROBE" && v->LeftLauncher && v->RightLauncher){
        const auto hive=Name("MISSILE-HIVE");
        if(Base(v->LeftLauncher->SavedData.ID,owner)==hive)left=false;
        else if(Base(v->RightLauncher->SavedData.ID,owner)==hive)left=true;
    }
    auto& mounted=left?v->LeftLauncher:v->RightLauncher;
    auto& carried=left?pawn->CurrentLeftLauncher:pawn->CurrentRightLauncher;
    auto* old=mounted;
    // 实机待机肩挂只出现在载具上，角色的主动挂载引用可以为空。
    const bool activeSlot=carried!=nullptr;
    if(!old || (activeSlot && carried!=old) || old->GetOwnerPawn()!=pawn || !old->IsStandby() || old->bIsFiring || old->bPendingFiring)return;
    auto& scope=role.CustomScope.PodScope;
    if(scope.Num()<2 || scope.Num()>64)return;
    auto id=scope[Draw(scope.Num())];
    if(signature!=FName{})for(auto allowed:scope)if(Base(allowed,owner)==signature){id=allowed;break;}
    auto base=Base(id,owner);
    if(Base(old->SavedData.ID,owner)==base)return;
    auto* row=Find<FPBPodDefinitionRow>(m->PodDefinitionDataTable.Get(),"PBPodDefinitionRow",base);
    if(!row)return;
    auto* cls=UKismetSystemLibrary::LoadClassAsset_Blocking(row->PodClass);
    if(!cls || !cls->IsSubclassOf(APBLauncher::StaticClass()) || brt::bot_pod::Classify(cls->GetName())==brt::bot_pod::Kind::Unsupported)return;
    auto transform=old->GetTransform();
    auto* a=UGameplayStatics::BeginDeferredActorSpawnFromClass(v,cls,transform,ESpawnActorCollisionHandlingMethod::AlwaysSpawn,old->GetOwner());
    if(!a)return;
    auto* next=static_cast<APBLauncher*>(a);
    next->SavedData.ID=id;next->LauncherPosition=old->LauncherPosition;
    if(UGameplayStatics::FinishSpawningActor(a,transform)!=a || mounted!=old || carried!=(activeSlot?old:nullptr)){a->K2_DestroyActor();return;}
    auto& mag=next->Magazine;auto& cap=old->Magazine;
    mag.AmmoInClip=(std::min)(mag.AmmoInClip,cap.AmmoInClip);mag.TotalAmmo=(std::min)(mag.TotalAmmo,cap.TotalAmmo);
    mag.AmmoInMagazine=(std::min)(mag.AmmoInMagazine,cap.AmmoInMagazine);mag.StoreAmmoInClip=(std::min)(mag.StoreAmmoInClip,cap.StoreAmmoInClip);
    auto equip=[&](APBLauncher* item){mounted=item;if(activeSlot)carried=item;
        if(left){v->OnRep_LeftActiveSlotItem();if(activeSlot)pawn->OnRep_CurrentLeftLauncher();}
        else{v->OnRep_RightActiveSlotItem();if(activeSlot)pawn->OnRep_CurrentRightLauncher();}};
    equip(next);
    if(mounted!=next || (activeSlot && carried!=next) || next->GetOwnerPawn()!=pawn || next->SavedData.ID!=id){equip(old);next->K2_DestroyActor();return;}
    old->K2_DestroyActor();next->ForceNetUpdate();v->ForceNetUpdate();pawn->ForceNetUpdate();
    ServerLog("[BRT-BOT-KIT] pod role="+owner+" item="+id.ToString());
}
inline void Apply(APBAIController* ai,APBCharacter* pawn) {
    if(!ai || pawn->GetController()!=ai || !pawn->HasAuthority() || !pawn->IsAlive() ||
        !pawn->PBPlayerState || !pawn->PBPlayerState->bIsABot || pawn->CharacterID==FName{})return;
    auto* m=static_cast<UPBDataTableManager*>(USubsystemBlueprintLibrary::GetEngineSubsystem(UPBDataTableManager::StaticClass()));
    if(!m)return;
    auto owner=pawn->CharacterID.ToString();if(owner.starts_with("AI_"))owner=owner.substr(3);
    auto* role=Find<FPBCharacterDefinitionRow>(m->CharacterDefinitionDataTable.Get(),"PBCharacterDefinitionRow",Name("AI_"+owner));
    if(!role || !role->bIsBot)return;
    ServerLog("[BRT-BOT-KIT] birth role="+owner+" age="+std::to_string(pawn->GetGameTimeSinceCreation()));
    OperatorSkin(m,*role,pawn);Gun(m,*role,owner,pawn);Pod(m,*role,owner,pawn);
}
}
