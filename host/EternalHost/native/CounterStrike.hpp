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
public:
    const Target* target() const { return target_ ? &*target_ : nullptr; }
    bool arm(Target target,Time now,CounterPlan plan) {
        if(!plan.valid()||target_||now<ready_)return false;
        target_=std::move(target);
        warned_=false;
        due_=now+Ms{500};
        ready_=now+Ms{plan.warningMs+plan.cooldownMs};
        return true;
    }
    Step tick(Time now,CounterPlan plan,bool verified) {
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
