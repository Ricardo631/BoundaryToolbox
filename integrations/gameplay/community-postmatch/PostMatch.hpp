#pragma once
#include <atomic>
#include <cstdint>

namespace brt::postmatch {
class Drain {
    // 只有游戏线程写 emptySince；后台线程不访问 UE 对象。
    std::uint64_t emptySince = 0;
    std::atomic<bool> started{false};
    std::atomic<bool> emptyConfirmed{false};

public:
    bool Begin() { return !started.exchange(true); }
    bool Active() const { return started.load(); }
    void Observe(std::uint64_t now, int connections) {
        if (!Active()) return;
        if (connections != 0) {
            emptySince = 0;
            emptyConfirmed.store(false);
        } else if (!emptySince) {
            emptySince = now;
        } else if (now - emptySince >= 2000) {
            emptyConfirmed.store(true);
        }
    }
    static std::uint64_t DeadlineMs(int resultSeconds, int endingSeconds) {
        // 原生展示时间之外留两分钟给大厅切换或失去响应的客户端。
        auto ms = [](int n) { return n > 0 ? std::uint64_t(n) * 1000 : 0; };
        return 120000 + ms(resultSeconds) + ms(endingSeconds);
    }
    bool Drained(std::uint64_t elapsed) const {
        return elapsed >= 12000 && emptyConfirmed.load();
    }
};
}
