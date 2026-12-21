#pragma once
#include "EternalSDK/Encounters/native_encounters_abi.h"
#include "EternalSDK/Core/native_ingress_abi.h"
#include "runtime/Host.hpp"
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

class Player;
class Level;

namespace eternal::adapter {
class EncountersValidation final {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    struct Session { EcPlayerId id{}; std::uint64_t generation{}; };
    using ResolveActor=std::function<std::optional<Session>(Player&)>;
    using FreezeCommission=std::function<std::optional<ElEncounterCommissionFact>(Level&,const ElVerifiedHostileDefeat&)>;
    using CommitCommission=std::function<EcStatus(Level&,const ElEncounterCommissionFact&)>;
    EncountersValidation(eternal::host::Host&,eternal::host::LogSink,ResolveActor,FreezeCommission,CommitCommission);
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
    EcStatus syncConsoleCommission(std::string_view confirmedRound);
    std::string consoleAudit(std::string_view roundKey) const;
    enum class PayoutState { Unavailable, Pending, Posted };
    struct PayoutResult { PayoutState state{}; std::int64_t coinMinor{},reputation{}; EcId128 coreReceipt{}; };
    PayoutResult receiveReward(Player&,const EcNativePlayerIdentity&,const Session&,EcNativeBridgeToken,
                               std::string_view, bool confirm,bool mixedItemPath=false) noexcept;
    struct ItemResult { PayoutState state{}; bool walletVerified{}; };
    ItemResult receiveRewardItem(Player&,const EcNativePlayerIdentity&,const Session&,EcNativeBridgeToken,
                                 std::string_view,bool confirm) noexcept;
};
} // namespace eternal::adapter
