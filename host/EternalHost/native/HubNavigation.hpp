#pragma once
#include <functional>
#include <type_traits>
#include <utility>

class Player;
namespace eternal::adapter::hub_navigation {
// Carry an optional, UI-only return action through nested copies of an existing
// panel callback. Command, handbook-item and NPC entry points have no parent.
template<class Signature> struct Endpoint;
template<class R,class... Args>
struct Endpoint<R(Args...)> {
    Endpoint()=default;
    template<class F> requires (!std::is_same_v<std::remove_cvref_t<F>,Endpoint> &&
        std::is_invocable_r_v<R,F&,Args...>)
    Endpoint(F&& fn):invoke_(std::forward<F>(fn)){}
    explicit operator bool() const noexcept{return static_cast<bool>(invoke_);}
    R operator()(Args... args) const{return invoke_(std::forward<Args>(args)...);}
    std::function<bool(Player&)> back;
    bool backToGuide{};
    const char* backLabel()const noexcept{return backToGuide?"返回新手路线":"返回快捷菜单";}
private:
    std::function<R(Args...)> invoke_;
};
}
