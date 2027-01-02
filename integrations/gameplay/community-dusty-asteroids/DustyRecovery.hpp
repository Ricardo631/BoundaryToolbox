#pragma once
#include <cstdint>

namespace brt::dusty {
// Steam 14530908 的 SpawnFun 实测 Size 为 97；帧大小不等于入参数量。
inline constexpr int RetailSpawnFrame = 97;
inline bool KnownSpawnFrame(int bytes) { return bytes == RetailSpawnFrame || bytes == 0; }

// 只把观测到的模型算作成功。跨帧等关卡加载，绝不连发两次生成事件。
enum class Step { Wait, Inspect, Existing, Generated, Failed };
struct Recovery {
    std::int64_t due{};
    unsigned attempts{};
    bool initialized{}, requested{}, finished{};

    void Bind(std::int64_t now) {
        *this = {};
        due = now + 3000;
    }

    Step Observe(std::int64_t now, bool populated) {
        if (finished || now < due) return Step::Wait;
        if (populated) {
            finished = true;
            return initialized || requested ? Step::Generated : Step::Existing;
        }
        if (attempts == 4) {
            finished = true;
            return Step::Failed;
        }
        ++attempts;
        due = now + 2000;
        return requested ? Step::Wait : Step::Inspect;
    }

    bool NeedsInitialize(int nodes, int indices) {
        // 节点齐全也可能仍保留上一轮的占用标记。只对实测空场初始化一次。
        if (initialized || nodes < 0 || nodes != indices) return false;
        initialized = true;
        return true;
    }

    bool CanSpawn(int nodes, int indices) const {
        return initialized && !requested && nodes > 0 && indices == nodes;
    }
};
}
