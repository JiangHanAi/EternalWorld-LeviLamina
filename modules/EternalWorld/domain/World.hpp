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
enum class LandExpansionState:uint32_t { Reserved=1, Armed, Applied, Cancelled, Settled };
struct LandExpansionOriginal {
    EwLandExpansionCandidate geometry{};
    EcRequestId order{},baseRevision{},walletHold{},walletAttempt{},cancelProof{},captureProof{};
    LandExpansionState state{};
    Time createdAt{},changedAt{};
};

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
    // Staged trusted adapter can request the current exact pre-change revision
    // and exclude only its own durable, reauthenticated original.
    EcStatus inspectLandExpansionRevision(const EwLandExpansionQuery&,const LandExpansionOriginal* exact,
                                           EwLandExpansionCandidate&,EcRequestId& revision);
    // Staged cross-store journal, not exposed through gameplay or native SDK.
    // Future Host may only pass real Core originals from its trusted bridge.
    EcStatus reserveLandExpansion(const EwLandExpansionQuery&,const EwLandExpansionCandidate& confirmed,
                                  EcRequestId revision,EcRequestId order,Time now,LandExpansionOriginal&);
    EcStatus readLandExpansion(EcPlayerId,EcId128 world,EcRequestId order,LandExpansionOriginal&);
    EcStatus armLandExpansion(const LandExpansionOriginal& expected,EcRequestId hold,EcRequestId attempt,
                              Time now,LandExpansionOriginal&);
    EcStatus applyLandExpansion(const EwLandExpansionQuery&,const LandExpansionOriginal& expected,
                                Time now,LandExpansionOriginal&);
    EcStatus cancelLandExpansion(const LandExpansionOriginal& expected,EcRequestId coreClosed,Time now,LandExpansionOriginal&);
    EcStatus settleLandExpansion(const LandExpansionOriginal& expected,EcRequestId coreCaptured,Time now,LandExpansionOriginal&);
    Result homes(EcPlayerId player, std::string_view args);
    EcStatus resolvePrivateHome(const EwPrivateHomeQuery&,EwBlock& candidate,bool ordinaryOnly=false);
    EcStatus resolvePrimaryHome(const EwPrimaryHomeQuery&,EwPrimaryHomeLocation&);
    EcStatus listPublicHomes(const EwPublicHomeQuery&,EwPublicHomeList&);
    EcStatus resolveDeathReturn(const EwDeathReturnQuery&,EwDeathReturnCandidate&,Time now);
    Result deaths(EcPlayerId player);
};
} // namespace eternal::world
