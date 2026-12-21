#pragma once

#include "TravelValidation.hpp"
#include <memory>
#include <string_view>

namespace eternal::adapter {
// Record only an authenticated, observed death inside the separately
// enabled isolated save. Owning this adapter grants no inventory operation.
class WorldDeathValidation final {
    struct Impl;
    std::shared_ptr<Impl> impl_;
public:
    WorldDeathValidation();
    ~WorldDeathValidation();
    WorldDeathValidation(const WorldDeathValidation&)=delete;
    WorldDeathValidation& operator=(const WorldDeathValidation&)=delete;
    void enable(eternal::host::Host&,Level&,std::string_view storage,EcId128,
                TravelValidation::Resolve,TravelValidation::Issue);
    void disable() noexcept;
    void onTick(Level&) noexcept;
    void onDisconnect(WorldTravelSession) noexcept;
    // Unlike the diary, a paid return requires a recorded death that was
    // observed in this exact authenticated current session.
    std::optional<EcRequestId> confirmedOriginal(WorldTravelSession) noexcept;
};
} // namespace eternal::adapter
