#pragma once
#include "EternalSDK/World/native_world_abi.h"
#include "WorldPublicTerrain.hpp"
#include <memory>
#include <string_view>
class Level;
namespace eternal::host { class Host; }
namespace eternal::adapter {
namespace automation { struct Scope; }
class WorldAutomationValidation final {
    std::shared_ptr<automation::Scope> scope_;
    bool piston_{},hopper_{};
public:
    WorldAutomationValidation()=default;
    ~WorldAutomationValidation();
    WorldAutomationValidation(const WorldAutomationValidation&)=delete;
    WorldAutomationValidation& operator=(const WorldAutomationValidation&)=delete;
    void enable(eternal::host::Host&,Level&,std::string_view,EcId128,public_terrain::Snapshot);
    void disable() noexcept;
};
}
