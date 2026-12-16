#pragma once
#include "EternalSDK/Core/phase2_abi.h"
#include "runtime/Host.hpp"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>

class Level;
class Player;
namespace eternal::adapter {
class LifeXpObserver {
public:
    struct Session {EcPlayerId id;std::uint64_t generation;};
    using LiveSession=std::function<std::optional<Session>(Player&)>;
    LifeXpObserver(eternal::host::Host&,eternal::host::LogSink,LiveSession);
    ~LifeXpObserver();
    void enable(const std::filesystem::path&) noexcept;
    void onTick(Level&) noexcept;
    void flush() noexcept;
    void disable() noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
