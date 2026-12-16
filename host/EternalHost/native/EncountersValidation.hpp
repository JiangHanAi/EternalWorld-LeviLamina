#pragma once
#include "EternalSDK/Encounters/native_encounters_abi.h"
#include "runtime/Host.hpp"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

class Player;

namespace eternal::adapter {
class EncountersValidation final {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    struct Session { EcPlayerId id{}; std::uint64_t generation{}; };
    using ResolveActor=std::function<std::optional<Session>(Player&)>;
    EncountersValidation(eternal::host::Host&,eternal::host::LogSink,ResolveActor);
    ~EncountersValidation();
    EncountersValidation(const EncountersValidation&)=delete;
    EncountersValidation& operator=(const EncountersValidation&)=delete;
    // No configuration, isolated marker, usable live target, or Host-only
    // Encounters service: no listeners and no damage hook.
    bool enable(const std::filesystem::path& modDirectory);
    void disable() noexcept;
    // These entry points are usable only by LLAdapter's dedicated-console
    // route / bound tick, not from a player Invocation.
    bool requestConsoleSpawn();
    void pollConsoleSpawn() noexcept;
    bool requestConsoleHalt(std::string_view roundKey);
    bool requestConsoleRecovery(std::string_view confirmedRound);
    void pollConsoleRecovery() noexcept;
    std::string consoleAudit(std::string_view roundKey) const;
};
} // namespace eternal::adapter
