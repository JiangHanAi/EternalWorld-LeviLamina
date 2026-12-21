#pragma once
#include "TravelValidation.hpp"
#include <filesystem>
#include <memory>
#include <string_view>

namespace eternal::adapter {
// The World validation controller must already have matched the actual save.
// A separate reviewed PvP config is required; never applies to another Level.
class WorldDuelValidation final {
    struct State;
    std::shared_ptr<State> state_;
public:
    WorldDuelValidation(eternal::host::Host&, TravelValidation::Resolve);
    ~WorldDuelValidation();
    WorldDuelValidation(const WorldDuelValidation&)=delete;
    WorldDuelValidation& operator=(const WorldDuelValidation&)=delete;
    void enable(const std::filesystem::path&,std::string_view configuredInstance,EcId128 verifiedInstance,
                Level&,std::string_view boundStorage);
    void disable() noexcept;
};
} // namespace eternal::adapter
