#pragma once
#include "Host.hpp"
#include "EternalSDK/Life/native_commission_abi.h"
#include <functional>
#include <memory>
#include <optional>

class Level;
class Player;

namespace eternal::adapter {
class LifeCommissionHooks {
    struct Impl;
    std::shared_ptr<Impl> impl_;
public:
    using LiveActor=std::function<std::optional<EcPlayerId>(Player&)>;
    LifeCommissionHooks(eternal::host::Host& host,eternal::host::LogSink log,LiveActor actor);
    ~LifeCommissionHooks();
    void enable(const std::filesystem::path& modDirectory) noexcept;
    void onTick(Level& level) noexcept;
    void resetWalking(const Player* player) noexcept;
    std::optional<ElEncounterCommissionFact> freezeEncounter(Level&,const ElVerifiedHostileDefeat&) noexcept;
    EcStatus commitEncounter(Level&,const ElEncounterCommissionFact&) noexcept;
    std::optional<EcId128> rewardWorld(Level&) noexcept;
    void flush() noexcept;
    void disable() noexcept;
};
}
