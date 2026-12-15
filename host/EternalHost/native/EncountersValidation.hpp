#pragma once
#include "EternalSDK/Encounters/native_encounters_abi.h"
#include "runtime/Host.hpp"
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>

class Player;

namespace eternal::adapter {
class EncountersValidation final {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    using ResolveActor=std::function<std::optional<EcPlayerId>(Player&)>;
    EncountersValidation(eternal::host::Host&,eternal::host::LogSink,ResolveActor);
    ~EncountersValidation();
    EncountersValidation(const EncountersValidation&)=delete;
    EncountersValidation& operator=(const EncountersValidation&)=delete;
    // No configuration, isolated marker, usable live target, or Host-only
    // Encounters service: no listeners and no damage hook.
    bool enable(const std::filesystem::path& modDirectory);
    void disable() noexcept;
};
} // namespace eternal::adapter
