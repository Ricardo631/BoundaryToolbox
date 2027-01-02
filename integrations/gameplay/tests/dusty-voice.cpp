#include "../community-dusty-asteroids/DustyRecovery.hpp"
#include "../community-local-voice/VoiceEvents.hpp"
#include <cassert>
#include <iostream>
#include <string_view>

#ifdef NDEBUG
#error Run with assertions enabled
#endif

using namespace brt::dusty;
using namespace brt::voice;

static void CheckDusty() {
    assert(KnownSpawnFrame(97) && KnownSpawnFrame(0));
    assert(!KnownSpawnFrame(-1) && !KnownSpawnFrame(96) && !KnownSpawnFrame(98));
    Recovery r;
    r.Bind(100);
    assert(r.Observe(3099, false) == Step::Wait);
    assert(r.Observe(3100, true) == Step::Existing);
    assert(r.Observe(9100, false) == Step::Wait && r.attempts == 0);

    r.Bind(0);
    assert(r.Observe(3000, false) == Step::Inspect && r.NeedsInitialize(0, 0));
    assert(!r.NeedsInitialize(0, 0) && !r.CanSpawn(0, 0));
    assert(r.Observe(4999, false) == Step::Wait);
    assert(r.Observe(5000, false) == Step::Inspect && r.CanSpawn(500, 500));
    r.requested = true;
    assert(!r.CanSpawn(500, 500) && r.Observe(7000, false) == Step::Wait);
    assert(r.Observe(9000, true) == Step::Generated);
    assert(r.Observe(11000, false) == Step::Wait);

    r.Bind(0);
    assert(!r.initialized && !r.requested);
    for (int n = 0; n < 4; ++n) {
        assert(r.Observe(3000 + 2000*n, false) == Step::Inspect);
        assert(!r.CanSpawn(10, 9) && !r.NeedsInitialize(10, 9));
    }
    assert(r.Observe(11000, false) == Step::Failed && r.finished);
    r.Bind(0);
    assert(r.Observe(3000, false) == Step::Inspect && r.NeedsInitialize(0, 0));
    assert(r.Observe(5000, true) == Step::Generated && !r.requested);
    // 实机空场：两张表均有 36,581 项，仍须重置已占用的生成节点。
    r.Bind(0);
    assert(r.Observe(3000, false) == Step::Inspect);
    assert(!r.CanSpawn(36581, 36581) && r.NeedsInitialize(36581, 36581));
    assert(!r.NeedsInitialize(36581, 36581));
    assert(r.Observe(5000, true) == Step::Generated && !r.requested);
    assert(r.Observe(7000, true) == Step::Wait);
}

static void CheckEvents() {
    int first{}, second{};
    Events events;
    Frame f{&first, 1, 1.f, false, false};
    assert(events.Sample(f, 0) == Line::Opening);
    assert(events.Sample(f, 100) == Line::None);
    f.kills++;
    assert(events.Sample(f, 200) == Line::KilledEnemy);
    f.kills++;
    assert(events.Sample(f, 400) == Line::None);
    assert(events.Sample(f, 900) == Line::None);
    f.air = .04f;
    assert(events.Sample(f, 1100) == Line::Breach);
    assert(events.Sample(f, 1200) == Line::None);
    f.repairing = true;
    assert(events.Sample(f, 1500) == Line::Repair);
    assert(events.Sample(f, 1700) == Line::None);
    f.air = .8f; f.repairing = false; f.reloading = true;
    assert(events.Sample(f, 1800) == Line::Reload);
    assert(events.Sample(f, 2000) == Line::None);
    f.reloading = false;
    assert(events.Sample(f, 2200) == Line::None);
    f.repairing = f.reloading = true;
    assert(events.Sample(f, 2300) == Line::None);
    f.air = 0.f;
    assert(events.Sample(f, 9300) == Line::Breach);
    events.LeaveLife();
    f.pawn = &second; f.kills += 5;
    assert(events.Sample(f, 9500) == Line::None);
    assert(events.Sample({}, 9600) == Line::None);
}

static void CheckOverlap() {
    Pending p;
    assert(p.Poll(Line::Opening, 0, true, "Other") == Line::None);
    assert(p.Poll(Line::None, 100, false, {}) == Line::None);
    assert(p.Poll(Line::None, 500, false, {}) == Line::Opening);
    assert(p.Poll(Line::None, 600, false, {}) == Line::None);
    assert(p.Poll(Line::KilledEnemy, 700, false, {}) == Line::None);
    assert(p.Poll(Line::None, 800, true, "V_Self_KillEnemy_Ilse") == Line::None);
    assert(p.Poll(Line::None, 1300, false, {}) == Line::None);
    assert(p.Poll(Line::Repair, 1400, true, {}) == Line::None);
    assert(p.Poll(Line::None, 3400, false, {}) == Line::None);
    assert(p.Poll(Line::Reload, 3900, true, {}) == Line::None);
    assert(p.Poll(Line::Breach, 4100, true, {}) == Line::None);
    assert(p.Poll(Line::None, 4300, false, {}) == Line::Breach);
}

static void CheckPaths() {
    using namespace std::literals;
    assert(!Operator("unknown") && Cue(Line::None, "Yang").empty());
    assert(Operator("SnIPeR") == "Yang"sv && Operator("SPIKER") == "YaoEr"sv);
    assert(Operator("ITEM_CHARACTER_FIXER") == "YaoYi"sv);
    for (auto [id, who] : {std::pair{"Item_Character_Snipe", "Yang"}, {"PEACE", "Sergey"},
         {"probe", "Lucas"}, {"Spike", "YaoEr"}, {"Doc", "YaoYi"}, {"Fort", "Ilse"}}) {
        assert(Operator(id) && Operator(id) == std::string_view(who));
        for (auto line : {Line::Opening, Line::KilledEnemy, Line::Breach, Line::Repair, Line::Reload})
            std::cout << Cue(line, who) << '\n';
    }
    for (auto sound : {"V_Self_FiringGrenade_Yang", "V_Self_FiringGrenade_Sergey",
        "V_Self_FiringLaunch_Sergey_Zh_02", "V_Self_FiringLaunch_Sergey_Zh_03",
        "V_Self_FiringLauncher_Sergey_En_01", "V_Self_FiringLauncher_Sergey_En_03"}) {
        assert(NeedsYangLauncher("Yang", sound));
        assert(!NeedsYangLauncher("Sergey", sound) && !NeedsYangLauncher("Ilse", sound));
    }
    assert(!NeedsYangLauncher("Yang", "V_Self_FiringLauncher_Yang_Zh_01"));
    assert(YangLauncher("V_Self_FiringLauncher_Sergey_En_01", "zh-Hans").ends_with("Yang_En_01"));
    assert(YangLauncher("V_Self_FiringLaunch_Sergey_Zh_02", "en").ends_with("Yang_Zh_01"));
    for (auto language : {"zh-Hans", "en"})
        std::cout << YangLauncher("V_Self_FiringGrenade_Yang", language) << '\n';
}

int main() {
    CheckDusty();
    CheckEvents();
    CheckOverlap();
    CheckPaths();
    std::cout << "PASS dusty, events, overlap, paths\n";
}
