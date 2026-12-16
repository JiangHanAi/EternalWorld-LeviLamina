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
    using BankText = std::function<std::optional<std::string>(Player&)>;
    WorldServiceNpc(eternal::host::Host&,TravelValidation::Resolve,BankText);
    ~WorldServiceNpc();
    WorldServiceNpc(const WorldServiceNpc&) = delete;
    WorldServiceNpc& operator=(const WorldServiceNpc&) = delete;

    // Called only after WorldValidation verifies the opt-in save and its on-disk marker.
    void enable(Level&,std::string_view storage,EcId128 world,std::string_view marker,
                const std::filesystem::path& modDirectory);
    void disable() noexcept;

    struct Scope;
private:
    eternal::host::Host& host_;
    TravelValidation::Resolve resolve_;
    BankText bank_;
    std::shared_ptr<Scope> scope_;
    bool hooked_{};
};
} // namespace eternal::adapter
