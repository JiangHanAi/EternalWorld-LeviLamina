#pragma once
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>

namespace eternal::adapter::fenghua {
using Clock=std::chrono::steady_clock;
class Cadence final {
    std::array<Clock::time_point,21> ticks_{};
    std::size_t cursor_{},used_{};
    Clock::time_point nextWork_{};
    unsigned budget_{};
public:
    void reset() noexcept {cursor_=used_=0;nextWork_={};budget_=0;}
    unsigned budget() const noexcept {return budget_;}
    bool observe(Clock::time_point when) noexcept {
        budget_=0;
        if(used_) {
            const auto last=ticks_[(cursor_+ticks_.size()-1)%ticks_.size()];
            if(when<=last||when-last>std::chrono::milliseconds(125))reset();
        }
        ticks_[cursor_]=when;
        cursor_=(cursor_+1)%ticks_.size();
        used_=std::min(used_+1,ticks_.size());
        if(used_!=ticks_.size()||when<nextWork_)return false;
        // 20 genuine LevelTick intervals / 1.25 live seconds = 16 TPS.
        // Unknown/stale ticks, clock discontinuities and <16 TPS render nothing.
        const auto elapsed=when-ticks_[cursor_];
        if(elapsed<=Clock::duration::zero()||elapsed>std::chrono::milliseconds(1250))return false;
        // At 16 to <18 TPS, continue low-density feedback at most once per
        // second. Never catch up by replaying packets after a stall.
        const bool reduced=elapsed>std::chrono::nanoseconds(1111111111);
        budget_=reduced?1u:5u;
        nextWork_=when+std::chrono::milliseconds(reduced?1000:600);
        return true;
    }
};
} // namespace eternal::adapter::fenghua
