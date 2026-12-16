#pragma once
#include "EternalSDK/World/native_world_abi.h"
#include "EternalSDK/World/native_death_return_abi.h"
#include "EternalSDK/World/native_home_inspection_abi.h"
#include "EternalSDK/World/native_land_expansion_abi.h"
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace eternal::world {
using Time = std::int64_t;
struct Result {
    EcStatus code;
    std::string text;
};
struct LandTier {
    int width;
    Time requiredReputation;
    Time priceMinor;
};
// An additional 32x32 lot costs 800 liang. Only first placement is free;
// expansion and additional purchase cannot run until Core can reserve funds.
inline constexpr LandTier tiers[]{{32,0,80000},{48,100,80000},{64,300,200000},{96,800,500000}};
inline constexpr Time invitationCost = 500;
class World final {
    struct State;
    std::unique_ptr<State> state;
public:
    explicit World(const std::string& path, Time appliedAt);
    ~World();
    World(const World&)=delete;
    World& operator=(const World&)=delete;
    // Only call from the owning game thread with authenticated, server-issued IDs.
    EcStatus observe(const EwObservation& event);
    EcStatus policy(const EwPolicyQuery& query);
    using SocialCheck = bool (*)(EcPlayerId, EcPlayerId) noexcept;
    EcStatus travel(const EwTravelAction& action, Time steadyMs, SocialCheck mayInvite);
    Result duel(EcPlayerId player, std::string_view args);
    Result land(EcPlayerId player, EcRequestId request, std::string_view args, Time now);
    EcStatus inspectLandExpansion(const EwLandExpansionQuery&,EwLandExpansionCandidate&);
    Result homes(EcPlayerId player, std::string_view args);
    EcStatus resolvePrivateHome(const EwPrivateHomeQuery&,EwBlock& candidate,bool ordinaryOnly=false);
    EcStatus resolvePrimaryHome(const EwPrimaryHomeQuery&,EwPrimaryHomeLocation&);
    EcStatus listPublicHomes(const EwPublicHomeQuery&,EwPublicHomeList&);
    EcStatus resolveDeathReturn(const EwDeathReturnQuery&,EwDeathReturnCandidate&,Time now);
    Result deaths(EcPlayerId player);
};
} // namespace eternal::world
