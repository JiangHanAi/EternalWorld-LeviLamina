#pragma once
#include "TravelValidation.hpp"
#include "runtime/Host.hpp"
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

class Level;
class Player;

namespace eternal::adapter {

class WorldServiceNpc final {
public:
    // The lease is required on every follow-up: it checks the exact same NPC,
    // save, and player session again before applying an offered action.
    using NpcLease = std::function<bool(Player&)>;
    using OpenPanel = std::function<bool(Player&,NpcLease)>;
    WorldServiceNpc(eternal::host::Host&,TravelValidation::Resolve,OpenPanel bank,OpenPanel inn,OpenPanel commissions,OpenPanel market,OpenPanel stalls,OpenPanel reputation,OpenPanel fenghua);
    ~WorldServiceNpc();
    WorldServiceNpc(const WorldServiceNpc&) = delete;
    WorldServiceNpc& operator=(const WorldServiceNpc&) = delete;

    // Called only after WorldValidation verifies the opt-in save and its on-disk marker.
    void enable(Level&,std::string_view storage,EcId128 world,std::string_view marker,
                const std::filesystem::path& modDirectory,OpenPanel station,OpenPanel arena);
    void disable() noexcept;

    struct Scope;
private:
    eternal::host::Host& host_;
    TravelValidation::Resolve resolve_;
    OpenPanel bank_,inn_,commissions_,market_,stalls_,reputation_,fenghua_;
    std::shared_ptr<Scope> scope_;
    bool hooked_{};
};
} // namespace eternal::adapter
