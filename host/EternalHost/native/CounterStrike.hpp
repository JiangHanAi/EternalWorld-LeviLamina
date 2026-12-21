#pragma once
#include <chrono>
#include <optional>
#include <utility>

namespace eternal::adapter::encounter {
struct CounterPlan {
    int warningMs{}, cooldownMs{};
    constexpr bool valid() const noexcept {
        return warningMs>=1000 && warningMs<=5000 && cooldownMs>=5000 && cooldownMs<=120000;
    }
};
// Only an actual observed hit can select a different phase. The pending
// warning and its recovery interval remain pinned until the move ends.
struct CounterPhase {
    int thresholdPercent{};
    CounterPlan timing;
    constexpr bool valid() const noexcept {
        return thresholdPercent>=1 && thresholdPercent<=99 && timing.valid();
    }
    constexpr bool applies(double health,double maximum) const noexcept {
        return valid() && maximum>0 && maximum<=16777216 && health>0 && health<=maximum &&
               health*100.0<=maximum*thresholdPercent;
    }
};
enum class Step { Idle, Warn, Strike, Cancel };
// At most one outstanding move per round. Never resume a late or missed
// swing, even if the target comes back into reach on a later tick.
template<class Target>
class CounterStrike {
    using Time=std::chrono::steady_clock::time_point;
    using Ms=std::chrono::milliseconds;
    std::optional<Target> target_;
    Time due_{},ready_{};
    bool warned_{};
    CounterPlan armed_{};
public:
    const Target* target() const { return target_ ? &*target_ : nullptr; }
    bool arm(Target target,Time now,CounterPlan plan) {
        if(!plan.valid()||target_||now<ready_)return false;
        target_=std::move(target);
        warned_=false;
        armed_=plan;
        due_=now+Ms{500};
        ready_=now+Ms{plan.warningMs+plan.cooldownMs};
        return true;
    }
    Step tick(Time now,bool verified) {
        const auto plan=armed_;
        if(!target_)return Step::Idle;
        if(!verified||!plan.valid()||now>due_+Ms{250}){
            target_.reset();
            return Step::Cancel;
        }
        if(!warned_){
            warned_=true;
            due_=now+Ms{plan.warningMs};
            ready_=due_+Ms{plan.cooldownMs};
            return Step::Warn;
        }
        if(now<due_)return Step::Idle;
        target_.reset();
        ready_=now+Ms{plan.cooldownMs};
        return Step::Strike;
    }
};
}
