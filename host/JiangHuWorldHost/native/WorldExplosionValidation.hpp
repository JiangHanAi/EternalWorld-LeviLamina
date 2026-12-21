#pragma once

#include "EternalSDK/World/native_world_abi.h"
#include "WorldPublicTerrain.hpp"
#include <memory>
#include <string_view>

class Level;
namespace eternal::host { class Host; }

namespace eternal::adapter {
namespace blast { struct Scope; }

// Only arms for a separately opted-in, marker-verified isolated Bedrock save.
class WorldExplosionValidation final {
    eternal::host::Host& host_;
    std::shared_ptr<blast::Scope> scope_;
    bool hooked_{};
public:
    explicit WorldExplosionValidation(eternal::host::Host& host) : host_(host) {}
    ~WorldExplosionValidation();
    WorldExplosionValidation(const WorldExplosionValidation&)=delete;
    WorldExplosionValidation& operator=(const WorldExplosionValidation&)=delete;
    void enable(Level&,std::string_view storage,EcId128 instance,public_terrain::Snapshot protectedAreas={});
    void disable() noexcept;
};
} // namespace eternal::adapter
