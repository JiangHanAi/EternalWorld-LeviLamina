#pragma once
#include "EternalSDK/World/native_world_abi.h"
#include "runtime/Host.hpp"
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>

class Player;

namespace eternal::adapter {
// Only the Host may connect live LL events to the native World policy.
class WorldValidation final {
    struct State;
    std::shared_ptr<State> state_;
public:
    using ResolveActor = std::function<std::optional<EcPlayerId>(Player&)>;
    using IssueRequest = std::function<EcRequestId()>;
    WorldValidation(eternal::host::Host&, eternal::host::LogSink, ResolveActor, IssueRequest);
    ~WorldValidation();
    WorldValidation(const WorldValidation&) = delete;
    WorldValidation& operator=(const WorldValidation&) = delete;
    bool enable(const std::filesystem::path& modDirectory);
    void disable() noexcept;
};
} // namespace eternal::adapter
