#pragma once

#include "Host.hpp"
#include "EternalSDK/Core/phase2_abi.h"
#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <utility>
#include <vector>
#include <atomic>

class Level;
class Player;

namespace eternal::adapter {
struct PresenceSession {
    EcPlayerId id{};
    std::uint64_t generation{};
};
class FriendPresencePrompt final {
  public:
    using Resolve=std::function<std::optional<PresenceSession>(Player&)>;
    FriendPresencePrompt(eternal::host::Host&,Resolve);
    void enable() noexcept;
    void revoke() noexcept;
    void candidate(PresenceSession,std::uint64_t coreEpoch) noexcept;
    void left(PresenceSession) noexcept;
    void tick(Level&,std::uint64_t coreEpoch) noexcept;

  private:
    using Clock=std::chrono::steady_clock;
    using Key=std::pair<std::uint64_t,std::uint64_t>;
    struct Candidate {
        PresenceSession session;
        std::uint64_t epoch;
        Clock::time_point expires;
    };
    eternal::host::Host& host_;
    Resolve resolve_;
    std::atomic_bool enabled_{};
    // All non-atomic state belongs to the bound game thread.
    std::vector<Candidate> pending_;
    std::map<Key,Clock::time_point> subjectCooldown_,viewerCooldown_;
};
}
