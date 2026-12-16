#pragma once
#include "EternalSDK/World/native_world_abi.h"
#include "runtime/Host.hpp"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>

class Level;
class Player;

namespace eternal::adapter {
struct WorldTravelSession {
    EcPlayerId id;
    std::uint64_t generation;
};
class TravelValidation final {
    struct Impl;
    std::shared_ptr<Impl> impl_;
public:
    using Resolve = std::function<std::optional<WorldTravelSession>(Player&)>;
    using Issue = std::function<EcRequestId()>;
    struct PaidHandoff {
        EcRequestId invite;
        WorldTravelSession sender,recipient;
        // Non-consuming check or final consume on the same synchronous
        // game-thread stack. No callback may retain this lease.
        std::function<bool(bool consume)> prepare;
    };
    using PaidAvailable = std::function<bool()>;
    using PaidPreflight = std::function<bool(Player&,Player&)>;
    using PaidExecute = std::function<void(Player&,Player&,const PaidHandoff&)>;
    void configurePaid(PaidAvailable,PaidPreflight,PaidExecute);
    TravelValidation(eternal::host::Host&, eternal::host::LogSink, Resolve, Issue);
    ~TravelValidation();
    TravelValidation(const TravelValidation&) = delete;
    TravelValidation& operator=(const TravelValidation&) = delete;
    // WorldValidation must already have matched the actual store and its private
    // saved identity marker. This adapter needs a separate per-ID opt-in.
    void enable(const std::filesystem::path&, std::string_view instance, Level&, std::string_view rawPath) noexcept;
    void disable() noexcept;
    void onTick(Level&) noexcept;
    void onDisconnect(WorldTravelSession) noexcept;
    // Only after the Host has observed exact same-session native displacement.
    void onConfirmedMove(WorldTravelSession) noexcept;
};
} // namespace eternal::adapter
