#pragma once

#include "EternalSDK/World/native_world_abi.h"
#include "WorldPublicTerrain.hpp"
#include <memory>
#include <string_view>

class Level;
namespace eternal::host { class Host; }
namespace ll::event { class ListenerBase; }

namespace eternal::adapter {
namespace fire { struct Scope; }

// Protects the native burn endpoints and the official spread placement target.
// It must only be enabled after the operator's isolated save is proven.
class WorldFireValidation final {
    std::shared_ptr<fire::Scope> scope_;
    std::shared_ptr<ll::event::ListenerBase> spread_;
    bool hooked_{};
public:
    WorldFireValidation()=default;
    ~WorldFireValidation();
    WorldFireValidation(const WorldFireValidation&)=delete;
    WorldFireValidation& operator=(const WorldFireValidation&)=delete;
    void enable(eternal::host::Host&,Level&,std::string_view storage,EcId128 instance,
                public_terrain::Snapshot protectedAreas={});
    void disable() noexcept;
};
} // namespace eternal::adapter
