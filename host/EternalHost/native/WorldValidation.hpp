#pragma once
#include "EternalSDK/World/native_world_abi.h"
#include "EternalSDK/Core/native_world_home_hold_abi.h"
#include "EternalSDK/Core/native_world_death_fare_abi.h"
#include "EternalSDK/Core/native_world_roam_fare_abi.h"
#include "EternalSDK/Core/native_world_pair_fare_abi.h"
#include "TravelValidation.hpp"
#include "WorldLandExpansionRecovery.hpp"
#include "runtime/Host.hpp"
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

class Player;

namespace eternal::adapter {
// Only the Host may connect live LL events to the native World policy.
struct PrivateHomeLease {
    EcId128 world;
    std::uint64_t providerGeneration;
};

struct DeathFareOffer {
    EcId128 world;
    EcRequestId original;
    std::int64_t diedAt;
};
class WorldValidation final {
    struct State;
    std::shared_ptr<State> state_;
    EcStatus privateHomeSlot(Player&,uint32_t,EcRequestId,bool publish) noexcept;
public:
    using ResolveActor = TravelValidation::Resolve;
    using IssueRequest = std::function<EcRequestId()>;
    using OpenNpcPanel = std::function<bool(Player&,std::function<bool(Player&)>)>;
    WorldValidation(eternal::host::Host&, eternal::host::LogSink, ResolveActor, IssueRequest,
                    OpenNpcPanel bank, OpenNpcPanel inn, OpenNpcPanel commissions,
                    OpenNpcPanel market, OpenNpcPanel stalls, OpenNpcPanel reputation, OpenNpcPanel fenghua);
    ~WorldValidation();
    WorldValidation(const WorldValidation&) = delete;
    WorldValidation& operator=(const WorldValidation&) = delete;
    bool enable(const std::filesystem::path& modDirectory);
    void disable() noexcept;
    std::optional<EcId128> acquisitionWorld(Player&) noexcept;
    std::optional<EcId128> fenghuaWorld(Level&) noexcept;
    std::optional<EcId128> consignmentExpiryWorld(Level&) noexcept;
    std::optional<PrivateHomeLease> privateHomeLease(Player&) noexcept;
    EcStatus inspectPrivateHomeSlot(Player&,uint32_t slot,EcRequestId revision) noexcept;
    EcStatus publishHomeSlot(Player&,uint32_t slot,EcRequestId revision) noexcept;
    // Remote access only to the same free landmarks already open as player commands.
    bool openPublicStation(Player&,std::function<bool(Player&)>,std::function<void(Player&)> arrived={},std::function<bool(Player&)> back={}) noexcept;
    bool publicHomesAvailable(Player&) noexcept;
    bool ordinaryHomeAvailable(Player&) noexcept;
    void visitOrdinaryHome(Player&,uint32_t,EcRequestId,const EcNativePlayerIdentity&,const EcNativeIngressApi&) noexcept;
    std::string ordinaryHomeOrder(Player&,const EcNativePlayerIdentity&,const EcNativeIngressApi&,
                                  EcId128 order,bool release) noexcept;
    std::optional<DeathFareOffer> deathFareOffer(Player&) noexcept;
    void returnToDeath(Player&,const DeathFareOffer&,const EcNativePlayerIdentity&,const EcNativeIngressApi&) noexcept;
    std::string deathFareOrder(Player&,const EcNativePlayerIdentity&,const EcNativeIngressApi&,
                               EcId128 order,bool release) noexcept;
    std::optional<EcId128> roamFareOffer(Player&) noexcept;
    void roam(Player&,EcId128,const EcNativePlayerIdentity&,const EcNativeIngressApi&) noexcept;
    std::string roamFareOrder(Player&,const EcNativePlayerIdentity&,const EcNativeIngressApi&,
                               EcId128 order,bool release) noexcept;
    std::pair<bool,std::string> remoteFare(Player&,std::string_view,const EcNativePlayerIdentity&,
                                        const EcNativeIngressApi&) noexcept;
    using PairAction=std::function<void(const EcNativePlayerIdentity&,const EcNativePlayerIdentity&,const EcNativeIngressApi&)>;
    using PairAuthenticate=std::function<void(Player&,Player&,const PairAction&)>;
    void configurePaidTravel(PairAuthenticate);
    struct LandWallet {std::int64_t minor,reputation;};
    using ReadLandWallet=std::function<std::optional<LandWallet>(Player&)>;
    std::optional<world_expansion::Approved> landExpansionOffer(Player&);
    void buyLandExpansion(Player&,const world_expansion::Approved&,const EcNativePlayerIdentity&,
                          const EcNativeIngressApi&) noexcept;
    std::string landExpansionOrder(Player&,const EcNativePlayerIdentity&,const EcNativeIngressApi&,
                                   EcId128 order,uint32_t userAction) noexcept;
    void configureLandInspection(ReadLandWallet);
    std::string pairFareOrder(Player&,const EcNativePlayerIdentity&,const EcNativeIngressApi&,
                               EcId128 order,bool release) noexcept;
    void onTravelTick(Level&) noexcept;
    void onTravelDisconnect(WorldTravelSession) noexcept;
};
} // namespace eternal::adapter
