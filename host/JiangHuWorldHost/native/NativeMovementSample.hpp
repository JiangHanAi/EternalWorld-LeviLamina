#pragma once

#include "mc/deps/vanilla_components/StateVectorComponent.h"
#include "mc/entity/components/ActorOwnerComponent.h"
#include "mc/entity/components/PlayerPositionModeComponent.h"
#include "mc/entity/components/PlayerPreMobTravelComponent.h"
#include "mc/world/actor/player/Player.h"
#include <optional>

namespace eternal::adapter::movement {
// Read the active player's ECS data at the server's normal tick. No client
// coordinates, previous-tick estimates or detached simulation snapshots.
inline std::optional<Vec3> travelStart(Player& player) {
    if (player.isClientSide() || player.isSimulated()) return {};
    const auto& context=player.getEntityContext();
    const auto owner=context.tryGetComponent<ActorOwnerComponent>();
    const auto state=context.tryGetComponent<StateVectorComponent>();
    const auto pre=context.tryGetComponent<PlayerPreMobTravelComponent>();
    if (!owner || owner->mActor.get()!=&player || !state ||
        &state->mPos.get()!=&player.getPosition() || !pre) return {};
    return pre->mPos.get();
}
} // namespace eternal::adapter::movement
