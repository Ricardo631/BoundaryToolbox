#pragma once
#include "SparrowReticle.hpp"
#include "UiJournal.hpp"
#include "DeathMenu.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>

namespace BrtHeadRadar
{
using namespace SDK;
using Weak = BrtSparrowReticle::Instance;
using Hud = UUMG_HelmetHUD_MiniMap_C;
using Dot = UUMG_MinimapNode_C;
using Info = FPBMiniMapIconInfo;
using Clock = std::chrono::steady_clock;

inline BrtDeathMenu::Room extraRoom;

inline void NoteLocalTravel(UWorld* world, UPBLocalPlayer* local, std::string_view target)
{
    if (!world) return;
    const bool requested = UKismetSystemLibrary::ParseParam(UKismetSystemLibrary::GetCommandLine(), FString(L"BrtLocalPveUi"));
    extraRoom.Travel(requested,target,world,world->OwningGameInstance,local,Clock::now());
}

inline bool ExtraBotMode(std::string_view name)
{
    return BrtDeathMenu::IsExperimentalBotMode(name);
}

inline bool VisibleIndicator(UPBIndicator* head, UPBMarkableComponent* key, APlayerController* viewer)
{
    if (!UKismetSystemLibrary::IsValid(head) || !UKismetSystemLibrary::IsValid(key) ||
        head->RelatedMarkable != key || head->GetOwningPlayer() != viewer || head->bIsDying ||
        (!head->GetParent() && !head->IsInViewport())) return false;
    for (UWidget* item = head; item; item = item->GetParent()) {
        if (!item->IsVisible() || !(item->GetRenderOpacity() > 0)) return false;
    }
    const auto size = USlateBlueprintLibrary::GetLocalSize(head->GetCachedGeometry());
    return size.X > 0 && size.Y > 0;
}

inline bool OnScreen(UPBIndicator* head, UPBMarkableComponent* key, APlayerController* viewer)
{
    if (!UKismetSystemLibrary::IsValid(head) || !UKismetSystemLibrary::IsValid(key) ||
        head->Camp != EPBCamp::Enemy || !head->bMarkableIsInView || key->MarkableType != EPBMarkableType::Character) return false;
    if (head->Status != EPBIndicatorStatus::InCircle && head->Status != EPBIndicatorStatus::OnScreenAndOutOfCircle) return false;
    if (head->MarkedStatus != EPBMarkedStatus::SensorMark && head->MarkedStatus != EPBMarkedStatus::ReconMark &&
        head->MarkedStatus != EPBMarkedStatus::VisionMark && head->MarkedStatus != EPBMarkedStatus::RadarMark) return false;
    return VisibleIndicator(head,key,viewer) && key->IsNotBlocked();
}

inline const Info* Lookup(const TMap<UPBMarkableComponent*,Info>& source, UPBMarkableComponent* key)
{
    for (const auto& entry : source) if (entry.Key() == key) return &entry.Value();
    return nullptr;
}

inline bool CurrentLocalRoom(APBCharacter* owner, AGameStateBase* state)
{
    auto* world = UWorld::GetWorld();
    if (!owner || !state || !world || world->GameState != state || !state->GameModeClass.Get()) return false;
    auto* server = world->NetDriver ? world->NetDriver->ServerConnection : nullptr;
    auto* pc = owner->GetController();
    if (!server || !pc || !pc->IsA(APBPlayerController::StaticClass()) ||
        (server->PlayerController != pc && server->OwningActor != pc)) return false;
    auto* local = static_cast<APBPlayerController*>(pc)->Player;
    if (!extraRoom.Check(world,world->OwningGameInstance,local,server,Clock::now())) return false;
    if (!extraRoom.playWorld) {
        if (!BrtDeathMenu::IsLocalBotClass(UKismetSystemLibrary::GetPathName(state->GameModeClass.Get()).ToString())) return false;
        extraRoom.Bind(world,server,state->GameModeClass.Get());
    }
    return extraRoom.modeClass == state->GameModeClass.Get();
}

inline bool InScope(APBCharacter* owner)
{
    static const bool requested = UKismetSystemLibrary::ParseParam(UKismetSystemLibrary::GetCommandLine(), FString(L"BrtLocalPveUi"));
    if (!requested) return false;
    auto* state = UGameplayStatics::GetGameState(owner);
    if (!UKismetSystemLibrary::IsValid(state) || !state->IsA(APBGameState::StaticClass()) || !state->GameModeClass.Get()) return false;
    const auto name = state->GameModeClass->GetName();
    if (name == "BP_PBGameMode_Rush_PVE_Easy_C" || name == "BP_PBGameMode_Rush_PVE_Normal_C" ||
        name == "BP_PBGameMode_Rush_PVE_Hard_C") return true;
    return ExtraBotMode(name) && CurrentLocalRoom(owner,state);
}

inline bool MissingSignalFallback(APBCharacter* actor)
{
    if (!extraRoom.origin || !actor) return false;
    auto* pc = actor->GetController();
    if (!pc || !pc->IsLocalPlayerController() || pc->K2_GetPawn() != actor) return false;
    // 零售地图目录中 Warehouse 是唯一缺正常雷达信号体积的地图。
    // 有原版信号区的地图继续保留自己的边界与失联行为。
    if (UGameplayStatics::GetCurrentLevelName(actor,true).ToString() != "Warehouse") return false;
    return InScope(actor) && CurrentLocalRoom(actor,UGameplayStatics::GetGameState(actor)) &&
        actor->IsAlive() && !actor->IsInKilledStatus();
}

inline bool InRange(Hud* hud, const FVector& at, const FVector& observer, APBCharacter* actor)
{
    const float range = hud->MiniMapWorldHalfRange;
    const auto x = at.X-observer.X, y = at.Y-observer.Y, z = at.Z-observer.Z;
    if (!(std::isfinite(range) && range > 0 && x*x + y*y + z*z <= range*range)) {
        BrtUiJournal::Note(actor,BrtUiJournal::Stage::RangeRejected); return false;
    }
    return true;
}

struct RadarPlane { FVector origin, up; };

inline std::optional<Info> Project(Hud* hud, Info info, const FVector& at, const RadarPlane& plane, APBCharacter* actor, bool edge = false)
{
    // 原版 UpdateNode 把 Size.Y 传给 Set Node Zheight，单位为世界单位。
    // 画布位置仍由原版投影决定；高度使用本人的上方向，翻滚后不能继续使用世界 Z。
    const float height = (at.X-plane.origin.X)*plane.up.X + (at.Y-plane.origin.Y)*plane.up.Y +
                         (at.Z-plane.origin.Z)*plane.up.Z;
    if (!std::isfinite(height)) return {};
    auto projected = at;
    const float range = hud->MiniMapWorldHalfRange;
    if (edge) {
        const FVector delta{at.X-plane.origin.X,at.Y-plane.origin.Y,at.Z-plane.origin.Z};
        const float length = std::sqrt(delta.X*delta.X+delta.Y*delta.Y+delta.Z*delta.Z);
        if (!(std::isfinite(length) && std::isfinite(range) && range > 0)) return {};
        if (length > range) {
            const float scale = 0.92f * range / length;
            projected = {plane.origin.X+delta.X*scale,plane.origin.Y+delta.Y*scale,plane.origin.Z+delta.Z*scale};
        }
    }
    info.Size.Y = edge ? (std::clamp)(height,-range,range) : height;
    info.WorldLocation = at;
    info.position = hud->Get2DPositionByLocation(projected);
    const auto u = hud->IconPositionUVClamp_U, v = hud->IconPositionUVClamp_V;
    const auto contained = [&](FVector2D uv) {
        return uv.X >= u.X && uv.X <= u.Y && uv.Y >= v.X && uv.Y <= v.Y;
    };
    if (edge && !contained(info.position) && std::isfinite(info.position.X) && std::isfinite(info.position.Y)) {
        const auto center = hud->Get2DPositionByLocation(plane.origin);
        if (contained(center)) {
            const float dx = info.position.X-center.X, dy = info.position.Y-center.Y;
            const auto ratio = [](float value, float origin, FVector2D limits) {
                return value > 0 ? (limits.Y-origin)/value : value < 0 ? (limits.X-origin)/value : 1.f;
            };
            const float scale = 0.96f * (std::min)({1.f,ratio(dx,center.X,u),ratio(dy,center.Y,v)});
            info.position = {center.X+dx*scale,center.Y+dy*scale};
        }
    }
    if (!contained(info.position)) {
        BrtUiJournal::Note(actor,BrtUiJournal::Stage::ProjectionRejected); return {};
    }
    return info;
}

inline std::optional<Info> CaptureAt(Hud* hud, const FVector& at, EPBCamp camp, UPBMarkableComponent* key, const RadarPlane& plane, APBCharacter* actor, bool edge = false)
{
    using BrtUiJournal::Stage;
    if (!edge && !InRange(hud,at,plane.origin,actor)) return {};
    Info info{};
    const auto* cached = Lookup(hud->MapNodeInfo,key);
    if (!cached) cached = Lookup(hud->LastCaptureInfoNodeMap,key);
    if (cached) {
        if (cached->bIsLocal) {
            BrtUiJournal::Note(actor,Stage::StyleRejected); return {};
        }
        if (cached->Camp == camp && cached->MarkableType == EPBMarkableType::Character) info = *cached;
    }
    // 缓存用于保留图标样式，不决定本帧位置或标记状态。
    if (!UKismetSystemLibrary::IsValid(info.Texture)) info.Texture = key->MiniMapTexture;
    if (!UKismetSystemLibrary::IsValid(info.Texture)) { BrtUiJournal::Note(actor,Stage::StyleRejected); return {}; }
    info.Camp = camp;
    info.MarkableType = key->MarkableType;
    info.bMarked = camp == EPBCamp::Enemy;
    return Project(hud,info,at,plane,actor,edge);
}

inline std::optional<Info> SupplyIcon(Hud* hud, UPBMarkableComponent* key, const RadarPlane& plane, APBCharacter* actor)
{
    if (!UKismetSystemLibrary::IsValid(key) || !key->bLocalMarked || key->MarkableType != EPBMarkableType::InteractiveObj ||
        !UKismetSystemLibrary::IsValid(key->MiniMapTexture)) return {};
    auto* box = key->GetOwner();
    if (!UKismetSystemLibrary::IsValid(box) || box->bHidden || !box->IsA(APBSupplyPoint::StaticClass())) return {};
    auto* room = UGameplayStatics::GetGameState(actor);
    if (!room || UGameplayStatics::GetGameState(box) != room) return {};
    BrtUiJournal::Note(actor,BrtUiJournal::Stage::SupplyLocal);
    const auto at = key->GetLocation();
    if (!InRange(hud,at,plane.origin,actor)) return {};
    Info info{};
    info.Camp = EPBCamp::Neutral;
    const auto* stock = Lookup(hud->MapNodeInfo,key);
    if (!stock) stock = Lookup(hud->LastCaptureInfoNodeMap,key);
    if (stock && !stock->bIsLocal && stock->MarkableType == key->MarkableType && stock->Texture == key->MiniMapTexture)
        info = *stock;
    info.MarkableType = key->MarkableType;
    info.Texture = key->MiniMapTexture;
    info.bMarked = true;
    return Project(hud,info,at,plane,actor);
}

inline APBCharacter* LivingContact(APBCharacter* actor, AActor* target, EPBCamp camp)
{
    if (!UKismetSystemLibrary::IsValid(target) || target == actor || !target->IsA(APBCharacter::StaticClass())) return nullptr;
    auto* pawn = static_cast<APBCharacter*>(target);
    if (actor->TeamID < 0 || actor->TeamID > 1 || pawn->TeamID < 0 || pawn->TeamID > 1 ||
        (pawn->TeamID == actor->TeamID) != (camp == EPBCamp::Friend) ||
        !pawn->IsAlive() || pawn->IsInKilledStatus()) return nullptr;
    return pawn;
}

inline APBCharacter* LivingEnemy(APBCharacter* actor, AActor* target)
{
    return LivingContact(actor,target,EPBCamp::Enemy);
}

inline bool Covered(Hud* hud, APlayerController* viewer, const Info& info)
{
    for (auto* base : hud->DrewMap) {
        if (!UKismetSystemLibrary::IsValid(base) || !base->IsA(Dot::StaticClass()) ||
            base->GetOwningPlayer() != viewer || base->GetParent() != hud->MiniMapNodeContainer ||
            !base->IsVisible() || !(base->GetRenderOpacity() > 0)) continue;
        bool pooled = false;
        for (auto* unused : hud->NotUsedWidgetArray) if (unused == base) { pooled = true; break; }
        if (pooled) continue;
        const auto& stock = static_cast<Dot*>(base)->MiniMapIconInfo;
        if (stock.bIsLocal || stock.MarkableType != info.MarkableType || stock.Texture != info.Texture) continue;
        // 弹药箱是静止的本地标记。转身时原生点和补点可能相差一帧投影；
        // 按实物位置交接，不能用对敌侦察的 bMarked 标志判断原生点是否可见。
        if (info.MarkableType == EPBMarkableType::InteractiveObj) {
            if (std::abs(stock.WorldLocation.X-info.WorldLocation.X) <= 1.f &&
                std::abs(stock.WorldLocation.Y-info.WorldLocation.Y) <= 1.f &&
                std::abs(stock.WorldLocation.Z-info.WorldLocation.Z) <= 1.f) return true;
        } else if ((stock.bMarked || info.Camp == EPBCamp::Friend) &&
                   stock.Camp == info.Camp && std::abs(stock.position.X - info.position.X) < 0.001f &&
                   std::abs(stock.position.Y - info.position.Y) < 0.001f &&
                   std::abs(stock.WorldLocation.X-info.WorldLocation.X) <= 32.f &&
                   std::abs(stock.WorldLocation.Y-info.WorldLocation.Y) <= 32.f &&
                   std::abs(stock.WorldLocation.Z-info.WorldLocation.Z) <= 32.f) return true;
    }
    return false;
}

struct Extra {
    Weak target, node, panel;
    bool kept = false;
    void Remove() const {
        auto* dot = static_cast<Dot*>(node.Resolve());
        if (dot && dot->GetParent() && dot->GetParent() == panel.Resolve()) dot->RemoveFromParent();
    }
};

struct View {
    std::optional<Weak> map;
    std::optional<Weak> pawn;
    std::vector<Extra> extras;
    std::vector<Weak> sharedPings;
    Clock::time_point refreshPings{};
    Clock::time_point next{}, search{};
    bool deathEvent = false, sawDeadState = false;

    void Clear() {
        for (auto& extra : extras) extra.Remove();
        extras.clear();
        sharedPings.clear();
        refreshPings = {};
        map.reset();
        pawn.reset();
        next = search = {};
        deathEvent = sawDeadState = false;
    }

    Hud* Find(APBCharacter* actor, APlayerController* pc, Clock::time_point now) {
        auto* hud = map ? static_cast<Hud*>(map->Resolve()) : nullptr;
        const auto usable = [&](Hud* value) {
            return value && value->OnwerCharacter == actor && value->GetOwningPlayer() == pc &&
                   UKismetSystemLibrary::IsValid(value->MiniMapNodeContainer) && value->MiniMapNodeContainer->IsVisible() &&
                   value->IsVisible();
        };
        if (usable(hud)) return hud;
        if (now < search) return nullptr;
        search = now + std::chrono::seconds(1);
        TArray<UUserWidget*> found;
        UWidgetBlueprintLibrary::GetAllWidgetsOfClass(actor,&found,Hud::StaticClass(),false);
        for (auto* candidate : found) {
            auto* value = static_cast<Hud*>(candidate);
            if (UKismetSystemLibrary::IsValid(value) && usable(value)) { map.emplace(value); return value; }
        }
        return nullptr;
    }

    bool Draw(Hud* hud, APlayerController* pc, UPBMarkableComponent* target, const Info& info, APBCharacter* actor = nullptr) {
        using BrtUiJournal::Stage;
        const bool supply = info.MarkableType == EPBMarkableType::InteractiveObj;
        if (Covered(hud,pc,info)) { BrtUiJournal::Note(actor,supply ? Stage::SupplyNative : Stage::NativeDot); return true; }
        auto it = std::find_if(extras.begin(),extras.end(),[&](const Extra& e) {
            return e.target.Resolve() == target && e.panel.Resolve() == hud->MiniMapNodeContainer;
        });
        if (it != extras.end() && it->kept) return true;
        auto* dot = it != extras.end() ? static_cast<Dot*>(it->node.Resolve()) : nullptr;
        if (!dot || dot->GetParent() != hud->MiniMapNodeContainer) {
            if (it != extras.end()) { it->Remove(); extras.erase(it); }
            auto* created = UWidgetBlueprintLibrary::Create(hud,hud->UPBMiniMapNodeClass,pc);
            if (!UKismetSystemLibrary::IsValid(created) || !created->IsA(Dot::StaticClass()) || created->GetOwningPlayer() != pc) {
                BrtUiJournal::Note(actor,Stage::NodeRejected); return false;
            }
            dot = static_cast<Dot*>(created);
            hud->K2_AddWidgetToCanvasPanel(dot);
            if (dot->GetParent() != hud->MiniMapNodeContainer) { BrtUiJournal::Note(actor,Stage::NodeRejected); return false; }
            extras.push_back({Weak(target),Weak(dot),Weak(hud->MiniMapNodeContainer)});
            it = std::prev(extras.end());
        }
        dot->UpdateNode(info);
        BrtUiJournal::Note(actor,supply ? Stage::SupplyDrawn : Stage::DrewDot);
        it->kept = true;
        return true;
    }

    void Pass(APBCharacter* actor, APlayerController* pc, Hud* hud, UPBMarkerManager* marks) {
        for (auto& extra : extras) extra.kept = false;
        if (hud && marks) {
            BrtUiJournal::Note(actor,BrtUiJournal::Stage::Scan);
            const RadarPlane plane{actor->K2_GetActorLocation(),actor->GetActorUpVector()};
            // 零售弹药箱发布的是静态本地标记：不扫描世界 Actor，也不借用敌人的侦察名单。
            const auto supply = [&](UPBMarkableComponent* key) {
                if (auto info = SupplyIcon(hud,key,plane,actor)) Draw(hud,pc,key,*info,actor);
            };
            for (auto* key : marks->LocalMarkedArray) supply(key);
            const auto ally = [&](AActor* target) {
                auto* teammate = LivingContact(actor,target,EPBCamp::Friend);
                auto* key = teammate ? teammate->MarkableComponent : nullptr;
                if (!UKismetSystemLibrary::IsValid(key) || key->GetOwner() != teammate ||
                    key->MarkableType != EPBMarkableType::Character) return;
                if (auto info = CaptureAt(hud,teammate->K2_GetActorLocation(),EPBCamp::Friend,key,plane,actor,true))
                    if (Draw(hud,pc,key,*info,actor)) BrtUiJournal::Note(actor,BrtUiJournal::Stage::TeammateDot);
            };
            auto* game = UGameplayStatics::GetGameState(actor);
            if (UKismetSystemLibrary::IsValid(game) && game->PlayerArray.Num() <= 64)
                for (auto* state : game->PlayerArray)
                    if (UKismetSystemLibrary::IsValid(state)) ally(state->PawnPrivate);
            // AI 的 PawnPrivate 不一定先复制；原版注册表中的当前角色组件可补齐。
            for (auto* key : marks->DynamicMarkableArray)
                if (UKismetSystemLibrary::IsValid(key) && key->MarkableType == EPBMarkableType::Character)
                    ally(key->GetOwner());
            const auto visit = [&](const auto& shown) {
                for (const auto& item : shown) {
                    auto* target = item.Key();
                    auto* head = item.Value();
                    if (UKismetSystemLibrary::IsValid(target) && target->MarkableType == EPBMarkableType::InteractiveObj) {
                        if (VisibleIndicator(head,target,pc)) supply(target);
                        continue;
                    }
                    if (!OnScreen(head,target,pc)) continue;
                    auto* enemy = LivingEnemy(actor,target->GetOwner());
                    if (!enemy || enemy->MarkableComponent != target) continue;
                    BrtUiJournal::Note(actor,BrtUiJournal::Stage::Visible);
                    const bool confirmed = head->MarkedStatus != EPBMarkedStatus::VisionMark;
                    if (auto info = CaptureAt(hud,enemy->K2_GetActorLocation(),head->Camp,target,plane,actor,confirmed))
                        Draw(hud,pc,target,*info,actor);
                }
            };
            visit(marks->IndicatorMap);
            visit(marks->VisionMarkedMap);
            visit(marks->ForceMarkedMap);
            // 腰射按标记键会生成单独的 MarkActor；墙上的位置点也走这条路，但没有敌方角色目标。
            if (actor->IsA(APBCharacter_BP_C::StaticClass())) {
                auto* mark = static_cast<APBCharacter_BP_C*>(actor)->Mark;
                if (UKismetSystemLibrary::IsValid(mark) &&
                    mark->MarkResult.MarkOwner_3_DD6BB39548A6E38B8E9D27BD82A51719 == actor) {
                    auto* enemy = LivingEnemy(actor,mark->MarkResult.MarkTarget_5_1C9EF1EB484D46D6C0CF7BA74F365E89);
                    auto* key = enemy ? enemy->MarkableComponent : nullptr;
                    if (UKismetSystemLibrary::IsValid(key) && key->GetOwner() == enemy && key->MarkableType == EPBMarkableType::Character) {
                        if (auto info = CaptureAt(hud,enemy->K2_GetActorLocation(),EPBCamp::Enemy,key,plane,actor,true))
                            Draw(hud,pc,key,*info,actor);
                    }
                }
            }
            // 队友的主动报点使用独立的 MarkWidget，不属于本人 Mark，也不一定进入侦察名单。
            const auto now = Clock::now();
            if (now >= refreshPings) {
                refreshPings = now + std::chrono::milliseconds(500);
                sharedPings.clear();
                TArray<AActor*> pings;
                UGameplayStatics::GetAllActorsOfClass(actor,AMarkActor_C::StaticClass(),&pings);
                for (auto* p : pings) if (UKismetSystemLibrary::IsValid(p)) sharedPings.emplace_back(p);
            }
            for (const auto& ref : sharedPings) {
                auto* ping = static_cast<AMarkActor_C*>(ref.Resolve());
                if (!ping) continue;
                auto* source = ping->MarkResult.MarkOwner_3_DD6BB39548A6E38B8E9D27BD82A51719;
                if (!UKismetSystemLibrary::IsValid(source) || source == actor ||
                    !source->IsA(APBCharacter::StaticClass()) || static_cast<APBCharacter*>(source)->TeamID != actor->TeamID) continue;
                auto* enemy = LivingEnemy(actor,ping->MarkResult.MarkTarget_5_1C9EF1EB484D46D6C0CF7BA74F365E89);
                auto* key = enemy ? enemy->MarkableComponent : nullptr;
                if (!UKismetSystemLibrary::IsValid(key) || key->GetOwner() != enemy || key->MarkableType != EPBMarkableType::Character) continue;
                // 标记者的 Mark 和报点的 MarkResult 都由零售游戏复制；两者相符时不依赖主画面控件的布局。
                auto* current = source->IsA(APBCharacter_BP_C::StaticClass()) ? static_cast<APBCharacter_BP_C*>(source)->Mark : nullptr;
                if (UKismetSystemLibrary::IsValid(current) && current != ping) continue;
                if (current != ping) {
                    // 不同 Actor 的复制次序不固定。发送者引用未到时，仍接受本机原版已显示的同目标提示。
                    auto* w = ping->MarkWidget;
                    if (!UKismetSystemLibrary::IsValid(w) || w->GetOwningPlayer() != pc || !w->IsInViewport() ||
                        !w->IsVisible() || !(w->GetRenderOpacity() > 0) || w->MarkActor != enemy ||
                        !UKismetSystemLibrary::IsValid(w->TargetImage)) continue;
                    bool shown = true;
                    for (UWidget* item = w->TargetImage; item; item = item->GetParent())
                        if (!item->IsVisible() || !(item->GetRenderOpacity() > 0)) { shown = false; break; }
                    const auto size = USlateBlueprintLibrary::GetLocalSize(w->TargetImage->GetCachedGeometry());
                    if (!shown || !(size.X > 0 && size.Y > 0)) continue;
                }
                BrtUiJournal::Note(actor,BrtUiJournal::Stage::TeamPing);
                if (auto info = CaptureAt(hud,enemy->K2_GetActorLocation(),EPBCamp::Enemy,key,plane,actor,true))
                    if (Draw(hud,pc,key,*info,actor)) BrtUiJournal::Note(actor,BrtUiJournal::Stage::TeamPingDot);
            }
            // 本方已确认的侦察信号按游戏自己的名单失效；雷达不再重复主画面的视野判定。
            const auto mine = [&](const auto& sources) {
                for (auto* source : sources)
                    if (UKismetSystemLibrary::IsValid(source) && (source == pc->PlayerState ||
                        (actor->TeamID >= 0 && actor->TeamID < 2 && source->GetTeamId() == actor->TeamID))) return true;
                return false;
            };
            const auto visitConfirmed = [&](const auto& list, const auto& confirmed) {
                for (auto* key : list) {
                    if (!UKismetSystemLibrary::IsValid(key) || key->MarkableType != EPBMarkableType::Character || !confirmed(key)) continue;
                    auto* enemy = LivingEnemy(actor,key->GetOwner());
                    if (!enemy || enemy->MarkableComponent != key) continue;
                    const auto at = enemy->K2_GetActorLocation();
                    if (auto info = CaptureAt(hud, at, EPBCamp::Enemy, key, plane, actor,true)) Draw(hud,pc,key,*info,actor);
                }
            };
            visitConfirmed(marks->MarkedArray,[&](auto* key) { return key->bMarked && mine(key->MarkCounterArray); });
            visitConfirmed(marks->SharedMarkedArray,[&](auto* key) { return key->bSharedMarked && mine(key->SharedMarkCounterArray); });
            visitConfirmed(marks->SensorMarkedArray,[&](auto* key) { return key->bMarkedBySensor && mine(key->SensorMarkCounterArray); });
            visitConfirmed(marks->DynamicMarkableArray,[&](auto* key) {
                return (key->bMarked && mine(key->MarkCounterArray)) ||
                    (key->bSharedMarked && mine(key->SharedMarkCounterArray)) ||
                    (key->bMarkedBySensor && mine(key->SensorMarkCounterArray));
            });
            // 零售 Enemy Pin Self 从目标的 MarkCounterArray 取标记者，却只给 PlayerController_BP
            // 生成 MarkActor。AI 控制器走不到那一步；在本机 HUD 已知的目标上核对其复制来源。
            const auto friendlyBot = [&](const auto& sources) {
                for(auto* src:sources)if(UKismetSystemLibrary::IsValid(src) && src->bIsABot &&
                    src!=pc->PlayerState && src->GetTeamId()==actor->TeamID)return true;
                return false;
            };
            for(const auto& row:marks->InfoMap) {
                auto* key=row.Key();
                if(!UKismetSystemLibrary::IsValid(key) || key->MarkableType!=EPBMarkableType::Character)continue;
                auto* enemy=LivingEnemy(actor,key->GetOwner());
                if(!enemy || enemy->MarkableComponent!=key ||
                    (!friendlyBot(key->MarkCounterArray) && !friendlyBot(key->SharedMarkCounterArray)))continue;
                // 缓存只用于确认客户端已知道该目标；坐标取当前角色，避免用未初始化的缓存原点。
                BrtUiJournal::Note(actor,BrtUiJournal::Stage::FriendlyBotMark);
                if(auto info=CaptureAt(hud,enemy->K2_GetActorLocation(),EPBCamp::Enemy,key,plane,actor,true))
                    if(Draw(hud,pc,key,*info,actor))BrtUiJournal::Note(actor,BrtUiJournal::Stage::FriendlyBotDot);
            }
        }
        std::erase_if(extras,[](const Extra& e){ if (e.kept) return false; e.Remove(); return true; });
    }
};

inline void OnCharacter(APBCharacter* actor, std::string_view name)
{
    static View view;
    if (!actor) return;
    if (BrtSparrowReticle::Event(name,"NotifyBeKilled")) {
        if (view.pawn && view.pawn->Resolve() == actor) {
            view.Pass(actor,nullptr,nullptr,nullptr);
            view.deathEvent = true;
            view.sawDeadState = false;
        }
        return;
    }
    if (BrtSparrowReticle::Event(name,"ReceiveUnpossessed") ||
        BrtSparrowReticle::Event(name,"ReceiveEndPlay")) {
        BrtUiJournal::Unbind(actor);
        if (view.pawn && view.pawn->Resolve() == actor) view.Clear();
        return;
    }
    if (!BrtSparrowReticle::Event(name,"ReceiveTick")) return;
    auto* ctrl = actor->GetController();
    if (!ctrl || !ctrl->IsLocalPlayerController() || ctrl->K2_GetPawn() != actor) {
        BrtUiJournal::Unbind(actor);
        if (view.pawn && view.pawn->Resolve() == actor) view.Clear();
        return;
    }
    auto* pc = static_cast<APlayerController*>(ctrl);
    if (view.pawn && view.pawn->Resolve() != actor) view.Clear();
    if (!view.pawn) view.pawn.emplace(actor);
    auto now = Clock::now();
    if (now < view.next) return;
    view.next = now + std::chrono::milliseconds(125);
    const bool living = actor->IsAlive() && !actor->IsInKilledStatus();
    if (view.deathEvent && !living) view.sawDeadState = true;
    if (view.sawDeadState && living) view.sawDeadState = view.deathEvent = false;
    const bool scoped = InScope(actor);
    if (scoped) BrtUiJournal::Bind(actor,[]{return UKismetSystemLibrary::GetProjectSavedDirectory().ToWString();});
    else BrtUiJournal::Unbind(actor);
    if (!scoped || !living || view.deathEvent) {
        view.Pass(actor,pc,nullptr,nullptr);
        return;
    }
    if (!actor->IsInNormalRadarSignal()) {
        BrtUiJournal::Note(actor,BrtUiJournal::Stage::NoSignal);
        view.Pass(actor,pc,nullptr,nullptr); return;
    }
    auto* hud = view.Find(actor,pc,now);
    auto* subsystem = hud ? USubsystemBlueprintLibrary::GetWorldSubsystem(actor,UPBMarkerManager::StaticClass()) : nullptr;
    auto* marks = UKismetSystemLibrary::IsValid(subsystem) ? static_cast<UPBMarkerManager*>(subsystem) : nullptr;
    if (!hud) BrtUiJournal::Note(actor,BrtUiJournal::Stage::NoHud);
    else if (!marks) BrtUiJournal::Note(actor,BrtUiJournal::Stage::NoManager);
    view.Pass(actor,pc,hud,marks);
}
}
