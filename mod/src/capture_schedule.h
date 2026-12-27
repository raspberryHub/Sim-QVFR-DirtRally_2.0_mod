// When a frame is recorded: every `every` seconds, at most `kMax` in total and half of them for frames with few draws
// (menus, loading), so a long wait in the menus leaves room for the stage itself.
#pragma once
#include <cstdint>

namespace dr2 {

struct CaptureSchedule {
    static constexpr int kMax = 16;
    static constexpr int kMaxLight = 4;
    static constexpr std::uint32_t kStageDraws = 600;  // a frame with this many draws is taken for a stage

    std::uint64_t everyMs = 15000;
    std::uint64_t last = 0;
    int stage = 0, light = 0;

    // Asked at each frame's end with the draws of the frame that ended: record the next one?
    bool next(std::uint64_t nowMs, std::uint32_t draws) {
        if (!draws || (last && nowMs - last < everyMs))
            return false;
        const bool isStage = draws >= kStageDraws;
        if (isStage ? stage >= kMax - kMaxLight : light >= kMaxLight)
            return false;
        ++(isStage ? stage : light);
        last = nowMs;
        return true;
    }
    int total() const { return stage + light; }
};

}  // namespace dr2
