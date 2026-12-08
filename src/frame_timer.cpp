#include "frame_timer.h"

#include <algorithm>

void FrameTimer::tick(uint64_t nowTicks, uint64_t ticksPerSecond) {
    if (prevTicks_ != 0) {
        lastMs_ = 1000.0 * static_cast<double>(nowTicks - prevTicks_) / static_cast<double>(ticksPerSecond);
        // Exponential moving average so the title bar reading is stable.
        averageMs_ = averageMs_ == 0.0 ? lastMs_ : averageMs_ * 0.95 + lastMs_ * 0.05;
        worstMs_ = std::max(worstMs_, lastMs_);
        if (lastMs_ > kBudgetMs) {
            ++overBudget_;
        }
    }
    prevTicks_ = nowTicks;
}

void FrameTimer::resetWindow() {
    worstMs_ = 0.0;
    overBudget_ = 0;
}
