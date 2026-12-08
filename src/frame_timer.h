#pragma once

#include <cstdint>

// Tracks frame times against the Phase 0 budget (8.3 ms for 120 fps).
class FrameTimer {
public:
    static constexpr double kBudgetMs = 1000.0 / 120.0;

    void tick(uint64_t nowTicks, uint64_t ticksPerSecond);

    double lastMs() const { return lastMs_; }
    double averageMs() const { return averageMs_; }
    double worstMs() const { return worstMs_; }
    uint64_t framesOverBudget() const { return overBudget_; }
    void resetWindow();

private:
    uint64_t prevTicks_ = 0;
    double lastMs_ = 0.0;
    double averageMs_ = 0.0;
    double worstMs_ = 0.0;
    uint64_t overBudget_ = 0;
};
