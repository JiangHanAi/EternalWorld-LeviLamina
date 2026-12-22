#include "WorldValidation.hpp"
#include "EternalSDK/Core/native_world_remote_fare_abi.h"
#include "EternalSDK/World/remote_landmarks.hpp"
#include "ParticlePreview.hpp"
#include "RuntimeMotd.hpp"
#include "ContentHandbook.hpp"
#include "WorldContainerFootprint.hpp"
#include "WorldFixtureFootprint.hpp"
#include "WorldServiceNpc.hpp"
#include "WorldHomeSafety.hpp"
#include "WorldLandExpansionBridge.hpp"
#include "EternalSDK/World/native_home_inspection_abi.h"
#include "EternalSDK/World/native_land_expansion_abi.h"
#include "WorldDuelValidation.hpp"
#include "WorldExplosionValidation.hpp"
#include "WorldFireValidation.hpp"
#include "WorldAutomationValidation.hpp"
#include "MaintenanceAdmission.hpp"
#include "WorldDeathValidation.hpp"
#include "WorldRemainsValidation.hpp"
#include "WorldCleanupPreview.hpp"
#include "EternalSDK/World/native_death_return_abi.h"
#include "WorldPublicTerrain.hpp"
#include "ll/api/command/CommandHandle.h"
#include "ll/api/command/CommandRegistrar.h"
#include "ll/api/event/EventBus.h"
#include "ll/api/event/player/PlayerDestroyBlockEvent.h"
#include "ll/api/event/player/PlayerInteractBlockEvent.h"
#include "ll/api/event/player/PlayerPlaceBlockEvent.h"
#include "ll/api/service/Bedrock.h"
#include "ll/api/form/SimpleForm.h"
#include "mc/deps/core/file/PathBuffer.h"
#include "mc/deps/core/math/Vec3.h"
#include "mc/network/NetworkIdentifier.h"
#include "mc/server/commands/CommandOrigin.h"
#include "mc/server/commands/CommandOriginType.h"
#include "mc/server/commands/CommandOutput.h"
#include "mc/server/commands/CommandRawText.h"
#include "mc/world/level/BlockSource.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/dimension/DimensionType.h"
#include "mc/world/level/dimension/Dimension.h"
#include "mc/world/level/storage/LevelStorage.h"
#include "mc/world/phys/AABB.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <random>
#include <stdexcept>
#include <system_error>
#include <utility>
#include <vector>

namespace eternal::adapter {
// LeviLamina reflects command fields via Boost.PFR; these types need linkage.
struct HomeMarkArgs {CommandRawText slot;};
struct HomeVisitArgs {CommandRawText name;};
namespace {
constexpr char configName[] = "world-validation.json";
constexpr char markerName[] = ".eternalworld-validation-id";
constexpr char claimsName[] = "world-claim-validation.json";
constexpr char particlePreviewName[] = "presentation-particle-preview.id";
constexpr char motdName[] = "presentation-motd-validation.id";
constexpr char noticeBoardName[] = "content-notice-board-validation.json";
constexpr std::string_view lecternType = "minecraft:lectern";
constexpr auto noticeRepeatWindow = std::chrono::milliseconds(650);
constexpr char containerName[] = "world-container-validation.id";
constexpr char fixtureName[] = "world-fixture-validation.id";
constexpr char blastName[] = "world-explosion-validation.id";
constexpr char fireName[] = "world-fire-validation.id";
constexpr char deathLogName[] = "world-death-validation.id";
constexpr char deathReturnName[] = "world-death-return-validation.id";
constexpr char deathFareRouteName[] = "world-death-fare-route-validation.id";
constexpr char roamName[] = "world-roam-validation.json";
constexpr char landExpansionName[] = "world-land-expansion-validation.json";
constexpr char landPaidName[] = "world-land-paid-route-validation.id";
constexpr char pairTravelName[] = "world-invite-paid-route-validation.id";
constexpr int roamLimit=1048573;
constexpr int roamChecks=96;
constexpr char publicTerrainName[] = "world-public-terrain-validation.json";
constexpr char homeName[] = "world-home-validation.id";
constexpr char primaryHomeName[] = "world-primary-home-travel-validation.id";
constexpr char publicHomeName[] = "world-public-home-validation.id";
constexpr char ordinaryHomeName[] = "world-ordinary-home-travel-validation.id";
// Only the five free, operator-provisioned landmarks. No raw coordinates,
// target players, arbitrary file names or priced destinations on this route.
struct FreeLandmark {
    const char* warp; // nullptr preserves the original standalone /ecore hub.
    const char* config;
    const char* stationLabel;
    const char* arrived;
};
constexpr std::array freeLandmarks{
    FreeLandmark{nullptr, "world-hub-validation.json",        "前往主城",    "已免费返回主城。"},
    FreeLandmark{"notice","world-warp-notice-validation.json","前往江湖告示","已免费抵达江湖告示。"},
    FreeLandmark{"market","world-warp-market-validation.json","前往江湖集市","已免费抵达江湖集市。"},
    FreeLandmark{"arena", "world-warp-arena-validation.json", "前往演武场",  "已免费抵达演武场。"},
    FreeLandmark{"farm",  "world-warp-farm-validation.json",  "前往公共农田","已免费抵达公共农田。"}
};
constexpr auto freeTravelRepeatWindow = std::chrono::seconds(2);
constexpr std::int32_t plotHalf = EW_FIRST_LAND_WIDTH / 2;
namespace fs = std::filesystem;

std::string readBounded(const fs::path& path) {
    // Both files are provisioned by the operator, not by a player or module.
    if (fs::symlink_status(path).type() != fs::file_type::regular)
        throw std::runtime_error("Expected a regular file");
    std::array<char, 4097> data{};
    std::ifstream input(path, std::ios::binary);
    if (!input) throw std::runtime_error("Cannot read validation file");
    input.read(data.data(), static_cast<std::streamsize>(data.size()));
    const auto size = input.gcount();
    if (input.bad() || !input.eof() || size <= 0 || size >= static_cast<std::streamsize>(data.size()))
        throw std::runtime_error("Validation file exceeds its bound");
    return {data.data(),static_cast<std::size_t>(size)};
}

struct Settings {
    fs::path storage;
    std::string instanceText;
    EcId128 instance{};
};

std::optional<Settings> settings(const fs::path& modDirectory) {
    const auto file = modDirectory / "config" / configName;
    std::error_code error;
    const auto status = fs::symlink_status(file,error);
    if (status.type()==fs::file_type::not_found &&
        (!error || error==std::errc::no_such_file_or_directory)) return {};
    if (error) throw std::runtime_error("Cannot inspect World validation configuration");
    bool duplicate=false;
    std::array<bool,3> seen{};
    auto checkKeys = [&](int, nlohmann::json::parse_event_t event, nlohmann::json& value) {
        if (event==nlohmann::json::parse_event_t::key) {
            const auto& key=value.get_ref<const std::string&>();
            const auto index=key=="mode"?0u:key=="storage_path"?1u:key=="world_instance_id"?2u:3u;
            if (index>=seen.size() || seen[index]) duplicate=true;
            else seen[index]=true;
        }
        return true;
    };
    const auto json = nlohmann::json::parse(readBounded(file),checkKeys);
    if (duplicate || !json.is_object() || json.size()!=3 ||
        !json.contains("mode") || !json.contains("storage_path") || !json.contains("world_instance_id") ||
        !json["mode"].is_string() || json["mode"]!="isolated-test" ||
        !json["storage_path"].is_string() || !json["world_instance_id"].is_string())
        throw std::runtime_error("Invalid World validation configuration");
    Settings out;
    const auto& storage=json["storage_path"].get_ref<const std::string&>();
    if (storage.empty() || storage.size()>1024 || storage.find('\0')!=std::string::npos)
        throw std::runtime_error("Invalid World validation path");
    out.storage=fs::u8path(storage);
    if (!out.storage.is_absolute()) throw std::runtime_error("World validation path must be absolute");
    out.instanceText=json["world_instance_id"].get<std::string>();
    const auto& hex=out.instanceText;
    if (hex.size()!=32 || hex.find_first_not_of("0123456789abcdef")!=std::string::npos)
        throw std::runtime_error("Invalid World instance ID");
    const auto hi=std::from_chars(hex.data(),hex.data()+16,out.instance.high,16);
    const auto lo=std::from_chars(hex.data()+16,hex.data()+32,out.instance.low,16);
    if (hi.ec!=std::errc{} || lo.ec!=std::errc{} || (!out.instance.high && !out.instance.low))
        throw std::runtime_error("Invalid World instance ID");
    return out;
}

bool matchesMarkerFile(const fs::path& file,std::string_view id) {
    auto marker=readBounded(file);
    if (!marker.empty() && marker.back()=='\n') {
        marker.pop_back();
        if (!marker.empty() && marker.back()=='\r') marker.pop_back();
    }
    return marker==id;
}
bool matchesMarker(const fs::path& storage,std::string_view id) {
    return matchesMarkerFile(storage/markerName,id);
}
bool containerOptIn(const fs::path& modDirectory,std::string_view id) {
    const auto file=modDirectory/"config"/containerName;
    std::error_code error;
    const auto status=fs::symlink_status(file,error);
    if (status.type()==fs::file_type::not_found &&
        (!error || error==std::errc::no_such_file_or_directory)) return false;
    if (error || status.type()!=fs::file_type::regular || !matchesMarkerFile(file,id))
        throw std::runtime_error("Container-validation opt-in does not match configured save");
    return true;
}

bool fixtureOptIn(const fs::path& modDirectory,std::string_view id) {
    const auto file=modDirectory/"config"/fixtureName;
    std::error_code error;
    const auto status=fs::symlink_status(file,error);
    if (status.type()==fs::file_type::not_found &&
        (!error || error==std::errc::no_such_file_or_directory)) return false;
    if (error || status.type()!=fs::file_type::regular || !matchesMarkerFile(file,id))
        throw std::runtime_error("Fixture-validation opt-in does not match configured save");
    return true;
}

bool blastOptIn(const fs::path& modDirectory,std::string_view id) {
    const auto file=modDirectory/"config"/blastName;
    std::error_code error;
    const auto status=fs::symlink_status(file,error);
    if (status.type()==fs::file_type::not_found &&
        (!error || error==std::errc::no_such_file_or_directory)) return false;
    if (error || status.type()!=fs::file_type::regular || !matchesMarkerFile(file,id))
        throw std::runtime_error("Explosion-validation opt-in does not match configured save");
    return true;
}

bool fireOptIn(const fs::path& modDirectory,std::string_view id) {
    const auto file=modDirectory/"config"/fireName;
    std::error_code error;
    const auto status=fs::symlink_status(file,error);
    if (status.type()==fs::file_type::not_found &&
        (!error || error==std::errc::no_such_file_or_directory)) return false;
    if (error || status.type()!=fs::file_type::regular || !matchesMarkerFile(file,id))
        throw std::runtime_error("Fire-validation opt-in does not match configured save");
    return true;
}

bool homeOptIn(const fs::path& modDirectory,std::string_view id,const char* name=homeName) {
    const auto file=modDirectory/"config"/name;
    std::error_code error;
    const auto status=fs::symlink_status(file,error);
    if (status.type()==fs::file_type::not_found &&
        (!error || error==std::errc::no_such_file_or_directory)) return false;
    if (error || status.type()!=fs::file_type::regular || !matchesMarkerFile(file,id))
        throw std::runtime_error("Home-validation opt-in does not match configured save");
    return true;
}

bool particlePreviewOptIn(const fs::path& modDirectory,std::string_view instance) {
    const auto file=modDirectory/"config"/particlePreviewName;
    std::error_code error;
    const auto status=fs::symlink_status(file,error);
    if (status.type()==fs::file_type::not_found &&
        (!error || error==std::errc::no_such_file_or_directory)) return false;
    if (error) throw std::runtime_error("Cannot inspect particle preview opt-in");
    auto allowed=readBounded(file);
    if (!allowed.empty() && allowed.back()=='\n') {
        allowed.pop_back();
        if (!allowed.empty() && allowed.back()=='\r') allowed.pop_back();
    }
    if (allowed!=instance) throw std::runtime_error("Particle preview opt-in does not match the isolated save");
    return true;
}

struct PlotCenter {
    std::int32_t dimension, x, z;
    bool operator==(const PlotCenter&) const = default;
};
struct Reserved {
    std::int32_t dimension, x0, z0, x1, z1;
};
struct ClaimPolicy {
    std::vector<PlotCenter> centers;
    std::vector<Reserved> reserved;
    bool permits(const PlotCenter& selected) const {
        if (std::none_of(centers.begin(),centers.end(),[&](const PlotCenter& center){return center==selected;})) return false;
        return std::none_of(reserved.begin(),reserved.end(),[&](const Reserved& r) {
            return r.dimension==selected.dimension &&
                r.x0<selected.x+plotHalf && r.x1>selected.x-plotHalf &&
                r.z0<selected.z+plotHalf && r.z1>selected.z-plotHalf;
        });
    }
};

std::int32_t boundedInteger(const nlohmann::json& value) {
    if (!value.is_number_integer()) throw std::runtime_error("Expected integer coordinate");
    if (value.is_number_unsigned()) {
        const auto n=value.get<std::uint64_t>();
        if (n>static_cast<std::uint64_t>(EW_COORDINATE_LIMIT))
            throw std::runtime_error("Invalid coordinate");
        return static_cast<std::int32_t>(n);
    }
    const auto n=value.get<std::int64_t>();
    if (n < -EW_COORDINATE_LIMIT || n > EW_COORDINATE_LIMIT)
        throw std::runtime_error("Invalid coordinate");
    return static_cast<std::int32_t>(n);
}

public_terrain::Snapshot publicTerrainSettings(const fs::path& modDirectory,std::string_view instance) {
    const auto file=modDirectory/"config"/publicTerrainName;
    std::error_code error;
    const auto status=fs::symlink_status(file,error);
    if (status.type()==fs::file_type::not_found &&
        (!error || error==std::errc::no_such_file_or_directory)) return {};
    if (error || status.type()!=fs::file_type::regular)
        throw std::runtime_error("Cannot inspect isolated public terrain protection");
    constexpr std::array<std::string_view,3> keys{"schema_version","world_instance_id","protected_bounds"};
    std::array<bool,keys.size()> seen{};
    auto inspect=[&](int depth,nlohmann::json::parse_event_t event,nlohmann::json& value) {
        if (depth>3) throw std::runtime_error("Nested public terrain setting");
        if (event==nlohmann::json::parse_event_t::key) {
            const auto& key=value.get_ref<const std::string&>();
            const auto found=std::find(keys.begin(),keys.end(),key);
            if (found==keys.end() || depth!=1 || seen[static_cast<std::size_t>(found-keys.begin())])
                throw std::runtime_error("Unknown or duplicate public terrain setting");
            seen[static_cast<std::size_t>(found-keys.begin())]=true;
        }
        return true;
    };
    const auto json=nlohmann::json::parse(readBounded(file),inspect);
    if (!json.is_object() || json.size()!=keys.size() ||
        !std::all_of(seen.begin(),seen.end(),[](bool present){return present;}) ||
        !json.at("schema_version").is_number_integer() || json.at("schema_version")!=1 ||
        !json.at("world_instance_id").is_string() ||
        json.at("world_instance_id").get_ref<const std::string&>()!=instance)
        throw std::runtime_error("Public terrain protection must name the same isolated save");
    const auto& areas=json.at("protected_bounds");
    if (!areas.is_array() || areas.empty() || areas.size()>64)
        throw std::runtime_error("Expected one to sixty-four bounded public terrain areas");
    std::vector<public_terrain::Bounds> bounds;
    bounds.reserve(areas.size());
    for (const auto& row:areas) {
        if (!row.is_array() || row.size()!=5) throw std::runtime_error("Invalid public terrain bounds");
        const public_terrain::Bounds area{boundedInteger(row[0]),boundedInteger(row[1]),boundedInteger(row[2]),
            boundedInteger(row[3]),boundedInteger(row[4])};
        constexpr int maxAxis=4096;
        if (area.dimension<0 || area.dimension>2 || area.x0>=area.x1 || area.z0>=area.z1 ||
            area.x1-area.x0>maxAxis || area.z1-area.z0>maxAxis ||
            std::any_of(bounds.begin(),bounds.end(),[&](const public_terrain::Bounds& existing){return existing==area;}))
            throw std::runtime_error("Invalid size, dimension or duplicate public terrain bounds");
        bounds.push_back(area);
    }
    return std::make_shared<const public_terrain::Protection>(std::move(bounds));
}

std::optional<ClaimPolicy> claimSettings(const fs::path& modDirectory,std::string_view instance) {
    const auto file=modDirectory/"config"/claimsName;
    std::error_code error;
    const auto status=fs::symlink_status(file,error);
    if (status.type()==fs::file_type::not_found &&
        (!error || error==std::errc::no_such_file_or_directory)) return {};
    if (error) throw std::runtime_error("Cannot inspect verified claim configuration");

    // The two lists use tuples, with no object members nested inside. Reject
    // duplicate/unknown keys rather than allowing last-key-wins geometry.
    std::array<bool,3> seen{};
    bool badKeys=false;
    auto checkKeys=[&](int,nlohmann::json::parse_event_t event,nlohmann::json& value) {
        if (event==nlohmann::json::parse_event_t::key) {
            const auto& key=value.get_ref<const std::string&>();
            const auto index=key=="world_instance_id"?0u:key=="verified_centers"?1u:key=="reserved_bounds"?2u:3u;
            if (index>=seen.size() || seen[index]) badKeys=true;
            else seen[index]=true;
        }
        return true;
    };
    const auto json=nlohmann::json::parse(readBounded(file),checkKeys);
    if (badKeys || !json.is_object() || json.size()!=3 ||
        !json.contains("world_instance_id") || !json.contains("verified_centers") ||
        !json.contains("reserved_bounds") || !json["world_instance_id"].is_string() ||
        std::string_view(json["world_instance_id"].get_ref<const std::string&>())!=instance ||
        !json["verified_centers"].is_array() || json["verified_centers"].empty() ||
        json["verified_centers"].size()>64 || !json["reserved_bounds"].is_array() ||
        json["reserved_bounds"].size()>64) throw std::runtime_error("Invalid verified plot schema");

    ClaimPolicy policy;
    for (const auto& row:json["verified_centers"]) {
        if (!row.is_array() || row.size()!=3) throw std::runtime_error("Invalid plot tuple");
        const PlotCenter center{boundedInteger(row[0]),boundedInteger(row[1]),boundedInteger(row[2])};
        if (center.dimension<0 || center.x-plotHalf < -EW_COORDINATE_LIMIT ||
            center.x+plotHalf > EW_COORDINATE_LIMIT || center.z-plotHalf < -EW_COORDINATE_LIMIT ||
            center.z+plotHalf > EW_COORDINATE_LIMIT ||
            std::any_of(policy.centers.begin(),policy.centers.end(),[&](const PlotCenter& existing){return existing==center;}))
            throw std::runtime_error("Invalid or duplicate plot center");
        policy.centers.push_back(center);
    }
    for (const auto& row:json["reserved_bounds"]) {
        if (!row.is_array() || row.size()!=5) throw std::runtime_error("Invalid reserved tuple");
        const Reserved r{boundedInteger(row[0]),boundedInteger(row[1]),boundedInteger(row[2]),
                         boundedInteger(row[3]),boundedInteger(row[4])};
        if (r.dimension<0 || r.x0>=r.x1 || r.z0>=r.z1)
            throw std::runtime_error("Invalid reserved bounds");
        policy.reserved.push_back(r);
    }
    return policy;
}

struct NoticeBoard {
    int dimension;
    BlockPos position;
};

std::optional<NoticeBoard> noticeBoardSettings(const fs::path& modDirectory, std::string_view instance) {
    const auto file=modDirectory/"config"/noticeBoardName;
    std::error_code error;
    const auto status=fs::symlink_status(file,error);
    if (status.type()==fs::file_type::not_found &&
        (!error || error==std::errc::no_such_file_or_directory)) return {};
    if (error) throw std::runtime_error("Cannot inspect isolated notice board configuration");
    constexpr std::array<std::string_view,3> keys{"schema_version","world_instance_id","notice_board"};
    std::array<bool,3> seen{};
    auto inspect=[&](int depth,nlohmann::json::parse_event_t event,nlohmann::json& value) {
        if (depth>3) throw std::runtime_error("Notice board configuration is too deeply nested");
        if (event==nlohmann::json::parse_event_t::key) {
            const auto& key=value.get_ref<const std::string&>();
            const auto it=std::find(keys.begin(),keys.end(),key);
            if (it==keys.end() || depth!=1 || seen[static_cast<size_t>(it-keys.begin())])
                throw std::runtime_error("Unknown or duplicate notice board configuration key");
            seen[static_cast<size_t>(it-keys.begin())]=true;
        }
        return true;
    };
    const auto json=nlohmann::json::parse(readBounded(file),inspect);
    if (!json.is_object() || json.size()!=keys.size() ||
        !std::all_of(seen.begin(),seen.end(),[](bool present) { return present; }) ||
        !json["schema_version"].is_number_integer() || json["schema_version"]!=1 ||
        !json["world_instance_id"].is_string() ||
        std::string_view(json["world_instance_id"].get_ref<const std::string&>())!=instance)
        throw std::runtime_error("Notice board is not bound to this save marker");
    const auto& location=json["notice_board"];
    if (!location.is_array() || location.size()!=4)
        throw std::runtime_error("Invalid notice board location tuple");
    const auto dimension=boundedInteger(location[0]);
    const auto y=boundedInteger(location[2]);
    if (dimension<0 || dimension>2 || y < -2048 || y > 2047)
        throw std::runtime_error("Unsupported notice board dimension or height");
    return NoticeBoard{dimension,BlockPos{boundedInteger(location[1]),y,boundedInteger(location[3])}};
}

struct PublicLanding {
    BlockPos position;
    fs::path storage;
    std::string marker;
    bool intersects(const PlotCenter& plot) const noexcept {
        // Protect the public 3x3 destination from future first-plot claims.
        return plot.dimension==0 && plot.x-plotHalf<position.x+2 && plot.x+plotHalf>position.x-1 &&
            plot.z-plotHalf<position.z+2 && plot.z+plotHalf>position.z-1;
    }
};
std::optional<PublicLanding> landmarkSettings(const fs::path& modDirectory,const fs::path& storage,
                                               std::string_view instance,const FreeLandmark& landmark) {
    const auto file=modDirectory/"config"/landmark.config;
    std::error_code error;
    const auto status=fs::symlink_status(file,error);
    if (status.type()==fs::file_type::not_found &&
        (!error || error==std::errc::no_such_file_or_directory)) return {};
    if (error) throw std::runtime_error("Cannot inspect isolated landmark configuration");
    constexpr std::array<std::string_view,3> keys{"schema_version","world_instance_id","landing"};
    std::array<bool,keys.size()> seen{};
    auto inspect=[&](int depth,nlohmann::json::parse_event_t event,nlohmann::json& value) {
        if (depth>3) throw std::runtime_error("landmark configuration is too deeply nested");
        if (event==nlohmann::json::parse_event_t::key) {
            const auto& key=value.get_ref<const std::string&>();
            const auto it=std::find(keys.begin(),keys.end(),key);
            if (it==keys.end() || depth!=1 || seen[static_cast<std::size_t>(it-keys.begin())])
                throw std::runtime_error("Unknown or duplicate landmark configuration key");
            seen[static_cast<std::size_t>(it-keys.begin())]=true;
        }
        return true;
    };
    const auto json=nlohmann::json::parse(readBounded(file),inspect);
    if (!json.is_object() || json.size()!=keys.size() ||
        !std::all_of(seen.begin(),seen.end(),[](bool present) { return present; }) ||
        !json.at("schema_version").is_number_integer() || json.at("schema_version")!=1 ||
        !json.at("world_instance_id").is_string() ||
        json.at("world_instance_id").get_ref<const std::string&>()!=instance)
        throw std::runtime_error("Landmark is not bound to the verified save");
    const auto& tuple=json.at("landing");
    if (!tuple.is_array() || tuple.size()!=4 || boundedInteger(tuple[0])!=0)
        throw std::runtime_error("Landmark needs an exact Overworld landing tuple");
    const auto x=boundedInteger(tuple[1]),y=boundedInteger(tuple[2]),z=boundedInteger(tuple[3]);
    if (x<=-EW_COORDINATE_LIMIT || x>=EW_COORDINATE_LIMIT-1 ||
        z<=-EW_COORDINATE_LIMIT || z>=EW_COORDINATE_LIMIT-1 || y < -2048 || y > 2047)
        throw std::runtime_error("Landmark landing outside supported geometry");
    return PublicLanding{BlockPos{x,y,z},storage,std::string(instance)};
}
struct ApprovedRegion {
    int x0,z0,x1,z1; // inclusive block columns
    bool containsPlatform(int x,int z) const noexcept {
        return x>x0 && x<x1 && z>z0 && z<z1;
    }
    bool intersects(const ApprovedRegion& b) const noexcept {
        return x0<=b.x1 && x1>=b.x0 && z0<=b.z1 && z1>=b.z0;
    }
    int eligibleColumns() const noexcept {return (x1-x0-1)*(z1-z0-1);}
};
struct ApprovedRegions {
    fs::path file;
    std::string original;
    std::vector<ApprovedRegion> bounds;
};
std::optional<ApprovedRegions> approvedRegionSettings(const fs::path& modDirectory,std::string_view id,const char* name) {
    const auto file=modDirectory/"config"/name;
    std::error_code error;
    const auto status=fs::symlink_status(file,error);
    if (status.type()==fs::file_type::not_found &&
        (!error || error==std::errc::no_such_file_or_directory)) return {};
    if (error || status.type()!=fs::file_type::regular)
        throw std::runtime_error("Cannot inspect isolated region configuration");
    auto raw=readBounded(file);
    constexpr std::array<std::string_view,3> keys{"schema_version","world_instance_id","regions"};
    std::array<bool,keys.size()> seen{};
    const auto json=nlohmann::json::parse(raw,[&](int depth,nlohmann::json::parse_event_t event,nlohmann::json& token) {
        if (depth>4) throw std::runtime_error("Region configuration is too deeply nested");
        if (event==nlohmann::json::parse_event_t::key) {
            const auto& key=token.get_ref<const std::string&>();
            const auto pos=std::find(keys.begin(),keys.end(),key);
            if (depth!=1 || pos==keys.end() || seen[static_cast<std::size_t>(pos-keys.begin())])
                throw std::runtime_error("Unknown or repeated region configuration key");
            seen[static_cast<std::size_t>(pos-keys.begin())]=true;
        }
        return true;
    });
    if (!json.is_object() || json.size()!=keys.size() ||
        !std::all_of(seen.begin(),seen.end(),[](bool present) {return present;}) ||
        !json.at("schema_version").is_number_integer() || json.at("schema_version")!=1 ||
        !json.at("world_instance_id").is_string() || json.at("world_instance_id").get_ref<const std::string&>()!=id)
        throw std::runtime_error("Approved regions require the isolated save marker");
    const auto& regions=json.at("regions");
    if (!regions.is_array() || regions.empty() || regions.size()>24)
        throw std::runtime_error("Invalid approved region count");
    ApprovedRegions out{file,std::move(raw),{}};
    for (const auto& entry:regions) {
        if (!entry.is_array() || entry.size()!=4) throw std::runtime_error("Invalid approved region tuple");
        const ApprovedRegion r{boundedInteger(entry[0]),boundedInteger(entry[1]),
                        boundedInteger(entry[2]),boundedInteger(entry[3])};
        if (r.x0 < -roamLimit || r.z0 < -roamLimit || r.x1>roamLimit || r.z1>roamLimit ||
            r.x1-r.x0<3 || r.x1-r.x0>1023 || r.z1-r.z0<3 || r.z1-r.z0>1023 ||
            std::any_of(out.bounds.begin(),out.bounds.end(),[&](const ApprovedRegion& b){return b.intersects(r);}))
            throw std::runtime_error("Invalid or overlapping approved bounds");
        out.bounds.push_back(r);
    }
    return out;
}
bool inRoamAnnulus(int x,int z,int anchorX,int anchorZ) noexcept {
    if (anchorX < -roamLimit || anchorX>roamLimit || anchorZ < -roamLimit || anchorZ>roamLimit ||
        x < -roamLimit || x>roamLimit || z < -roamLimit || z>roamLimit) return false;
    const auto dx=static_cast<int64_t>(x)-anchorX,dz=static_cast<int64_t>(z)-anchorZ;
    const auto d=dx*dx+dz*dz;
    return d>=250000 && d<=36000000;
}
bool sameTravelSession(const WorldTravelSession& left,const WorldTravelSession& right) noexcept {
    return left.generation && left.generation==right.generation &&
        left.id.low==right.id.low && left.id.high==right.id.high;
}
bool readyForFreeTravel(const Player& player) {
    if (player.isSimulated() || !player.isPlayerInitialized() || player.isLoading() ||
        !player.isInWorld() || !player.isAlive() || player.isDead() ||
        !player.isOnGround() || player.isSleeping() || player.getVehicle() ||
        player.hasPassenger() || player.isSwimming() || player.isGliding() ||
        player.isCrawling() || player.isSneaking() ||
        static_cast<int>(player.getDimensionId())!=0) return false;
    const auto mode=player.getPlayerGameType();
    if (mode!=GameType::Survival && mode!=GameType::Adventure) return false;
    const auto& box=player.getAABB();
    const auto x=box.max.x-box.min.x, y=box.max.y-box.min.y, z=box.max.z-box.min.z;
    return x>0 && x<=1.0f && y>0 && y<=1.95f && z>0 && z<=1.0f;
}
bool atFreeTravelLanding(const Player& player,const Vec3& requested) {
    if (static_cast<int>(player.getDimensionId())!=0) return false;
    const auto feet=player.getFeetPos();
    return std::isfinite(feet.x) && std::isfinite(feet.y) && std::isfinite(feet.z) &&
        std::abs(feet.x-requested.x)<=0.08f && std::abs(feet.y-requested.y)<=0.08f &&
        std::abs(feet.z-requested.z)<=0.08f;
}

const EwNativeApi* findPolicy(eternal::host::Host& host,std::uint64_t* generation=nullptr) noexcept {
    const EmServiceRequest request{sizeof(EmServiceRequest),EM_STRUCT_VERSION,
        {EW_NATIVE_SERVICE,sizeof(EW_NATIVE_SERVICE)-1,0},EW_NATIVE_MAJOR,EW_NATIVE_MINOR,0,0};
    EmServiceReference reference{sizeof(EmServiceReference),EM_STRUCT_VERSION};
    if (host.queryService(request,reference)!=EM_OK || !reference.table ||
        reference.table_size<sizeof(EwNativeApi)) return nullptr;
    const auto* api=static_cast<const EwNativeApi*>(reference.table);
    if (api->struct_size<sizeof(*api) || api->struct_size>reference.table_size ||
        api->struct_version!=EW_NATIVE_STRUCT_VERSION || api->api_major!=EW_NATIVE_MAJOR ||
        !api->check) return nullptr;
    if (generation) *generation=reference.generation;
    return api;
}
} // namespace

struct WorldValidation::State {
    eternal::host::Host& host;
    eternal::host::LogSink log;
    ResolveActor actor;
    IssueRequest issue;
    TravelValidation travel;
    WorldDuelValidation duel;
    WorldExplosionValidation explosions;
    WorldFireValidation fire;
    WorldAutomationValidation automation;
    MaintenanceAdmission maintenance;
    WorldDeathValidation deathLog;
    WorldRemainsValidation remains;
    WorldCleanupPreview cleanupPreview;
    WorldServiceNpc serviceNpc;
    std::atomic_bool active{false};
    // Only written/read on Host's game thread. disable() merely revokes active;
    // the final LL stop callback can run before the server thread exits.
    Level* level{};
    std::string rawStorage;
    fs::path remoteLandmarkFile;
    struct RemoteQuote {
        WorldTravelSession who{};
        EcId128 world{},id{};
        std::uint64_t coreEpoch{},worldProvider{};
        eternal::sdk::RemoteLandmarkRule rule;
        std::chrono::steady_clock::time_point expires{};
    };
    std::array<RemoteQuote,64> remoteQuotes{};
    fs::path acquisitionStorage,acquisitionOptIn,consignmentExpiryOptIn;
    fs::path fenghuaOptIn;
    std::string acquisitionInstance;

    EcId128 instance{};
    std::optional<ClaimPolicy> claims;
    public_terrain::Snapshot publicTerrain;
    bool claimCommandRegistered{}, expansionCommandRegistered{};
    std::optional<ApprovedRegions> expansionBounds;
    fs::path expansionConfigRoot,expansionStorage,expansionPaidOptIn;
    std::string expansionMarker;
    ReadLandWallet readExpansionWallet;
    std::chrono::steady_clock::time_point nextExpansionReview{};
    std::array<std::optional<PublicLanding>,freeLandmarks.size()> landings{};
    std::array<bool,freeLandmarks.size()> landmarkRegistered{};
    bool homeMarkEnabled{}, homeMarkRegistered{}, primaryHomeRegistered{};
    struct VerifiedSave { fs::path storage; std::string marker; };
    std::optional<VerifiedSave> primaryHomeSave, publicHomeSave;
    fs::path publicHomeOptIn,ordinaryHomeOptIn;
    std::optional<VerifiedSave> ordinaryHomeSave,deathReturnSave;
    fs::path deathLogOptIn,deathReturnOptIn,deathFareOptIn;
    bool deathReturnCommandRegistered{};
    std::optional<ApprovedRegions> roam;
    std::optional<VerifiedSave> travelJournalSave;
    fs::path paidPairOptIn;
    PairAuthenticate pairAuthenticate;
    std::chrono::steady_clock::time_point nextRoamDraw{};
    bool publicHomeRegistered{};
    bool containerProtection{}, fixtureProtection{};
    struct ProtectionHint { EcPlayerId player{}; std::chrono::steady_clock::time_point after{}; };
    std::array<ProtectionHint,64> recentProtectionHints{};
    ll::event::ListenerPtr destroy;
    ll::event::ListenerPtr place;
    std::optional<NoticeBoard> noticeBoard;
    ll::event::ListenerPtr noticeInteract;
    struct RecentSessionAction {
        WorldTravelSession session{};
        std::chrono::steady_clock::time_point until{};
    };
    std::array<RecentSessionAction,64> recentNotices{}, recentFreeTravel{}, recentPublicHomes{}, recentDeathChecks{}, recentRoamDraws{};
    personal_particle::Preview particlePreview;
    presentation::RuntimeMotd runtimeMotd;
    fs::path motdOptIn, motdMarker;
    std::string motdInstance;
    bool particlePreviewCommandRegistered{};
    ll::event::ListenerPtr use;

    State(eternal::host::Host& host_,eternal::host::LogSink log_,ResolveActor actor_,IssueRequest issue_,
          OpenNpcPanel openNpcBank,OpenNpcPanel openNpcInn,OpenNpcPanel openNpcCommissions,
          OpenNpcPanel openNpcMarket,OpenNpcPanel openNpcStalls,
          OpenNpcPanel openNpcReputation,OpenNpcPanel openNpcFenghua)
        : host(host_),log(std::move(log_)),actor(std::move(actor_)),issue(std::move(issue_)),
          travel(host,log,actor,issue),duel(host,actor),explosions(host),
          serviceNpc(host,actor,std::move(openNpcBank),std::move(openNpcInn),std::move(openNpcCommissions),
                     std::move(openNpcMarket),std::move(openNpcStalls),std::move(openNpcReputation),std::move(openNpcFenghua)),
          runtimeMotd(host,log) {}

    bool isBoundSave(Player& player) const {
        auto& resolved=player.getLevel();
        return &resolved==level && resolved.getLevelStorage().getFullPath().value==rawStorage;
    }

    void markPrivateHome(CommandOrigin const& origin,CommandOutput& output,const HomeMarkArgs& args) {
        try {
            if (!active.load(std::memory_order_acquire) || !host.onBoundThread() ||
                !homeMarkEnabled || (!instance.low && !instance.high) ||
                origin.getOriginType()!=CommandOriginType::Player) {
                output.error("私有居所标记入口尚未开放。");
                return;
            }
            const std::string_view slotText(args.slot.mText);
            if (slotText.size()!=1 || slotText.front()<'1' || slotText.front()>'4') {
                output.error("用法：/ecore home-mark <1–4>。");
                return;
            }
            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch) { output.error("暂无法核验居所位置。"); return; }
            auto* entity=origin.getEntity();
            if (!entity || !entity->isPlayer()) { output.error("请从已认证的玩家会话标记居所。"); return; }
            auto& player=static_cast<Player&>(*entity);
            if (!isBoundSave(player) || !player.isInWorld() || !player.isAlive() ||
                (player.getPlayerGameType()!=GameType::Survival &&
                 player.getPlayerGameType()!=GameType::Adventure)) {
                output.error("请在获准的隔离存档内以生存或冒险模式标记。");
                return;
            }
            const auto live=actor(player);
            const auto* api=findPolicy(host);
            if (!live || !api || !api->observe) { output.error("居所服务暂不可用。"); return; }
            const auto verified=inspectPrivateHome(player);
            if (!verified) {
                output.error("此处不能标记：请在主世界站稳，确保三格见方的平台与头顶通畅。");
                return;
            }
            const auto id=issue();
            if (!id.high && !id.low) { output.error("居所请求未能生成。"); return; }
            EwObservation event{};
            event.struct_size=sizeof(event);
            event.struct_version=EW_NATIVE_STRUCT_VERSION;
            event.operation=EW_OBS_SET_HOME;
            event.flags=EW_SAFE_GROUND;
            event.actor=live->id;
            event.event_id=id;
            event.position={instance,static_cast<int>(player.getDimensionId()),verified->x,verified->y,verified->z};
            event.home_slot=static_cast<std::uint32_t>(slotText.front()-'0');
            event.unix_ms=std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            // World checks this trusted center against the live land policy
            // before it stores/overwrites the caller's own private slot.
            const auto result=api->observe(&event);
            if (result==EC_OK) output.success("已保存为你的私有居所。没有传送或扣费。");
            else if (result==EC_DENIED) output.error("你没有在此处标记居所的权限。");
            else output.error("居所尚未确认保存。");
        } catch (...) { output.error("居所尚未确认保存。"); }
    }

    void configureHome(const fs::path& modDirectory,std::string_view id,const std::weak_ptr<State>& access) {
        try {
            homeMarkEnabled=homeOptIn(modDirectory,id);
            if (!homeMarkEnabled || homeMarkRegistered) return;
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","江湖核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload<HomeMarkArgs>().text("home-mark").required("slot")
                .execute([access](CommandOrigin const& origin,CommandOutput& output,const HomeMarkArgs& args) {
                    if (auto owner=access.lock()) owner->markPrivateHome(origin,output,args);
                    else output.error("居所服务暂不可用。");
                });
            homeMarkRegistered=true;
        } catch (...) {
            homeMarkEnabled=false;
            log(EM_LOG_WARNING,"Isolated World home-mark inactive: configuration or command unavailable");
        }
    }

    bool hasVerifiedTravelSave(Player& player,const fs::path& storage,std::string_view marker) const {
        auto current=ll::service::getLevel();
        return current && &*current==level && isBoundSave(player) &&
            fs::equivalent(storage,fs::canonical(fs::u8path(rawStorage))) &&
            matchesMarker(storage,marker);
    }

    RecentSessionAction* freeTravelSlot(const WorldTravelSession& who) noexcept {
        const auto now=std::chrono::steady_clock::now();
        auto free=std::min_element(recentFreeTravel.begin(),recentFreeTravel.end(),
            [](const RecentSessionAction& a,const RecentSessionAction& b) { return a.until<b.until; });
        if (free->until>now ||
            std::any_of(recentFreeTravel.begin(),recentFreeTravel.end(),[&](const RecentSessionAction& entry) {
                return entry.until>now && sameTravelSession(entry.session,who);
            })) return nullptr;
        return &*free;
    }

    bool performFreeMove(Player& player,const Vec3& point,const WorldTravelSession& who,
                         RecentSessionAction& slot,bool& attempted) {
        auto* original=&player;
        const auto dimension=player.getDimensionId();
        slot={who,std::chrono::steady_clock::now()+freeTravelRepeatWindow};
        attempted=true;
        player.teleport(point,dimension);
        // The pinned teleport API returns void. Observe arrival in the live
        // Level without dereferencing a pre-call Player that may be replaced.
        bool observed=false;
        if (auto live=ll::service::getLevel();
            active.load(std::memory_order_acquire) && live && &*live==level &&
            live->getLevelStorage().getFullPath().value==rawStorage) {
            live->forEachPlayer([&](Player& candidate) {
                if (&candidate!=original) return true;
                const auto after=actor(candidate);
                observed=after && sameTravelSession(who,*after) && isBoundSave(candidate) &&
                    candidate.isInWorld() && candidate.isAlive() && atFreeTravelLanding(candidate,point);
                return false;
            });
        }
        if (observed) travel.onConfirmedMove(who);
        return observed;
    }

    static Vec3 centered(const BlockPos& base) noexcept {
        return Vec3{static_cast<float>(base.x)+0.5f,static_cast<float>(base.y),
                    static_cast<float>(base.z)+0.5f};
    }

    std::optional<EwPrimaryHomeLocation> primaryHome(const WorldTravelSession& who,
                                                      std::uint64_t& generation) {
        const EmServiceRequest request{sizeof(request),EM_STRUCT_VERSION,
            {EW_HOME_INSPECTION_SERVICE,sizeof(EW_HOME_INSPECTION_SERVICE)-1,0},
            EW_HOME_INSPECTION_MAJOR,EW_HOME_INSPECTION_PRIMARY_MINOR,0,0};
        EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
        if (host.queryService(request,ref)!=EM_OK || !ref.table || !ref.generation ||
            ref.api_minor<EW_HOME_INSPECTION_PRIMARY_MINOR || ref.table_size<sizeof(EwHomeInspectionApiV11)) return {};
        const auto* api=static_cast<const EwHomeInspectionApiV11*>(ref.table);
        if (api->base.struct_size<sizeof(*api) || api->base.struct_size>ref.table_size ||
            api->base.struct_version!=EW_HOME_INSPECTION_VERSION ||
            api->base.api_major!=EW_HOME_INSPECTION_MAJOR ||
            api->base.api_minor<EW_HOME_INSPECTION_PRIMARY_MINOR || !api->resolve_primary) return {};
        const EwPrimaryHomeQuery query{sizeof(query),EW_HOME_INSPECTION_VERSION,who.id,instance,0};
        EwPrimaryHomeLocation result{sizeof(result),EW_HOME_INSPECTION_VERSION,{}, {},0,0};
        if (api->resolve_primary(&query,&result)!=EC_OK || result.struct_size!=sizeof(result) ||
            result.struct_version!=EW_HOME_INSPECTION_VERSION || result.reserved ||
            result.slot<1 || result.slot>4 || (!result.revision.low && !result.revision.high) ||
            result.candidate.world_instance.low!=instance.low ||
            result.candidate.world_instance.high!=instance.high || result.candidate.dimension!=0) return {};
        generation=ref.generation;
        return result;
    }

    void goToPrimaryHome(CommandOrigin const& origin,CommandOutput& output) {
        bool attempted=false;
        try {
            if (!active.load(std::memory_order_acquire) || !host.onBoundThread() || !homeMarkEnabled ||
                !primaryHomeSave || (!instance.high && !instance.low) ||
                origin.getOriginType()!=CommandOriginType::Player) {
                output.error("此处未开放免费返回主居所。");
                return;
            }
            auto dispatch=host.guardTrustedDispatch();
            auto* entity=origin.getEntity();
            if (!dispatch || !entity || !entity->isPlayer()) {
                output.error("请从当前已认证的玩家会话返回主居所。");
                return;
            }
            auto& player=*static_cast<Player*>(entity);
            const auto ready=[&] {
                return active.load(std::memory_order_acquire) && readyForFreeTravel(player) &&
                    origin.getSourceId()==player.getNetworkIdentifier() &&
                    origin.getSourceSubId()==player.getClientSubId() &&
                    hasVerifiedTravelSave(player,primaryHomeSave->storage,primaryHomeSave->marker);
            };
            if (!ready()) {
                output.error("请在已核验的主世界以生存或冒险模式站稳后返回主居所。");
                return;
            }
            const auto who=actor(player);
            if (!who || !who->generation) {
                output.error("请从当前已认证的玩家会话返回主居所。");
                return;
            }
            auto* free=freeTravelSlot(*who);
            if (!free) {output.error("传送操作过于频繁，请稍后再试。"); return;}
            std::uint64_t provider{};
            const auto first=primaryHome(*who,provider);
            if (!first) {
                output.error("当前无法核验你的私有主居所。可在 /ecore homes 查看或设置。");
                return;
            }
            const auto& pos=first->candidate;
            const BlockPos base{pos.x,pos.y,pos.z};
            if (!inspectPrivateHomeLanding(player,pos.dimension,base)) {
                output.error("主居所落点未加载或不安全，没有发出传送。");
                return;
            }
            const auto fresh=actor(player);
            std::uint64_t freshProvider{};
            const auto again=fresh && sameTravelSession(*who,*fresh) ? primaryHome(*fresh,freshProvider) :
                std::optional<EwPrimaryHomeLocation>{};
            if (!again || !freshProvider || freshProvider!=provider || again->slot!=first->slot ||
                again->revision.low!=first->revision.low || again->revision.high!=first->revision.high ||
                again->candidate.x!=pos.x || again->candidate.y!=pos.y || again->candidate.z!=pos.z ||
                !ready() || !inspectPrivateHomeLanding(player,pos.dimension,base)) {
                output.error("主居所核验已失效，没有发出传送。");
                return;
            }
            const auto point=centered(base);
            if (atFreeTravelLanding(player,point)) {
                output.success("你已在主居所。");
                return;
            }
            if (performFreeMove(player,point,*fresh,*free,attempted)) output.success("已免费返回主居所。");
            else output.error("已请求返回主居所，但无法确认抵达；不会重试或扣费。");
        } catch (...) {
            output.error(attempted ? "已请求返回主居所，但无法确认抵达；不会重试或扣费。" :
                                     "主居所核验暂不可用，没有发出传送。");
        }
    }

    const EwHomeInspectionApiV12* publicHomeApi() noexcept {
        const EmServiceRequest request{sizeof(request),EM_STRUCT_VERSION,
            {EW_HOME_INSPECTION_SERVICE,sizeof(EW_HOME_INSPECTION_SERVICE)-1,0},
            EW_HOME_INSPECTION_MAJOR,EW_HOME_INSPECTION_PUBLIC_MINOR,0,0};
        EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
        if (host.queryService(request,ref)!=EM_OK || !ref.table || !ref.generation ||
            ref.api_minor<EW_HOME_INSPECTION_PUBLIC_MINOR || ref.table_size<sizeof(EwHomeInspectionApiV12)) return nullptr;
        const auto* api=static_cast<const EwHomeInspectionApiV12*>(ref.table);
        const auto& base=api->base.base;
        if (base.struct_size<sizeof(*api) || base.struct_size>ref.table_size ||
            base.struct_version!=EW_HOME_INSPECTION_VERSION || base.api_major!=EW_HOME_INSPECTION_MAJOR ||
            base.api_minor<EW_HOME_INSPECTION_PUBLIC_MINOR || !api->list_public) return nullptr;
        return api;
    }

    bool publicHomesAllowed(Player& player) {
        return active.load(std::memory_order_acquire) && host.onBoundThread() &&
            publicHomeSave && homeMarkEnabled && !player.isSimulated() && player.isPlayerInitialized() &&
            player.isInWorld() && player.isAlive() &&
            hasVerifiedTravelSave(player,publicHomeSave->storage,publicHomeSave->marker) &&
            fs::symlink_status(publicHomeOptIn).type()==fs::file_type::regular &&
            matchesMarkerFile(publicHomeOptIn,publicHomeSave->marker);
    }

    void viewPublicHomes(CommandOrigin const& origin,CommandOutput& output,const HomeVisitArgs& args) {
        constexpr std::string_view unavailable="未找到可查询的公开居所。";
        try {
            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch || origin.getOriginType()!=CommandOriginType::Player || !publicHomeSave) {
                output.error(unavailable); return;
            }
            auto* entity=origin.getEntity();
            if (!entity || !entity->isPlayer()) {output.error(unavailable); return;}
            auto& viewer=*static_cast<Player*>(entity);
            if (!(origin.getSourceId()==viewer.getNetworkIdentifier()) ||
                origin.getSourceSubId()!=viewer.getClientSubId() || !publicHomesAllowed(viewer)) {
                output.error(unavailable); return;
            }
            const auto subject=actor(viewer);
            const std::string_view name(args.name.mText);
            if (!subject || !subject->generation || name.empty() || name.size()>96 ||
                name.front()==' ' || name.back()==' ' ||
                std::any_of(name.begin(),name.end(),[](unsigned char c){return c<32 || c==127;})) {
                output.error(unavailable); return;
            }
            const auto now=std::chrono::steady_clock::now();
            auto free=std::min_element(recentPublicHomes.begin(),recentPublicHomes.end(),
                [](const RecentSessionAction& a,const RecentSessionAction& b){return a.until<b.until;});
            if (free->until>now ||
                std::any_of(recentPublicHomes.begin(),recentPublicHomes.end(),[&](const auto& seen) {
                    return seen.until>now && sameTravelSession(seen.session,*subject);
                })) {output.error("查询过于频繁，请稍后再试。"); return;}
            *free={*subject,now+std::chrono::seconds(2)};
            std::optional<WorldTravelSession> publisher;
            bool ambiguous=false;
            viewer.getLevel().forEachPlayer([&](Player& candidate) {
                if (candidate.isSimulated() || !candidate.isPlayerInitialized() || !candidate.isInWorld() ||
                    !candidate.isAlive() || !isBoundSave(candidate) || candidate.getRealName()!=name) return true;
                const auto session=actor(candidate);
                if (!session || !session->generation) return true;
                if (publisher) {ambiguous=true; return false;}
                publisher=session;
                return true;
            });
            const auto* api=publicHomeApi();
            const auto still=actor(viewer);
            if (!api || !publisher || ambiguous || !still || !sameTravelSession(*still,*subject) ||
                !publicHomesAllowed(viewer)) {output.error(unavailable); return;}
            const EwPublicHomeQuery query{sizeof(query),EW_HOME_INSPECTION_VERSION,subject->id,publisher->id,instance,0};
            EwPublicHomeList result{sizeof(result),EW_HOME_INSPECTION_VERSION,0,0,{}};
            if (api->list_public(&query,&result)!=EC_OK || result.struct_size!=sizeof(result) ||
                result.struct_version!=EW_HOME_INSPECTION_VERSION || result.reserved ||
                !result.count || result.count>4) {output.error(unavailable); return;}
            std::string message="公开居所（仅路线坐标，无传送或权限变更）";
            unsigned last{};
            for (unsigned i=0;i<result.count;++i) {
                const auto& row=result.rows[i];
                const auto& p=row.location;
                if (row.reserved || row.slot<=last || row.slot>4 || p.dimension!=0 ||
                    p.world_instance.low!=instance.low || p.world_instance.high!=instance.high ||
                    p.x<=-EW_COORDINATE_LIMIT || p.x>=EW_COORDINATE_LIMIT-1 ||
                    p.z<=-EW_COORDINATE_LIMIT || p.z>=EW_COORDINATE_LIMIT-1 ||
                    p.y < -2048 || p.y>=2048) {output.error(unavailable); return;}
                last=row.slot;
                message+=" ｜ "+std::to_string(row.slot)+" 号：主世界 ("+std::to_string(p.x)+", "+
                    std::to_string(p.y)+", "+std::to_string(p.z)+")";
            }
            output.success(message);
        } catch (...) {output.error(unavailable);}
    }

    void configurePublicHome(const fs::path& modDirectory,const fs::path& storage,std::string_view id,
                             const std::weak_ptr<State>& access) {
        try {
            if (!homeMarkEnabled || !homeOptIn(modDirectory,id,publicHomeName)) return;
            if (!publicHomeRegistered) {
                ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                    "ecore","江湖核心：身份与权限诊断",CommandPermissionLevel::Any)
                    .overload<HomeVisitArgs>().text("visit-home").required("name")
                    .execute([access](CommandOrigin const& origin,CommandOutput& output,const HomeVisitArgs& args) {
                        if (auto owner=access.lock()) owner->viewPublicHomes(origin,output,args);
                        else output.error("未找到可查询的公开居所。");
                    });
                publicHomeRegistered=true;
            }
            publicHomeOptIn=modDirectory/"config"/publicHomeName;
            publicHomeSave=VerifiedSave{storage,std::string(id)};
        } catch (...) {
            log(EM_LOG_WARNING,"Isolated public home inactive: identifier or command unavailable");
        }
    }

    static bool presentId(EcId128 id) noexcept {return id.low || id.high;}
    static bool equalId(EcId128 a,EcId128 b) noexcept {return a.low==b.low && a.high==b.high;}
    static std::string orderText(EcId128 order) {
        constexpr char digits[]="0123456789abcdef";
        std::string out(32,'0');
        for (int i=0;i<16;++i) {
            out[i]=digits[(order.high>>(60-4*i))&15];
            out[i+16]=digits[(order.low>>(60-4*i))&15];
        }
        return out;
    }
    const EcWorldHomeHoldApi* homeWallet() noexcept {
        const EmServiceRequest req{sizeof(req),EM_STRUCT_VERSION,
            {EC_WORLD_HOME_HOLD_SERVICE,sizeof(EC_WORLD_HOME_HOLD_SERVICE)-1,0},
            EC_WORLD_HOME_HOLD_MAJOR,EC_WORLD_HOME_HOLD_MINOR,0,0};
        EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
        if (host.queryService(req,ref)!=EM_OK || !ref.table || !ref.generation ||
            ref.table_size<sizeof(EcWorldHomeHoldApi)) return nullptr;
        const auto* api=static_cast<const EcWorldHomeHoldApi*>(ref.table);
        if (api->struct_size<sizeof(*api) || api->struct_size>ref.table_size ||
            api->struct_version!=EC_WORLD_HOME_HOLD_VERSION ||
            api->api_major!=EC_WORLD_HOME_HOLD_MAJOR || api->api_minor<EC_WORLD_HOME_HOLD_MINOR ||
            !api->apply || !api->lookup) return nullptr;
        return api;
    }
    const EwHomeInspectionApiV13* ordinaryHomeApi(std::uint64_t* generation=nullptr) noexcept {
        const EmServiceRequest req{sizeof(req),EM_STRUCT_VERSION,
            {EW_HOME_INSPECTION_SERVICE,sizeof(EW_HOME_INSPECTION_SERVICE)-1,0},
            EW_HOME_INSPECTION_MAJOR,EW_HOME_INSPECTION_ORDINARY_MINOR,0,0};
        EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
        if (host.queryService(req,ref)!=EM_OK || !ref.table || !ref.generation ||
            ref.table_size<sizeof(EwHomeInspectionApiV13)) return nullptr;
        const auto* api=static_cast<const EwHomeInspectionApiV13*>(ref.table);
        const auto& base=api->base.base.base;
        if (base.struct_size<sizeof(*api) || base.struct_size>ref.table_size ||
            base.struct_version!=EW_HOME_INSPECTION_VERSION || base.api_major!=EW_HOME_INSPECTION_MAJOR ||
            base.api_minor<EW_HOME_INSPECTION_ORDINARY_MINOR || !api->resolve_ordinary) return nullptr;
        if (generation) *generation=ref.generation;
        return api;
    }
    bool ordinaryGate(Player& player) {
        return active.load(std::memory_order_acquire) && host.onBoundThread() && homeMarkEnabled &&
            ordinaryHomeSave && !player.isSimulated() && player.isPlayerInitialized() && player.isInWorld() &&
            hasVerifiedTravelSave(player,ordinaryHomeSave->storage,ordinaryHomeSave->marker) &&
            fs::symlink_status(ordinaryHomeOptIn).type()==fs::file_type::regular &&
            matchesMarkerFile(ordinaryHomeOptIn,ordinaryHomeSave->marker);
    }
    struct OrdinaryLanding { EwBlock at; std::uint64_t generation; };
    std::optional<OrdinaryLanding> ordinaryLanding(Player& player,const WorldTravelSession& who,
                                                   uint32_t slot,EcRequestId revision) {
        if (!ordinaryGate(player) || !readyForFreeTravel(player) || slot<1 || slot>4 || !presentId(revision)) return {};
        const auto current=actor(player);
        if (!current || !sameTravelSession(who,*current)) return {};
        std::uint64_t generation{};
        const auto* api=ordinaryHomeApi(&generation);
        const EwPrivateHomeQuery q{sizeof(q),EW_HOME_INSPECTION_VERSION,who.id,instance,revision,slot,0};
        EwPrivateHomeLocation out{sizeof(out),EW_HOME_INSPECTION_VERSION,{},0};
        if (!api || api->resolve_ordinary(&q,&out)!=EC_OK || out.struct_size!=sizeof(out) ||
            out.struct_version!=EW_HOME_INSPECTION_VERSION || out.reserved ||
            !equalId(out.candidate.world_instance,instance) || out.candidate.dimension!=0 ||
            !inspectPrivateHomeLanding(player,0,BlockPos{out.candidate.x,out.candidate.y,out.candidate.z})) return {};
        return OrdinaryLanding{out.candidate,generation};
    }
    static bool sameLanding(const OrdinaryLanding& a,const OrdinaryLanding& b) noexcept {
        return a.generation==b.generation && equalId(a.at.world_instance,b.at.world_instance) &&
            a.at.dimension==b.at.dimension && a.at.x==b.at.x && a.at.y==b.at.y && a.at.z==b.at.z;
    }
    static bool sameHomeReceipt(const EcWorldHomeHoldRequest& q,const EcWorldHomeHoldResult& r) noexcept {
        if (r.struct_size!=sizeof(r) || r.struct_version!=EC_WORLD_HOME_HOLD_VERSION ||
            !equalId(r.player_id,q.player_id) || !equalId(r.world_instance,q.world_instance) ||
            !equalId(r.order_id,q.order_id) || !equalId(r.home_revision,q.home_revision) ||
            !presentId(r.hold_receipt) || !r.opened_at_unix_ms || r.changed_at_unix_ms<r.opened_at_unix_ms ||
            (r.flags&~EC_WORLD_HOME_FRESH_ATTEMPT)) return false;
        switch (r.state) {
        case EC_WORLD_HOME_HELD:return !r.flags && r.held_minor==500 && !r.captured_minor &&
            !presentId(r.release_receipt) && !presentId(r.attempt_id) && !presentId(r.arrival_observation);
        case EC_WORLD_HOME_BEGUN:return r.held_minor==500 && !r.captured_minor &&
            !presentId(r.release_receipt) && presentId(r.attempt_id) && !presentId(r.arrival_observation);
        case EC_WORLD_HOME_CAPTURED:return !r.flags && !r.held_minor && r.captured_minor==500 &&
            !presentId(r.release_receipt) && presentId(r.attempt_id) && presentId(r.arrival_observation);
        case EC_WORLD_HOME_RELEASED:return !r.flags && !r.held_minor && !r.captured_minor &&
            presentId(r.release_receipt) && !presentId(r.attempt_id) && !presentId(r.arrival_observation);
        default:return false;
        }
    }
    EcWorldHomeHoldRequest homeOrder(const EcNativePlayerIdentity& identity,const WorldTravelSession& who,
                                    EcId128 order,uint32_t slot,EcRequestId revision,const EwBlock& at) const noexcept {
        EcWorldHomeHoldRequest q{};
        q.struct_size=sizeof(q);q.struct_version=EC_WORLD_HOME_HOLD_VERSION;
        q.player=identity;q.session_generation=who.generation;q.player_id=who.id;q.world_instance=instance;
        q.order_id=order;q.home_revision=revision;q.slot=slot;q.dimension=at.dimension;q.x=at.x;q.y=at.y;q.z=at.z;
        return q;
    }
    void notifyTravelSession(const WorldTravelSession& who,std::string_view message) noexcept {
        try {
            if (auto live=ll::service::getLevel();
                active.load(std::memory_order_acquire) && live && &*live==level) {
                live->forEachPlayer([&](Player& current) {
                    if (!isBoundSave(current) || !current.isInWorld()) return true;
                    const auto session=actor(current);
                    if (!session || !sameTravelSession(who,*session)) return true;
                    current.sendMessage(message);
                    return false;
                });
            }
        } catch (...) {}
    }

    void goToOrdinaryHome(Player& player,uint32_t slot,EcRequestId revision,const EcNativePlayerIdentity& identity,
                          const EcNativeIngressApi& ingress) noexcept {
        std::optional<WorldTravelSession> who;
        EcId128 order{};
        bool observed=false;
        try {
            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch || !ordinaryGate(player)) {player.sendMessage("普通居所交通暂未开放。");return;}
            who=actor(player);
            if (!who || !who->generation) return;
            const auto* wallet=homeWallet();
            auto* free=freeTravelSlot(*who);
            const auto a=ordinaryLanding(player,*who,slot,revision);
            const auto b=ordinaryLanding(player,*who,slot,revision);
            if (!wallet || !free || !a || !b || !sameLanding(*a,*b)) {
                notifyTravelSession(*who,"未通过私有非主居所复核，或仍在传送冷却。没有扣费。");return;
            }
            const BlockPos base{a->at.x,a->at.y,a->at.z};
            const auto point=centered(base);
            if (atFreeTravelLanding(player,point)) {
                notifyTravelSession(*who,"你已在该居所，不扣费。");return;
            }
            order=issue();
            if (!presentId(order)) {notifyTravelSession(*who,"未能创建原单，没有扣费。");return;}
            const auto code=orderText(order);
            auto q=homeOrder(identity,*who,order,slot,revision,a->at);
            const auto submit=[&](uint32_t action,uint32_t proof,EcWorldHomeHoldResult& out) {
                out={};out.struct_size=sizeof(out);out.struct_version=EC_WORLD_HOME_HOLD_VERSION;
                q.action=action;q.proof_flags=proof;
                return wallet->apply(ingress.bridge_nonce,&q,&out);
            };
            EcWorldHomeHoldResult held{};
            const auto reserved=submit(EC_WORLD_HOME_HOLD,EC_WORLD_HOME_EXACT_ORDINARY,held);
            if (reserved==EC_INSUFFICIENT_COIN) {notifyTravelSession(*who,"银两不足 5 两，没有传送。");return;}
            if (reserved==EC_CONFLICT) {notifyTravelSession(*who,"当前有其他待核对居所原单，请用 /ecore home-order。");return;}
            const auto pending=[&]{notifyTravelSession(*who,"居所原单状态待核对："+code+"；使用 /ecore home-order "+code+"。不会自动重试或退款。");};
            if (reserved!=EC_OK || !sameHomeReceipt(q,held) || held.state!=EC_WORLD_HOME_HELD) {pending();return;}
            notifyTravelSession(*who,"5 两已托管，居所原单："+code);
            const auto exact=ordinaryLanding(player,*who,slot,revision);
            if (!exact || !sameLanding(*a,*exact) || atFreeTravelLanding(player,point)) {
                EcWorldHomeHoldResult released{};
                if (submit(EC_WORLD_HOME_RELEASE,0,released)==EC_OK && sameHomeReceipt(q,released) &&
                    released.state==EC_WORLD_HOME_RELEASED && equalId(released.hold_receipt,held.hold_receipt))
                    notifyTravelSession(*who,"未发出传送，原单 5 两已退回："+code);
                else pending();
                return;
            }
            EcWorldHomeHoldResult started{};
            if (submit(EC_WORLD_HOME_BEGIN,EC_WORLD_HOME_EXACT_ORDINARY,started)!=EC_OK ||
                !sameHomeReceipt(q,started) || started.state!=EC_WORLD_HOME_BEGUN ||
                started.flags!=EC_WORLD_HOME_FRESH_ATTEMPT || !equalId(started.hold_receipt,held.hold_receipt)) {pending();return;}
            const auto final=ordinaryLanding(player,*who,slot,revision);
            if (!final || !sameLanding(*a,*final) || atFreeTravelLanding(player,point)) {pending();return;}
            bool attempted=false;
            observed=performFreeMove(player,point,*who,*free,attempted);
            // No use of the pre-call Player after the engine mutation.
            if (!observed) {pending();return;}
            q.attempt_id=started.attempt_id;
            q.arrival_observation=issue();
            EcWorldHomeHoldResult captured{};
            if (!presentId(q.arrival_observation) ||
                submit(EC_WORLD_HOME_CAPTURE,EC_WORLD_HOME_EXACT_ORDINARY|EC_WORLD_HOME_OBSERVED_ARRIVAL,captured)!=EC_OK ||
                !sameHomeReceipt(q,captured) || captured.state!=EC_WORLD_HOME_CAPTURED ||
                !equalId(captured.hold_receipt,held.hold_receipt) || !equalId(captured.attempt_id,q.attempt_id) ||
                !equalId(captured.arrival_observation,q.arrival_observation)) {pending();return;}
            notifyTravelSession(*who,"已抵达本人居所，原单 5 两已结算："+code);
        } catch (...) {
            if (who && presentId(order)) notifyTravelSession(*who,std::string(observed?"已观察到抵达，原单结算待查。":"抵达或结算未确认。")+"请核对 /ecore home-order "+orderText(order)+"，不要再发起传送。");
            else if (who) notifyTravelSession(*who,"普通居所暂不可用，没有创建扣款原单。");
        }
    }

    std::string checkHomeOrder(Player& player,const EcNativePlayerIdentity& identity,const EcNativeIngressApi& ingress,
                               EcId128 order,bool release) {
        auto dispatch=host.guardTrustedDispatch();
        if (!dispatch || !ordinaryGate(player) || (release && !presentId(order))) return {};
        const auto who=actor(player);
        const auto* wallet=homeWallet();
        if (!who || !wallet) return {};
        EcWorldHomeJournalQuery q{sizeof(q),EC_WORLD_HOME_HOLD_VERSION,identity,who->generation,who->id,instance,order};
        EcWorldHomeJournalResult r{};
        r.struct_size=sizeof(r);r.struct_version=EC_WORLD_HOME_HOLD_VERSION;
        const auto status=wallet->lookup(ingress.bridge_nonce,&q,&r);
        if (status==EC_NOT_FOUND)
            return presentId(order)?"未查到本人该原单。":"当前没有待核对居所原单；可用原单号查询已办记录。";
        if (status!=EC_OK || r.struct_size!=sizeof(r) || r.struct_version!=EC_WORLD_HOME_HOLD_VERSION ||
            r.reserved || r.dimension!=0 || r.slot<1 || r.slot>4 || !presentId(r.receipt.order_id) ||
            !presentId(r.receipt.home_revision) || (presentId(order) && !equalId(order,r.receipt.order_id))) return {};
        auto exact=homeOrder(identity,*who,r.receipt.order_id,r.slot,r.receipt.home_revision,{instance,0,r.x,r.y,r.z});
        if (!sameHomeReceipt(exact,r.receipt) || r.receipt.flags) return {};
        const auto code=orderText(r.receipt.order_id);
        if (release && r.receipt.state==EC_WORLD_HOME_HELD) {
            exact.action=EC_WORLD_HOME_RELEASE;
            EcWorldHomeHoldResult out{};
            out.struct_size=sizeof(out);out.struct_version=EC_WORLD_HOME_HOLD_VERSION;
            if (wallet->apply(ingress.bridge_nonce,&exact,&out)!=EC_OK || !sameHomeReceipt(exact,out) ||
                out.state!=EC_WORLD_HOME_RELEASED || !equalId(out.hold_receipt,r.receipt.hold_receipt))
                return "退回结果待核验，请按同一原单号查询："+code;
            r.receipt=out;
        }
        switch (r.receipt.state) {
        case EC_WORLD_HOME_HELD:return "原单 "+code+"：已托管 5 两，未获准发出位移。可用 /ecore home-order release "+code+" 退回。";
        case EC_WORLD_HOME_BEGUN:return "原单 "+code+"：尝试已锁定，抵达未获账本确认。保持托管，不重发、不自动退款。";
        case EC_WORLD_HOME_CAPTURED:return "原单 "+code+"：已确认抵达并结算 5 两。";
        case EC_WORLD_HOME_RELEASED:return "原单 "+code+"：未开始传送，5 两已退回。";
        default:return {};
        }
    }

    bool deathReturnScope(Player& player) {
        if (!active.load(std::memory_order_acquire) || !host.onBoundThread() || !deathReturnSave ||
            player.isSimulated() || !player.isPlayerInitialized() || !player.isInWorld() ||
            !hasVerifiedTravelSave(player,deathReturnSave->storage,deathReturnSave->marker)) return false;
        const auto markerValid=[&](const fs::path& f) {
            return fs::symlink_status(f).type()==fs::file_type::regular &&
                matchesMarkerFile(f,deathReturnSave->marker);
        };
        return markerValid(deathLogOptIn) && markerValid(deathReturnOptIn);
    }
    bool deathReturnGate(Player& player) {return deathReturnScope(player) && readyForFreeTravel(player);}
    bool deathFareGate(Player& player) {
        return deathReturnScope(player) && !deathFareOptIn.empty() &&
            fs::symlink_status(deathFareOptIn).type()==fs::file_type::regular &&
            matchesMarkerFile(deathFareOptIn,deathReturnSave->marker);
    }

    struct DeathLanding { EwDeathReturnCandidate value; std::uint64_t generation; };
    std::optional<DeathLanding> inspectDeathLanding(Player& player,const WorldTravelSession& who,
                                                     EcRequestId expected={}) {
        if (!deathReturnGate(player)) return {};
        const auto current=actor(player);
        if (!current || !sameTravelSession(*current,who)) return {};
        const EmServiceRequest lookup{sizeof(lookup),EM_STRUCT_VERSION,
            {EW_DEATH_RETURN_SERVICE,sizeof(EW_DEATH_RETURN_SERVICE)-1,0},
            EW_DEATH_RETURN_MAJOR,EW_DEATH_RETURN_MINOR,0,0};
        EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
        if (host.queryService(lookup,ref)!=EM_OK || !ref.table || !ref.generation ||
            ref.table_size<sizeof(EwDeathReturnApi)) return {};
        const auto* api=static_cast<const EwDeathReturnApi*>(ref.table);
        if (api->struct_size<sizeof(*api) || api->struct_size>ref.table_size ||
            api->struct_version!=EW_DEATH_RETURN_VERSION || api->api_major!=EW_DEATH_RETURN_MAJOR ||
            api->api_minor<EW_DEATH_RETURN_MINOR || !api->resolve) return {};
        const EwDeathReturnQuery query{sizeof(query),EW_DEATH_RETURN_VERSION,who.id,instance,expected,0};
        EwDeathReturnCandidate candidate{};
        candidate.struct_size=sizeof(candidate);
        candidate.struct_version=EW_DEATH_RETURN_VERSION;
        if (api->resolve(&query,&candidate)!=EC_OK || candidate.struct_size!=sizeof(candidate) ||
            candidate.struct_version!=EW_DEATH_RETURN_VERSION || candidate.reserved ||
            !equalId(candidate.at.world_instance,instance) || !equalId(candidate.actor,who.id) ||
            !presentId(candidate.original_death) ||
            (presentId(expected) && !equalId(expected,candidate.original_death)) ||
            candidate.observed_at_unix_ms<=0 || candidate.at.dimension!=0 ||
            !inspectLoadedOverworldLanding(player,BlockPos{candidate.at.x,candidate.at.y,candidate.at.z}))
            return {};
        return DeathLanding{candidate,ref.generation};
    }

    const EcWorldDeathFareApi* deathWallet() noexcept {
        const EmServiceRequest req{sizeof(req),EM_STRUCT_VERSION,
            {EC_WORLD_DEATH_HOLD_SERVICE,sizeof(EC_WORLD_DEATH_HOLD_SERVICE)-1,0},
            EC_WORLD_DEATH_HOLD_MAJOR,EC_WORLD_DEATH_HOLD_MINOR,0,0};
        EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
        if (host.queryService(req,ref)!=EM_OK || !ref.table || !ref.generation ||
            ref.table_size<sizeof(EcWorldDeathFareApi)) return nullptr;
        const auto* api=static_cast<const EcWorldDeathFareApi*>(ref.table);
        if (api->struct_size<sizeof(*api) || api->struct_size>ref.table_size ||
            api->struct_version!=EC_WORLD_DEATH_HOLD_VERSION ||
            api->api_major!=EC_WORLD_DEATH_HOLD_MAJOR || api->api_minor<EC_WORLD_DEATH_HOLD_MINOR ||
            !api->apply || !api->lookup) return nullptr;
        return api;
    }

    std::optional<DeathLanding> eligibleDeathLanding(Player& player,const WorldTravelSession& who,
                                                     EcRequestId expected={}) {
        if (!deathFareGate(player)) return {};
        const auto known=deathLog.confirmedOriginal(who);
        if (!known || (presentId(expected) && !equalId(*known,expected))) return {};
        return inspectDeathLanding(player,who,*known);
    }
    static bool sameDeathLanding(const DeathLanding& a,const DeathLanding& b) noexcept {
        return a.generation==b.generation && equalId(a.value.actor,b.value.actor) &&
            equalId(a.value.original_death,b.value.original_death) &&
            a.value.observed_at_unix_ms==b.value.observed_at_unix_ms &&
            equalId(a.value.at.world_instance,b.value.at.world_instance) && a.value.at.dimension==b.value.at.dimension &&
            a.value.at.x==b.value.at.x && a.value.at.y==b.value.at.y && a.value.at.z==b.value.at.z;
    }
    static bool sameDeathFareReceipt(const EcWorldDeathFareRequest& q,const EcWorldDeathFareResult& r) noexcept {
        constexpr int64_t fare=15000;
        if (r.struct_size!=sizeof(r) || r.struct_version!=EC_WORLD_DEATH_HOLD_VERSION ||
            !equalId(r.player_id,q.player_id) || !equalId(r.world_instance,q.world_instance) ||
            !equalId(r.order_id,q.order_id) || !equalId(r.original_death,q.original_death) ||
            r.died_at_unix_ms!=q.died_at_unix_ms || r.died_at_unix_ms<=0 ||
            !presentId(r.hold_receipt) || r.opened_at_unix_ms<static_cast<uint64_t>(r.died_at_unix_ms) ||
            r.changed_at_unix_ms<r.opened_at_unix_ms || (r.flags&~EC_WORLD_DEATH_FRESH_ATTEMPT)) return false;
        switch (r.state) {
        case EC_WORLD_DEATH_HELD:return !r.flags && r.held_minor==fare && !r.captured_minor &&
            !presentId(r.release_receipt) && !presentId(r.attempt_id) && !presentId(r.arrival_observation);
        case EC_WORLD_DEATH_BEGUN:return r.held_minor==fare && !r.captured_minor &&
            !presentId(r.release_receipt) && presentId(r.attempt_id) && !presentId(r.arrival_observation);
        case EC_WORLD_DEATH_CAPTURED:return !r.flags && !r.held_minor && r.captured_minor==fare &&
            !presentId(r.release_receipt) && presentId(r.attempt_id) && presentId(r.arrival_observation);
        case EC_WORLD_DEATH_RELEASED:return !r.flags && !r.held_minor && !r.captured_minor &&
            presentId(r.release_receipt) && !presentId(r.attempt_id) && !presentId(r.arrival_observation);
        default:return false;
        }
    }
    EcWorldDeathFareRequest deathOrder(const EcNativePlayerIdentity& identity,const WorldTravelSession& who,
            EcId128 order,EcRequestId original,int64_t diedAt,const EwBlock& at) const noexcept {
        EcWorldDeathFareRequest q{};
        q.struct_size=sizeof(q);q.struct_version=EC_WORLD_DEATH_HOLD_VERSION;
        q.player=identity;q.session_generation=who.generation;q.player_id=who.id;q.world_instance=instance;
        q.order_id=order;q.original_death=original;q.died_at_unix_ms=diedAt;
        q.dimension=at.dimension;q.x=at.x;q.y=at.y;q.z=at.z;
        return q;
    }

    void goToDeathOriginal(Player& player,const DeathFareOffer& offer,const EcNativePlayerIdentity& identity,
                           const EcNativeIngressApi& ingress) noexcept {
        std::optional<WorldTravelSession> who;
        EcId128 order{};
        try {
            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch || !deathFareGate(player) || !equalId(offer.world,instance)) {
                player.sendMessage("重返故地未通过当前存档核验，没有托管费用。");return;
            }
            who=actor(player);
            if (!who || !who->generation) return;
            const auto* wallet=deathWallet();
            auto* lane=freeTravelSlot(*who);
            const auto a=eligibleDeathLanding(player,*who,offer.original);
            const auto b=eligibleDeathLanding(player,*who,offer.original);
            if (!wallet || !lane || !a || !b || !sameDeathLanding(*a,*b) ||
                a->value.observed_at_unix_ms!=offer.diedAt) {
                notifyTravelSession(*who,"无法复核本次死亡或原位置，或仍在短时传送限流。没有托管费用。");return;
            }
            const auto& pos=a->value.at;
            const auto point=centered(BlockPos{pos.x,pos.y,pos.z});
            if (atFreeTravelLanding(player,point)) {
                notifyTravelSession(*who,"你已在这次死亡的原位置，不扣费。");return;
            }
            order=issue();
            if (!presentId(order)) {notifyTravelSession(*who,"未能创建原单，没有扣费。");return;}
            const auto code=orderText(order);
            auto q=deathOrder(identity,*who,order,offer.original,offer.diedAt,pos);
            const auto submit=[&](uint32_t action,uint32_t proof,EcWorldDeathFareResult& out) {
                out={};out.struct_size=sizeof(out);out.struct_version=EC_WORLD_DEATH_HOLD_VERSION;
                q.action=action;q.proof_flags=proof;
                return wallet->apply(ingress.bridge_nonce,&q,&out);
            };
            const auto pending=[&]{notifyTravelSession(*who,"重返故地原单待核对："+code+
                "。用 /ecore death-order "+code+" 查询；不会自动重试或退款。");};
            EcWorldDeathFareResult held{};
            const auto hold=submit(EC_WORLD_DEATH_HOLD,EC_WORLD_DEATH_EXACT_DEATH,held);
            if (hold==EC_INSUFFICIENT_COIN) {notifyTravelSession(*who,"银两不足 150 两，没有传送。");return;}
            if (hold==EC_LIMIT_EXCEEDED) {
                notifyTravelSession(*who,"尚未通过 300 秒冷却或账本限额核验。没有传送。");return;
            }
            if (hold==EC_CONFLICT) {
                notifyTravelSession(*who,"可能已有该次死亡原单，或存在待核对的尝试。用 /ecore death-order 查询。");return;
            }
            if (hold!=EC_OK || !sameDeathFareReceipt(q,held) || held.state!=EC_WORLD_DEATH_HELD) {pending();return;}
            notifyTravelSession(*who,"150 两已托管，重返故地原单："+code);
            const auto recheck=eligibleDeathLanding(player,*who,offer.original);
            if (!recheck || !sameDeathLanding(*a,*recheck) || atFreeTravelLanding(player,point)) {
                EcWorldDeathFareResult released{};
                if (submit(EC_WORLD_DEATH_RELEASE,0,released)==EC_OK && sameDeathFareReceipt(q,released) &&
                    released.state==EC_WORLD_DEATH_RELEASED && equalId(released.hold_receipt,held.hold_receipt))
                    notifyTravelSession(*who,"没有发出传送，原单 150 两已退回："+code);
                else pending();
                return;
            }
            EcWorldDeathFareResult started{};
            if (submit(EC_WORLD_DEATH_BEGIN,EC_WORLD_DEATH_EXACT_DEATH,started)!=EC_OK ||
                !sameDeathFareReceipt(q,started) || started.state!=EC_WORLD_DEATH_BEGUN ||
                started.flags!=EC_WORLD_DEATH_FRESH_ATTEMPT || !equalId(started.hold_receipt,held.hold_receipt)) {
                pending();return;
            }
            const auto final=eligibleDeathLanding(player,*who,offer.original);
            if (!final || !sameDeathLanding(*a,*final) || atFreeTravelLanding(player,point)) {pending();return;}
            bool attempted=false;
            if (!performFreeMove(player,point,*who,*lane,attempted)) {pending();return;}
            // Past the engine call only the re-resolved exact live feet proof
            // is used. Do not dereference the original Player& again.
            q.attempt_id=started.attempt_id;
            q.arrival_observation=issue();
            EcWorldDeathFareResult charged{};
            if (!presentId(q.arrival_observation) ||
                submit(EC_WORLD_DEATH_CAPTURE,EC_WORLD_DEATH_EXACT_DEATH|EC_WORLD_DEATH_OBSERVED_ARRIVAL,charged)!=EC_OK ||
                !sameDeathFareReceipt(q,charged) || charged.state!=EC_WORLD_DEATH_CAPTURED ||
                !equalId(charged.hold_receipt,held.hold_receipt) || !equalId(charged.attempt_id,q.attempt_id) ||
                !equalId(charged.arrival_observation,q.arrival_observation)) {pending();return;}
            notifyTravelSession(*who,"已确认抵达原死亡位置；原单结算 150 两，300 秒冷却已开始："+code);
        } catch (...) {
            if (who && presentId(order)) notifyTravelSession(*who,"原单尚未确认。请核对 /ecore death-order "+orderText(order)+"，不要再发起传送。");
            else if (who) notifyTravelSession(*who,"重返故地未通过核验，没有创建费用原单。");
        }
    }

    std::string checkDeathOrder(Player& player,const EcNativePlayerIdentity& identity,const EcNativeIngressApi& ingress,
                                EcId128 order,bool release) {
        auto dispatch=host.guardTrustedDispatch();
        if (!dispatch || !deathFareGate(player) || (release && !presentId(order))) return {};
        const auto who=actor(player);
        const auto* wallet=deathWallet();
        if (!who || !wallet) return {};
        const EcWorldDeathFareJournalQuery q{sizeof(q),EC_WORLD_DEATH_HOLD_VERSION,identity,who->generation,who->id,instance,order};
        EcWorldDeathFareJournalResult r{};
        r.struct_size=sizeof(r);r.struct_version=EC_WORLD_DEATH_HOLD_VERSION;
        const auto status=wallet->lookup(ingress.bridge_nonce,&q,&r);
        if (status==EC_NOT_FOUND)
            return presentId(order)?"未查到本人的该次重返故地原单。":"当前没有待核对的重返故地原单；可用原单号查询已办记录。";
        if (status!=EC_OK || r.struct_size!=sizeof(r) || r.struct_version!=EC_WORLD_DEATH_HOLD_VERSION ||
            r.reserved || r.reserved2 || r.dimension!=0 ||
            !presentId(r.receipt.order_id) || !presentId(r.receipt.original_death) ||
            (presentId(order) && !equalId(order,r.receipt.order_id))) return {};
        auto exact=deathOrder(identity,*who,r.receipt.order_id,r.receipt.original_death,r.receipt.died_at_unix_ms,
                              {instance,0,r.x,r.y,r.z});
        if (!sameDeathFareReceipt(exact,r.receipt) || r.receipt.flags) return {};
        const auto code=orderText(r.receipt.order_id);
        if (release && r.receipt.state==EC_WORLD_DEATH_HELD) {
            exact.action=EC_WORLD_DEATH_RELEASE;
            EcWorldDeathFareResult out{};
            out.struct_size=sizeof(out);out.struct_version=EC_WORLD_DEATH_HOLD_VERSION;
            if(wallet->apply(ingress.bridge_nonce,&exact,&out)!=EC_OK||!sameDeathFareReceipt(exact,out)||
               out.state!=EC_WORLD_DEATH_RELEASED||!equalId(out.hold_receipt,r.receipt.hold_receipt))
                return "退回结果待核验，请按同一原单号查询："+code;
            r.receipt=out;
        }
        switch(r.receipt.state) {
        case EC_WORLD_DEATH_HELD:return "原单 "+code+"：托管 150 两，未开始尝试；可用 /ecore death-order release "+code+" 退回。";
        case EC_WORLD_DEATH_BEGUN:return "原单 "+code+"：一次尝试已锁定，抵达未获账本确认。保持托管，不重发、不自动退款。";
        case EC_WORLD_DEATH_CAPTURED:return "原单 "+code+"：已确认抵达并结算 150 两。";
        case EC_WORLD_DEATH_RELEASED:return "原单 "+code+"：未开始传送，150 两已退回。";
        default:return {};
        }
    }

    bool roamJournalScope(Player& player) {
        return active.load(std::memory_order_acquire) && host.onBoundThread() && travelJournalSave &&
            !player.isSimulated() && player.isPlayerInitialized() && player.isInWorld() &&
            hasVerifiedTravelSave(player,travelJournalSave->storage,travelJournalSave->marker);
    }
#include "WorldRemoteLandmark.inc"
    bool roamScope(Player& player) {
        return roam && roamJournalScope(player) && readBounded(roam->file)==roam->original;
    }

    struct RoamLanding { BlockPos at; int anchorX,anchorZ; std::uint64_t policyGeneration; };
    bool unclaimedTravelFootprint(const EwNativeApi& policy,const WorldTravelSession& who,const BlockPos& at) const {
        if (publicTerrain && publicTerrain->intersects({0,at.x-1,at.z-1,at.x+2,at.z+2})) return false;
        if (claims && std::any_of(claims->reserved.begin(),claims->reserved.end(),[&](const Reserved& r) {
            return r.dimension==0 && r.x0<at.x+2 && r.x1>at.x-1 && r.z0<at.z+2 && r.z1>at.z-1;
        })) return false;
        // Reuse only the World no-private-claim footprint rule, not the
        // free Hub authorization or any other route's payment capability.
        return allowed(policy,who.id,0,EW_HUB_LANDING,at);
    }
    std::optional<RoamLanding> drawRoamLanding(Player& player,const WorldTravelSession& who) {
        if (!roamScope(player) || !readyForFreeTravel(player)) return {};
        const auto current=actor(player);
        if (!current || !sameTravelSession(who,*current)) return {};
        const auto now=std::chrono::steady_clock::now();
        if (now<nextRoamDraw ||
            std::any_of(recentRoamDraws.begin(),recentRoamDraws.end(),[&](const RecentSessionAction& r) {
                return r.until>now && sameTravelSession(r.session,who);
            })) return {};
        const auto oldest=std::min_element(recentRoamDraws.begin(),recentRoamDraws.end(),
            [](const RecentSessionAction& a,const RecentSessionAction& b){return a.until<b.until;});
        if (oldest->until>now) return {};
        *oldest={who,now+std::chrono::seconds(3)};
        nextRoamDraw=now+std::chrono::milliseconds(350);
        std::uint64_t generation{};
        const auto* policy=findPolicy(host,&generation);
        if (!policy || !generation) return {};
        const auto anchor=player.getLevel().getSharedSpawnPos();
        const auto& regions=roam->bounds;
        int total=0;
        for (const auto& q:regions) total+=q.eligibleColumns();
        // Area-proportional draws from disjoint configured rectangles. No
        // coordinates/users supplied by the client or read from player lists.
        std::mt19937_64 rng(std::random_device{}());
        std::uniform_int_distribution<int> draw(0,total-1);
        for (int attempt=0;attempt<roamChecks;++attempt) {
            int column=draw(rng);
            for (const auto& q:regions) {
                const int size=q.eligibleColumns(),width=q.x1-q.x0-1;
                if (column>=size) {column-=size;continue;}
                const int x=q.x0+1+column%width,z=q.z0+1+column/width;
                if (inRoamAnnulus(x,z,anchor.x,anchor.z)) {
                    const auto point=inspectNaturalRoamingColumn(player,x,z);
                    if (point && unclaimedTravelFootprint(*policy,who,*point) && !atFreeTravelLanding(player,centered(*point)))
                        return RoamLanding{*point,anchor.x,anchor.z,generation};
                }
                break;
            }
        }
        return {};
    }

    bool verifyRoamLanding(Player& player,const WorldTravelSession& who,const RoamLanding& original) {
        if (!roamScope(player) || !readyForFreeTravel(player)) return false;
        const auto actual=actor(player);
        if (!actual || !sameTravelSession(*actual,who)) return false;
        const auto anchor=player.getLevel().getSharedSpawnPos();
        if (anchor.x!=original.anchorX || anchor.z!=original.anchorZ ||
            !inRoamAnnulus(original.at.x,original.at.z,anchor.x,anchor.z) ||
            !std::any_of(roam->bounds.begin(),roam->bounds.end(),[&](const ApprovedRegion& b) {
                return b.containsPlatform(original.at.x,original.at.z);
            })) return false;
        std::uint64_t gen{};
        const auto* policy=findPolicy(host,&gen);
        if (!policy || gen!=original.policyGeneration || !unclaimedTravelFootprint(*policy,who,original.at)) return false;
        const auto again=inspectNaturalRoamingColumn(player,original.at.x,original.at.z);
        return again && again->x==original.at.x && again->y==original.at.y && again->z==original.at.z &&
            !atFreeTravelLanding(player,centered(original.at));
    }

    const EcWorldRoamFareApi* roamWallet() noexcept {
        const EmServiceRequest req{sizeof(req),EM_STRUCT_VERSION,
            {EC_WORLD_ROAM_HOLD_SERVICE,sizeof(EC_WORLD_ROAM_HOLD_SERVICE)-1,0},
            EC_WORLD_ROAM_HOLD_MAJOR,EC_WORLD_ROAM_HOLD_MINOR,0,0};
        EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
        if (host.queryService(req,ref)!=EM_OK || !ref.table || !ref.generation ||
            ref.table_size<sizeof(EcWorldRoamFareApi)) return nullptr;
        const auto* api=static_cast<const EcWorldRoamFareApi*>(ref.table);
        if (api->struct_size<sizeof(*api) || api->struct_size>ref.table_size ||
            api->struct_version!=EC_WORLD_ROAM_HOLD_VERSION ||
            api->api_major!=EC_WORLD_ROAM_HOLD_MAJOR || api->api_minor<EC_WORLD_ROAM_HOLD_MINOR ||
            !api->apply || !api->lookup) return nullptr;
        return api;
    }

    static bool sameRoamFareReceipt(const EcWorldRoamFareRequest& q,const EcWorldRoamFareResult& r) noexcept {
        constexpr int64_t fare=6000;
        if (r.struct_size!=sizeof(r) || r.struct_version!=EC_WORLD_ROAM_HOLD_VERSION ||
            !equalId(r.player_id,q.player_id) || !equalId(r.world_instance,q.world_instance) ||
            !equalId(r.order_id,q.order_id) || !equalId(r.draw_id,q.draw_id) ||
            r.anchor_x!=q.anchor_x || r.anchor_z!=q.anchor_z ||
            !presentId(r.hold_receipt) || !r.opened_at_unix_ms ||
            r.changed_at_unix_ms<r.opened_at_unix_ms || (r.flags&~EC_WORLD_ROAM_FRESH_ATTEMPT)) return false;
        switch (r.state) {
        case EC_WORLD_ROAM_HELD:return !r.flags && r.held_minor==fare && !r.captured_minor &&
            !presentId(r.release_receipt) && !presentId(r.attempt_id) && !presentId(r.arrival_observation);
        case EC_WORLD_ROAM_BEGUN:return r.held_minor==fare && !r.captured_minor &&
            !presentId(r.release_receipt) && presentId(r.attempt_id) && !presentId(r.arrival_observation);
        case EC_WORLD_ROAM_CAPTURED:return !r.flags && !r.held_minor && r.captured_minor==fare &&
            !presentId(r.release_receipt) && presentId(r.attempt_id) && presentId(r.arrival_observation);
        case EC_WORLD_ROAM_RELEASED:return !r.flags && !r.held_minor && !r.captured_minor &&
            presentId(r.release_receipt) && !presentId(r.attempt_id) && !presentId(r.arrival_observation);
        default:return false;
        }
    }
    EcWorldRoamFareRequest roamOrder(const EcNativePlayerIdentity& identity,const WorldTravelSession& who,
            EcId128 order,EcRequestId draw,int anchorX,int anchorZ,const EwBlock& at) const noexcept {
        EcWorldRoamFareRequest q{};
        q.struct_size=sizeof(q);q.struct_version=EC_WORLD_ROAM_HOLD_VERSION;
        q.player=identity;q.session_generation=who.generation;q.player_id=who.id;q.world_instance=instance;
        q.order_id=order;q.draw_id=draw;q.anchor_x=anchorX;q.anchor_z=anchorZ;
        q.dimension=at.dimension;q.x=at.x;q.y=at.y;q.z=at.z;
        return q;
    }

    void goRoaming(Player& player,EcId128 expected,const EcNativePlayerIdentity& identity,
                   const EcNativeIngressApi& ingress) noexcept {
        std::optional<WorldTravelSession> who;
        EcId128 order{};
        try {
            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch || !roamScope(player) || !equalId(expected,instance)) {
                player.sendMessage("游历江湖未通过当前存档核验，没有扣费。");return;
            }
            who=actor(player);
            if (!who || !who->generation) return;
            const auto* wallet=roamWallet();
            auto* lane=freeTravelSlot(*who);
            if (!wallet || !lane || !readyForFreeTravel(player)) {
                notifyTravelSession(*who,"请站稳后尝试；游历江湖服务暂不可用或正在限流。没有扣费。");return;
            }
            const auto original=drawRoamLanding(player,*who);
            if (!original || !verifyRoamLanding(player,*who,*original)) {
                notifyTravelSession(*who,"本次未找到可验证的已载入安全落脚点。没有传送或扣费。");return;
            }
            const auto draw=issue();
            order=issue();
            if (!presentId(order) || !presentId(draw) || equalId(order,draw)) {
                notifyTravelSession(*who,"未能创建游历原单，没有扣费。");return;
            }
            const auto code=orderText(order);
            const auto& p=original->at;
            const auto point=centered(p);
            auto q=roamOrder(identity,*who,order,draw,original->anchorX,original->anchorZ,{instance,0,p.x,p.y,p.z});
            const auto submit=[&](uint32_t action,uint32_t proof,EcWorldRoamFareResult& out) {
                out={};out.struct_size=sizeof(out);out.struct_version=EC_WORLD_ROAM_HOLD_VERSION;
                q.action=action;q.proof_flags=proof;
                return wallet->apply(ingress.bridge_nonce,&q,&out);
            };
            const auto pending=[&]{notifyTravelSession(*who,"游历江湖原单待核对："+code+
                "。用 /ecore roam-order "+code+" 查询；不会自动重试或退款。");};
            EcWorldRoamFareResult held{};
            const auto hold=submit(EC_WORLD_ROAM_HOLD,EC_WORLD_ROAM_EXACT_DRAW,held);
            if (hold==EC_INSUFFICIENT_COIN) {notifyTravelSession(*who,"银两不足 60 两，没有传送。");return;}
            if (hold==EC_LIMIT_EXCEEDED) {
                notifyTravelSession(*who,"游历江湖的 300 秒冷却尚未通过。没有传送或扣费。");return;
            }
            if (hold==EC_CONFLICT) {
                notifyTravelSession(*who,"可能存在待核对的游历原单。用 /ecore roam-order 查询；未传送。");return;
            }
            if (hold!=EC_OK || !sameRoamFareReceipt(q,held) || held.state!=EC_WORLD_ROAM_HELD) {pending();return;}
            // Before a durable BEGIN the same hold can be released. Any
            // failure after it keeps the original unresolved; never re-roll.
            if (!verifyRoamLanding(player,*who,*original)) {
                EcWorldRoamFareResult released{};
                if (submit(EC_WORLD_ROAM_RELEASE,0,released)==EC_OK && sameRoamFareReceipt(q,released) &&
                    released.state==EC_WORLD_ROAM_RELEASED && equalId(released.hold_receipt,held.hold_receipt))
                    notifyTravelSession(*who,"落点不再可靠，没有发出传送；原单 60 两已退回："+code);
                else pending();
                return;
            }
            EcWorldRoamFareResult started{};
            if (submit(EC_WORLD_ROAM_BEGIN,EC_WORLD_ROAM_EXACT_DRAW,started)!=EC_OK ||
                !sameRoamFareReceipt(q,started) || started.state!=EC_WORLD_ROAM_BEGUN ||
                started.flags!=EC_WORLD_ROAM_FRESH_ATTEMPT || !equalId(started.hold_receipt,held.hold_receipt) ||
                !verifyRoamLanding(player,*who,*original)) {pending();return;}
            bool attempted=false;
            if (!performFreeMove(player,point,*who,*lane,attempted)) {pending();return;}
            // Only observed native live position reaches this point. Do not
            // dereference the old Player& after the pinned void movement call.
            q.attempt_id=started.attempt_id;
            q.arrival_observation=issue();
            EcWorldRoamFareResult charged{};
            if (!presentId(q.arrival_observation) ||
                submit(EC_WORLD_ROAM_CAPTURE,EC_WORLD_ROAM_EXACT_DRAW|EC_WORLD_ROAM_OBSERVED_ARRIVAL,charged)!=EC_OK ||
                !sameRoamFareReceipt(q,charged) || charged.state!=EC_WORLD_ROAM_CAPTURED ||
                !equalId(charged.hold_receipt,held.hold_receipt) || !equalId(charged.attempt_id,q.attempt_id) ||
                !equalId(charged.arrival_observation,q.arrival_observation)) {pending();return;}
            notifyTravelSession(*who,"山高路远，自此又是一程。前路未明，且行且看。");
            notifyTravelSession(*who,"已结算 60 两，300 秒冷却已开始。游历原单："+code);
        } catch (...) {
            if (who && presentId(order)) notifyTravelSession(*who,"原单尚未确认。请核对 /ecore roam-order "+orderText(order)+"，不要再发起传送。");
            else if (who) notifyTravelSession(*who,"游历江湖核验暂不可用，没有创建费用原单。");
        }
    }

    std::string checkRoamOrder(Player& player,const EcNativePlayerIdentity& identity,const EcNativeIngressApi& ingress,
                                EcId128 order,bool release) {
        auto dispatch=host.guardTrustedDispatch();
        if (!dispatch || !roamJournalScope(player) || (release && !presentId(order))) return {};
        const auto who=actor(player);
        const auto* wallet=roamWallet();
        if (!who || !wallet) return {};
        const EcWorldRoamFareJournalQuery q{sizeof(q),EC_WORLD_ROAM_HOLD_VERSION,identity,who->generation,who->id,instance,order};
        EcWorldRoamFareJournalResult r{};
        r.struct_size=sizeof(r);r.struct_version=EC_WORLD_ROAM_HOLD_VERSION;
        const auto status=wallet->lookup(ingress.bridge_nonce,&q,&r);
        if (status==EC_NOT_FOUND)
            return presentId(order)?"未查到本人的该笔游历江湖原单。":"当前没有待核对的游历江湖原单；可用原单号查询已办记录。";
        if (status!=EC_OK || r.struct_size!=sizeof(r) || r.struct_version!=EC_WORLD_ROAM_HOLD_VERSION ||
            r.reserved || r.reserved2 || r.dimension!=0 ||
            !presentId(r.receipt.order_id) || !presentId(r.receipt.draw_id) ||
            !inRoamAnnulus(r.x,r.z,r.receipt.anchor_x,r.receipt.anchor_z) ||
            (presentId(order) && !equalId(order,r.receipt.order_id))) return {};
        auto exact=roamOrder(identity,*who,r.receipt.order_id,r.receipt.draw_id,r.receipt.anchor_x,r.receipt.anchor_z,
                              {instance,0,r.x,r.y,r.z});
        if (!sameRoamFareReceipt(exact,r.receipt) || r.receipt.flags) return {};
        const auto code=orderText(r.receipt.order_id);
        if (release && r.receipt.state==EC_WORLD_ROAM_HELD) {
            exact.action=EC_WORLD_ROAM_RELEASE;
            EcWorldRoamFareResult out{};
            out.struct_size=sizeof(out);out.struct_version=EC_WORLD_ROAM_HOLD_VERSION;
            if(wallet->apply(ingress.bridge_nonce,&exact,&out)!=EC_OK||!sameRoamFareReceipt(exact,out)||
               out.state!=EC_WORLD_ROAM_RELEASED||!equalId(out.hold_receipt,r.receipt.hold_receipt))
                return "退回结果待核验，请按同一原单号查询："+code;
            r.receipt=out;
        }
        switch(r.receipt.state) {
        case EC_WORLD_ROAM_HELD:return "原单 "+code+"：托管 60 两，未开始尝试；可用 /ecore roam-order release "+code+" 退回。";
        case EC_WORLD_ROAM_BEGUN:return "原单 "+code+"：一次尝试已锁定，抵达未获账本确认。保持托管，不重发、不自动退款。";
        case EC_WORLD_ROAM_CAPTURED:return "原单 "+code+"：已确认抵达并结算 60 两。";
        case EC_WORLD_ROAM_RELEASED:return "原单 "+code+"：未开始传送，60 两已退回。";
        default:return {};
        }
    }

    const EcWorldPairFareApi* pairWallet() noexcept {
        const EmServiceRequest req{sizeof(req),EM_STRUCT_VERSION,
            {EC_WORLD_PAIR_HOLD_SERVICE,sizeof(EC_WORLD_PAIR_HOLD_SERVICE)-1,0},
            EC_WORLD_PAIR_HOLD_MAJOR,EC_WORLD_PAIR_HOLD_MINOR,0,0};
        EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
        if (host.queryService(req,ref)!=EM_OK || !ref.table || !ref.generation ||
            ref.table_size<sizeof(EcWorldPairFareApi)) return nullptr;
        const auto* api=static_cast<const EcWorldPairFareApi*>(ref.table);
        if (api->struct_size<sizeof(*api) || api->struct_size>ref.table_size ||
            api->struct_version!=EC_WORLD_PAIR_HOLD_VERSION ||
            api->api_major!=EC_WORLD_PAIR_HOLD_MAJOR || api->api_minor<EC_WORLD_PAIR_HOLD_MINOR ||
            !api->apply || !api->lookup) return nullptr;
        return api;
    }

    static bool samePairFareReceipt(const EcWorldPairFareRequest& q,const EcWorldPairFareResult& r) noexcept {
        constexpr int64_t fare=500;
        if (r.struct_size!=sizeof(r) || r.struct_version!=EC_WORLD_PAIR_HOLD_VERSION ||
            !equalId(r.player_id,q.player_id) || !equalId(r.world_instance,q.world_instance) ||
            !equalId(r.order_id,q.order_id) || !equalId(r.invitation_id,q.invitation_id) ||
            !equalId(r.peer_id,q.peer_id) || r.peer_session!=q.peer_session ||
            !presentId(r.hold_receipt) || !r.opened_at_unix_ms ||
            r.changed_at_unix_ms<r.opened_at_unix_ms || (r.flags&~EC_WORLD_PAIR_FRESH_ATTEMPT)) return false;
        switch (r.state) {
        case EC_WORLD_PAIR_HELD:return !r.flags && r.held_minor==fare && !r.captured_minor &&
            !presentId(r.release_receipt) && !presentId(r.attempt_id) && !presentId(r.arrival_observation);
        case EC_WORLD_PAIR_BEGUN:return r.held_minor==fare && !r.captured_minor &&
            !presentId(r.release_receipt) && presentId(r.attempt_id) && !presentId(r.arrival_observation);
        case EC_WORLD_PAIR_CAPTURED:return !r.flags && !r.held_minor && r.captured_minor==fare &&
            !presentId(r.release_receipt) && presentId(r.attempt_id) && presentId(r.arrival_observation);
        case EC_WORLD_PAIR_RELEASED:return !r.flags && !r.held_minor && !r.captured_minor &&
            presentId(r.release_receipt) && !presentId(r.attempt_id) && !presentId(r.arrival_observation);
        default:return false;
        }
    }
    EcWorldPairFareRequest pairOrder(const EcNativePlayerIdentity& identity,const WorldTravelSession& who,
            EcId128 order,EcRequestId invitation,WorldTravelSession peer,const EwBlock& at) const noexcept {
        EcWorldPairFareRequest q{};
        q.struct_size=sizeof(q);q.struct_version=EC_WORLD_PAIR_HOLD_VERSION;
        q.player=identity;q.session_generation=who.generation;q.player_id=who.id;q.world_instance=instance;
        q.order_id=order;q.invitation_id=invitation;q.peer_id=peer.id;q.peer_session=peer.generation;
        q.dimension=at.dimension;q.x=at.x;q.y=at.y;q.z=at.z;
        return q;
    }

    bool pairJournalScope(Player& player) {return roamJournalScope(player);}
    bool pairRouteScope(Player& player) {
        return pairJournalScope(player) && !paidPairOptIn.empty() &&
            fs::symlink_status(paidPairOptIn).type()==fs::file_type::regular &&
            matchesMarkerFile(paidPairOptIn,travelJournalSave->marker);
    }
    struct PairLanding {
        BlockPos tile;
        Vec3 peerFeet;
        std::uint64_t generation;
    };
    static bool exactFeet(const Vec3& a,const Vec3& b) noexcept {
        return a.x==b.x && a.y==b.y && a.z==b.z;
    }
    bool pairPlatform(Player& sender,Player& target,const WorldTravelSession& a,const WorldTravelSession& b,
                      const PairLanding& place) {
        if (!pairRouteScope(sender) || !isBoundSave(target) ||
            !readyForFreeTravel(sender) || !readyForFreeTravel(target) ||
            !exactFeet(target.getFeetPos(),place.peerFeet) || atFreeTravelLanding(sender,centered(place.tile)))
            return false;
        const auto who=actor(sender),other=actor(target);
        if (!who || !other || !sameTravelSession(a,*who) || !sameTravelSession(b,*other)) return false;
        std::uint64_t generation{};
        const auto* policy=findPolicy(host,&generation);
        if (!policy || generation!=place.generation) return false;
        const int x=static_cast<int>(std::floor(place.peerFeet.x));
        const int z=static_cast<int>(std::floor(place.peerFeet.z));
        const BlockPos receiver{x,place.tile.y,z};
        // Consent does not grant any land rights. Both the receiver's actual
        // footing and the proposed visitor footprint must allow public entry.
        return unclaimedTravelFootprint(*policy,b,receiver) &&
            unclaimedTravelFootprint(*policy,a,place.tile) &&
            inspectLoadedOverworldLanding(target,receiver) && inspectLoadedOverworldLanding(sender,place.tile);
    }
    std::optional<PairLanding> inspectPairLanding(Player& sender,Player& target,
            const WorldTravelSession& a,const WorldTravelSession& b) {
        if (!readyForFreeTravel(sender) || !readyForFreeTravel(target) ||
            !pairRouteScope(sender) || !isBoundSave(target)) return {};
        const auto feet=target.getFeetPos();
        if (!std::isfinite(feet.x) || !std::isfinite(feet.y) || !std::isfinite(feet.z) ||
            std::abs(feet.x)>roamLimit-5 || std::abs(feet.z)>roamLimit-5 || std::abs(feet.y)>2046 ||
            std::abs(feet.y-std::round(feet.y))>0.015f) return {};
        std::uint64_t gen{};
        if (!findPolicy(host,&gen) || !gen) return {};
        const int bx=static_cast<int>(std::floor(feet.x)), bz=static_cast<int>(std::floor(feet.z));
        const int y=static_cast<int>(std::round(feet.y));
        constexpr std::array<std::pair<int,int>,8> nearby{{{3,0},{0,3},{-3,0},{0,-3},
                                                             {3,3},{-3,3},{-3,-3},{3,-3}}};
        for (const auto& [dx,dz]:nearby) {
            PairLanding place{{bx+dx,y,bz+dz},feet,gen};
            if (pairPlatform(sender,target,a,b,place)) return place;
        }
        return {};
    }
    void goWithPair(Player& sender,Player& target,const TravelValidation::PaidHandoff& handoff,
                    const EcNativePlayerIdentity& senderIdentity,const EcNativePlayerIdentity& targetIdentity,
                    const EcNativeIngressApi& ingress) noexcept {
        EcId128 order{};
        try {
            const auto say=[&](const std::string& text){notifyTravelSession(handoff.sender,text);};
            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch || !handoff.prepare || !handoff.prepare(false) || !presentId(handoff.invite)) {
                say("邀约同行核验失效，没有扣费。");return;
            }
            const auto* wallet=pairWallet();
            auto* lane=freeTravelSlot(handoff.sender);
            const auto place=inspectPairLanding(sender,target,handoff.sender,handoff.recipient);
            if (!wallet || !lane || !place) {say("同行附近没有已核验落脚点，或传送正在限流。没有扣费。");return;}
            order=issue();
            if (!presentId(order) || equalId(order,handoff.invite)) {say("未能创建同行原单，没有扣费。");return;}
            const auto key=orderText(order);
            const auto& tile=place->tile;
            const auto point=centered(tile);
            auto q=pairOrder(senderIdentity,handoff.sender,order,handoff.invite,handoff.recipient,
                             {instance,0,tile.x,tile.y,tile.z});
            q.peer=targetIdentity;
            const auto send=[&](uint32_t action,uint32_t proof,EcWorldPairFareResult& out) {
                out={};out.struct_size=sizeof(out);out.struct_version=EC_WORLD_PAIR_HOLD_VERSION;
                q.action=action;q.proof_flags=proof;
                return wallet->apply(ingress.bridge_nonce,&q,&out);
            };
            const auto pending=[&]{say("邀约同行原单待核对："+key+
                "。用 /ecore pair-order "+key+" 查询，不会自动重传或退款。");};
            EcWorldPairFareResult held{};
            const auto hold=send(EC_WORLD_PAIR_HOLD,EC_WORLD_PAIR_EXACT_INVITATION,held);
            if (hold==EC_INSUFFICIENT_COIN) {say("银两不足 5 两，没有传送。");return;}
            if (hold==EC_CONFLICT) {say("可能已有待核对的同行原单。用 /ecore pair-order 查询。");return;}
            if (hold!=EC_OK || !samePairFareReceipt(q,held) || held.state!=EC_WORLD_PAIR_HELD) {pending();return;}
            if (!handoff.prepare(false) || !pairPlatform(sender,target,handoff.sender,handoff.recipient,*place)) {
                EcWorldPairFareResult returned{};
                if (send(EC_WORLD_PAIR_RELEASE,0,returned)==EC_OK && samePairFareReceipt(q,returned) &&
                    returned.state==EC_WORLD_PAIR_RELEASED && equalId(returned.hold_receipt,held.hold_receipt))
                    say("同行核验失效，没有发出传送；原单 5 两已退回："+key);
                else pending();
                return;
            }
            EcWorldPairFareResult started{};
            if (send(EC_WORLD_PAIR_BEGIN,EC_WORLD_PAIR_EXACT_INVITATION,started)!=EC_OK ||
                !samePairFareReceipt(q,started) || started.state!=EC_WORLD_PAIR_BEGUN ||
                started.flags!=EC_WORLD_PAIR_FRESH_ATTEMPT || !equalId(started.hold_receipt,held.hold_receipt)) {
                pending();return;
            }
            if (!handoff.prepare(false) ||
                !pairPlatform(sender,target,handoff.sender,handoff.recipient,*place) || !handoff.prepare(true)) {
                pending();return; // No re-target or after-BEGIN release.
            }
            bool attempted=false;
            if (!performFreeMove(sender,point,handoff.sender,*lane,attempted)) {pending();return;}
            bool verifiedOther=false;
            if (auto current=ll::service::getLevel();current && &*current==level) {
                current->forEachPlayer([&](Player& p) {
                    const auto who=actor(p);
                    if (!who || !sameTravelSession(*who,handoff.recipient)) return true;
                    verifiedOther=readyForFreeTravel(p) && isBoundSave(p) && exactFeet(place->peerFeet,p.getFeetPos());
                    return false;
                });
            }
            if (!verifiedOther) {pending();return;}
            q.attempt_id=started.attempt_id;q.arrival_observation=issue();
            EcWorldPairFareResult charged{};
            if (!presentId(q.arrival_observation) ||
                send(EC_WORLD_PAIR_CAPTURE,EC_WORLD_PAIR_EXACT_INVITATION|EC_WORLD_PAIR_OBSERVED_ARRIVAL,charged)!=EC_OK ||
                !samePairFareReceipt(q,charged) || charged.state!=EC_WORLD_PAIR_CAPTURED ||
                !equalId(charged.hold_receipt,held.hold_receipt) || !equalId(charged.attempt_id,q.attempt_id) ||
                !equalId(charged.arrival_observation,q.arrival_observation)) {pending();return;}
            say("已抵达同行者附近，发起者结算 5 银两。同行原单："+key);
            notifyTravelSession(handoff.recipient,"同行者已到达附近。没有扣除你的银两。");
        } catch (...) {
            notifyTravelSession(handoff.sender,presentId(order) ?
                "邀约同行原单未确认，请用 /ecore pair-order 核验。" :
                "邀约同行核验失败，没有创建费用原单。");
        }
    }

    std::string checkPairOrder(Player& player,const EcNativePlayerIdentity& identity,const EcNativeIngressApi& ingress,
                                EcId128 order,bool release) {
        auto dispatch=host.guardTrustedDispatch();
        if (!dispatch || !pairJournalScope(player) || (release && !presentId(order))) return {};
        const auto who=actor(player);
        const auto* wallet=pairWallet();
        if (!who || !wallet) return {};
        const EcWorldPairFareJournalQuery q{sizeof(q),EC_WORLD_PAIR_HOLD_VERSION,identity,who->generation,who->id,instance,order};
        EcWorldPairFareJournalResult r{};
        r.struct_size=sizeof(r);r.struct_version=EC_WORLD_PAIR_HOLD_VERSION;
        const auto status=wallet->lookup(ingress.bridge_nonce,&q,&r);
        if (status==EC_NOT_FOUND)
            return presentId(order)?"未查到本人的该笔邀约同行原单。":"当前没有待核对的邀约同行原单；可用原单号查询已办记录。";
        if (status!=EC_OK || r.struct_size!=sizeof(r) || r.struct_version!=EC_WORLD_PAIR_HOLD_VERSION ||
            r.reserved || r.reserved2 || r.dimension!=0 ||
            !presentId(r.receipt.order_id) || !presentId(r.receipt.invitation_id) ||
            !presentId(r.receipt.peer_id) || !r.receipt.peer_session ||
            equalId(r.receipt.peer_id,who->id) || r.x < -roamLimit || r.x>roamLimit ||
            r.z < -roamLimit || r.z>roamLimit || r.y < -2048 || r.y>2047 ||
            (presentId(order) && !equalId(order,r.receipt.order_id))) return {};
        auto exact=pairOrder(identity,*who,r.receipt.order_id,r.receipt.invitation_id,{r.receipt.peer_id,r.receipt.peer_session},
                              {instance,0,r.x,r.y,r.z});
        if (!samePairFareReceipt(exact,r.receipt) || r.receipt.flags) return {};
        const auto code=orderText(r.receipt.order_id);
        if (release && r.receipt.state==EC_WORLD_PAIR_HELD) {
            exact.action=EC_WORLD_PAIR_RELEASE;
            EcWorldPairFareResult out{};
            out.struct_size=sizeof(out);out.struct_version=EC_WORLD_PAIR_HOLD_VERSION;
            if(wallet->apply(ingress.bridge_nonce,&exact,&out)!=EC_OK||!samePairFareReceipt(exact,out)||
               out.state!=EC_WORLD_PAIR_RELEASED||!equalId(out.hold_receipt,r.receipt.hold_receipt))
                return "退回结果待核验，请按同一原单号查询："+code;
            r.receipt=out;
        }
        switch(r.receipt.state) {
        case EC_WORLD_PAIR_HELD:return "原单 "+code+"：托管 5 两，未开始尝试；可用 /ecore pair-order release "+code+" 退回。";
        case EC_WORLD_PAIR_BEGUN:return "原单 "+code+"：一次尝试已锁定，抵达未获账本确认。保持托管，不重发、不自动退款。";
        case EC_WORLD_PAIR_CAPTURED:return "原单 "+code+"：已确认抵达并结算 5 两。";
        case EC_WORLD_PAIR_RELEASED:return "原单 "+code+"：未开始传送，5 两已退回。";
        default:return {};
        }
    }

    void checkDeathReturn(CommandOrigin const& origin,CommandOutput& output) {
        constexpr std::string_view unavailable="重返故地落点暂不能核实。未传送或扣费。";
        try {
            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch || origin.getOriginType()!=CommandOriginType::Player || !deathReturnSave) {
                output.error(unavailable);return;
            }
            auto* entity=origin.getEntity();
            if (!entity || !entity->isPlayer()) {output.error(unavailable);return;}
            auto& player=*static_cast<Player*>(entity);
            if (!(origin.getSourceId()==player.getNetworkIdentifier()) ||
                origin.getSourceSubId()!=player.getClientSubId() || !deathReturnGate(player)) {
                output.error(unavailable);return;
            }
            const auto who=actor(player);
            if (!who || !who->generation) {output.error(unavailable);return;}
            const auto now=std::chrono::steady_clock::now();
            auto free=std::min_element(recentDeathChecks.begin(),recentDeathChecks.end(),
                [](const RecentSessionAction& a,const RecentSessionAction& b){return a.until<b.until;});
            if (free->until>now ||
                std::any_of(recentDeathChecks.begin(),recentDeathChecks.end(),[&](const auto& earlier) {
                    return earlier.until>now && sameTravelSession(earlier.session,*who);
                })) {output.error("复查过于频繁，未传送或扣费。");return;}
            // This bounds SQL/terrain reads only; never starts a gameplay cooldown.
            *free={*who,now+std::chrono::seconds(2)};
            const auto first=inspectDeathLanding(player,*who);
            if (!first) {output.error(unavailable);return;}
            const auto& a=first->value;
            const auto again=inspectDeathLanding(player,*who,a.original_death);
            if (!again || first->generation!=again->generation ||
                a.observed_at_unix_ms!=again->value.observed_at_unix_ms ||
                a.at.x!=again->value.at.x || a.at.y!=again->value.at.y || a.at.z!=again->value.at.z) {
                output.error(unavailable);return;
            }
            output.success("本人最新死亡记录的原位置已通过即时复查。复查免费，未传送；结果不是传送凭证。");
        } catch (...) {output.error(unavailable);}
    }

    void configureDeathReturn(const fs::path& modDirectory,const fs::path& storage,std::string_view id,
                              const std::weak_ptr<State>& access) {
        try {
            if (!homeOptIn(modDirectory,id,deathReturnName)) return;
            if (!deathReturnCommandRegistered) {
                ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                    "ecore","江湖核心：身份与权限诊断",CommandPermissionLevel::Any)
                    .overload().text("death-return-check")
                    .execute([access](CommandOrigin const& origin,CommandOutput& output) {
                        if (auto owner=access.lock()) owner->checkDeathReturn(origin,output);
                        else output.error("重返故地落点暂不能核实。未传送或扣费。");
                    });
                deathReturnCommandRegistered=true;
            }
            deathLogOptIn=modDirectory/"config"/deathLogName;
            deathReturnOptIn=modDirectory/"config"/deathReturnName;
            deathReturnSave=VerifiedSave{storage,std::string(id)};
            try {
                if (homeOptIn(modDirectory,id,deathFareRouteName)) deathFareOptIn=modDirectory/"config"/deathFareRouteName;
            } catch (...) {log(EM_LOG_WARNING,"Isolated death fare route inactive: invalid identifier");}
        } catch (...) {
            log(EM_LOG_WARNING,"Isolated death-return inspection inactive: identifier or command unavailable");
        }
    }

    void configurePrimaryHome(const fs::path& modDirectory,const fs::path& storage,std::string_view id,
                              const std::weak_ptr<State>& access) {
        try {
            if (!homeMarkEnabled || !homeOptIn(modDirectory,id,primaryHomeName)) return;
            if (!primaryHomeRegistered) {
                ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                    "ecore","江湖核心：身份与权限诊断",CommandPermissionLevel::Any)
                    .overload().text("home")
                    .execute([access](CommandOrigin const& origin,CommandOutput& output) {
                        if (auto owner=access.lock()) owner->goToPrimaryHome(origin,output);
                        else output.error("此处未开放免费返回主居所。");
                    });
                primaryHomeRegistered=true;
            }
            primaryHomeSave=VerifiedSave{storage,std::string(id)};
        } catch (...) {
            log(EM_LOG_WARNING,"Isolated World primary-home travel inactive");
        }
    }

    struct LandmarkAnswer { bool arrived; const char* message; };
    bool landmarkAvailable(std::size_t index) const noexcept {
        return active.load(std::memory_order_acquire) && host.onBoundThread() &&
            index<landings.size() && landmarkRegistered[index] && landings[index] &&
            (instance.high || instance.low);
    }

    LandmarkAnswer moveToLandmark(std::size_t index,Player& player,
                                  const WorldServiceNpc::NpcLease* npc=nullptr) noexcept {
        bool attempted=false;
        try {
            if (!landmarkAvailable(index)) return {false,"此处未开放该免费地标。"};
            if (!readyForFreeTravel(player))
                return {false,"请在隔离主世界以生存或冒险模式站稳后传送。"};
            if (npc && !(*npc)(player)) return {false,"驿站已失效，请回到原驿站重新打开。"};
            const auto who=actor(player);
            if (!who || !who->generation) return {false,"传送需要当前已认证的会话。"};
            auto* free=freeTravelSlot(*who);
            if (!free) return {false,"传送操作过于频繁，请稍后再试。"};

            // EW_HUB_LANDING checks an unclaimed 3x3 footprint, not a fixed
            // point. Host alone authorizes the actual public destination.
            const auto& landing=*landings[index];
            std::uint64_t provider{};
            const auto* policy=findPolicy(host,&provider);
            if (!policy || !provider || !hasVerifiedTravelSave(player,landing.storage,landing.marker) ||
                !allowed(*policy,who->id,0,EW_HUB_LANDING,landing.position) ||
                !inspectLoadedOverworldLanding(player,landing.position))
                return {false,"地标落点暂不可用：无法确认载入、安全或权限。"};
            const auto point=centered(landing.position);
            if (atFreeTravelLanding(player,point)) return {true,"你已在地标落点。"};

            // Repeat exact identity, World and terrain, and (if applicable)
            // the originating station immediately before one native call.
            const auto current=actor(player);
            std::uint64_t freshProvider{};
            const auto* freshPolicy=findPolicy(host,&freshProvider);
            if (!current || !sameTravelSession(*who,*current) || !freshPolicy || freshProvider!=provider ||
                !landmarkAvailable(index) || !readyForFreeTravel(player) ||
                !hasVerifiedTravelSave(player,landing.storage,landing.marker) ||
                !allowed(*freshPolicy,current->id,0,EW_HUB_LANDING,landing.position) ||
                !inspectLoadedOverworldLanding(player,landing.position) ||
                (npc && !(*npc)(player)))
                return {false,"传送核验已失效，没有发出传送。"};

            if (performFreeMove(player,point,*current,*free,attempted)) return {true,freeLandmarks[index].arrived};
        } catch (...) {}
        return {false,attempted ? "已请求传送，但暂无法确认抵达；不会自动重试或扣费。" :
                                  "传送核验暂不可用，没有发出传送。"};
    }

    void goToLandmark(std::size_t index,CommandOrigin const& origin,CommandOutput& output) {
        try {
            if (!landmarkAvailable(index) || origin.getOriginType()!=CommandOriginType::Player) {
                output.error("此处未开放该免费地标。");
                return;
            }
            auto dispatch=host.guardTrustedDispatch();
            auto* entity=origin.getEntity();
            if (!dispatch || !entity || !entity->isPlayer()) {
                output.error("请从已认证的玩家会话传送。");
                return;
            }
            auto& player=static_cast<Player&>(*entity);
            // Preserve direct network/subclient verification for the command.
            // The NPC has a different source proof, not a synthetic command.
            if (!(origin.getSourceId()==player.getNetworkIdentifier()) ||
                origin.getSourceSubId()!=player.getClientSubId()) {
                output.error("请从已认证的玩家会话传送。");
                return;
            }
            const auto result=moveToLandmark(index,player);
            if (result.arrived) output.success(result.message);
            else output.error(result.message);
        } catch (...) {output.error("传送结果未确认，请先核对当前位置。");}
    }

    void sendStationResult(const WorldTravelSession& who,const char* text) {
        // Never use the form's Player reference after requesting a native move.
        // Reacquire the live connection and apply the same-session check.
        if (auto live=ll::service::getLevel(); active.load(std::memory_order_acquire) &&
            live && &*live==level && live->getLevelStorage().getFullPath().value==rawStorage) {
            live->forEachPlayer([&](Player& candidate) {
                const auto current=actor(candidate);
                if (!current || !sameTravelSession(*current,who)) return true;
                candidate.sendMessage(text);
                return false;
            });
        }
    }

    bool openStation(Player& player,WorldServiceNpc::NpcLease lease,std::weak_ptr<State> access,bool arenaOnly=false,std::function<void(Player&)> arrived={},std::function<bool(Player&)> back={}) {
        if (!lease || !host.onBoundThread() || !active.load(std::memory_order_acquire) ||
            !readyForFreeTravel(player) || !lease(player) || !findPolicy(host)) return false;
        const auto session=actor(player);
        if (!session || !session->generation) return false;
        std::array<std::size_t,freeLandmarks.size()> choices{};
        std::size_t count=0;
        ll::form::SimpleForm form(arenaOnly?"演武场接引":"江湖驿站 · 隔离地标",
            arenaOnly?"确认后免费前往演武场。传送不会打开你的切磋开关。":
            "选择后会立即尝试传送。仅列此隔离存档已启用的免费验证地标。抵达前会重新核对落点。");
        for (std::size_t index=0;index<freeLandmarks.size();++index) {
            if (!landmarkAvailable(index)) continue;
            if (arenaOnly && (!freeLandmarks[index].warp ||
                std::string_view(freeLandmarks[index].warp)!="arena")) continue;
            choices[count++]=index;
            form.appendButton(freeLandmarks[index].stationLabel);
        }
        if (!count) return false;
        form.appendButton(back?"返回新手路线":"关闭");
        const auto expires=std::chrono::steady_clock::now()+std::chrono::seconds(30);
        auto used=std::make_shared<std::atomic_bool>(false);
        form.sendTo(player,[access=std::move(access),lease=std::move(lease),choices,count,expires,opened=*session,used=std::move(used),arrived=std::move(arrived),back=std::move(back)](
                Player& sender,int choice,ll::form::FormCancelReason reason) {
            try {
                if (reason || choice<0 || static_cast<std::size_t>(choice)>count) return;
                const auto owner=access.lock();
                if (!owner || !owner->host.onBoundThread()) return;
                auto dispatch=owner->host.guardTrustedDispatch();
                if (!dispatch || !owner->active.load(std::memory_order_acquire)) return;
                const auto who=owner->actor(sender);
                if (!who || !sameTravelSession(*who,opened) || used->exchange(true)) return;
                if (std::chrono::steady_clock::now()>=expires || !lease(sender)) {
                    owner->sendStationResult(opened,"驿站菜单已失效，请从原入口重新打开。");
                    return;
                }
                if(static_cast<std::size_t>(choice)==count){if(back)back(sender);return;}
                const auto result=owner->moveToLandmark(choices[static_cast<std::size_t>(choice)],sender,&lease);
                owner->sendStationResult(opened,result.message);
                if(result.arrived && arrived)arrived(sender);
            } catch (...) { /* Do not report a move without observed evidence. */ }
        });
        return true;
    }

    struct ExpansionRead {EwLandExpansionCandidate value;std::uint64_t generation;};
    std::pair<EcStatus,ExpansionRead> readExpansion(Player& player,const WorldTravelSession& who) {
        const auto live=actor(player);
        if (!live || !sameTravelSession(*live,who) || !readyForFreeTravel(player) ||
            !hasVerifiedTravelSave(player,expansionStorage,expansionMarker)) return {EC_DENIED,{}};
        const auto feet=player.getFeetPos();
        if (!std::isfinite(feet.x) || !std::isfinite(feet.y) || !std::isfinite(feet.z) ||
            std::abs(feet.x)>roamLimit || std::abs(feet.z)>roamLimit || std::abs(feet.y)>2046)
            return {EC_DENIED,{}};
        const EmServiceRequest name{sizeof(name),EM_STRUCT_VERSION,
            {EW_LAND_EXPANSION_SERVICE,sizeof(EW_LAND_EXPANSION_SERVICE)-1,0},
            EW_LAND_EXPANSION_MAJOR,EW_LAND_EXPANSION_MINOR,0,0};
        EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
        if (host.queryService(name,ref)!=EM_OK || !ref.table || !ref.generation ||
            ref.table_size<sizeof(EwLandExpansionApi)) return {EC_NOT_READY,{}};
        const auto* api=static_cast<const EwLandExpansionApi*>(ref.table);
        if (api->struct_size<sizeof(*api) || api->struct_size>ref.table_size ||
            api->struct_version!=EW_LAND_EXPANSION_VERSION || api->api_major!=EW_LAND_EXPANSION_MAJOR ||
            !api->inspect) return {EC_NOT_READY,{}};
        const EwLandExpansionQuery request{sizeof(request),EW_LAND_EXPANSION_VERSION,who.id,
            {instance,0,static_cast<int32_t>(std::floor(feet.x)),static_cast<int32_t>(std::floor(feet.y)),
                        static_cast<int32_t>(std::floor(feet.z))}};
        EwLandExpansionCandidate item{};
        item.struct_size=sizeof(item);item.struct_version=EW_LAND_EXPANSION_VERSION;
        const auto result=api->inspect(&request,&item);
        if (result!=EC_OK) return {result,{}};
        const bool known=(item.width==32 && item.next_width==48 && item.reputation_threshold==100 && item.price_minor==80000) ||
            (item.width==48 && item.next_width==64 && item.reputation_threshold==300 && item.price_minor==200000) ||
            (item.width==64 && item.next_width==96 && item.reputation_threshold==800 && item.price_minor==500000);
        const auto bound=[](int n){return n>=-roamLimit && n<=roamLimit;};
        if (!known || item.struct_size!=sizeof(item) || item.struct_version!=EW_LAND_EXPANSION_VERSION || item.reserved ||
            !presentId(item.original_claim) || !equalId(item.owner,who.id) || !equalId(item.world_instance,instance) ||
            item.land_id<=0 || item.dimension!=0 || !bound(item.center_x) || !bound(item.center_z) ||
            !bound(item.x0) || !bound(item.z0) || !bound(item.next_x0) || !bound(item.next_z0) ||
            item.center_x!=item.x0+static_cast<int>(item.width)/2 ||
            item.center_z!=item.z0+static_cast<int>(item.width)/2 ||
            item.center_x!=item.next_x0+static_cast<int>(item.next_width)/2 ||
            item.center_z!=item.next_z0+static_cast<int>(item.next_width)/2 ||
            request.at.x<item.x0 || request.at.z<item.z0 ||
            request.at.x>=item.x0+static_cast<int>(item.width) || request.at.z>=item.z0+static_cast<int>(item.width))
            return {EC_CONFLICT,{}};
        return {EC_OK,{item,ref.generation}};
    }
    static bool sameExpansion(const ExpansionRead& a,const ExpansionRead& b) noexcept {
        const auto& x=a.value;const auto& y=b.value;
        return a.generation==b.generation && equalId(x.owner,y.owner) &&
            equalId(x.world_instance,y.world_instance) && equalId(x.original_claim,y.original_claim) &&
            x.land_id==y.land_id && x.width==y.width && x.next_width==y.next_width &&
            x.dimension==y.dimension && x.center_x==y.center_x && x.center_z==y.center_z &&
            x.x0==y.x0 && x.z0==y.z0 && x.next_x0==y.next_x0 && x.next_z0==y.next_z0 &&
            x.reputation_threshold==y.reputation_threshold && x.price_minor==y.price_minor;
    }
    bool inspectExpansionGeometry(Player& player,const EwLandExpansionCandidate& p) {
        if (!expansionBounds || readBounded(expansionBounds->file)!=expansionBounds->original) return false;
        const auto width=static_cast<int>(p.next_width);
        const public_terrain::Bounds area{0,p.next_x0,p.next_z0,p.next_x0+width,p.next_z0+width};
        if (!std::any_of(expansionBounds->bounds.begin(),expansionBounds->bounds.end(),[&](const ApprovedRegion& permit) {
                return area.x0>=permit.x0 && area.z0>=permit.z0 && area.x1-1<=permit.x1 && area.z1-1<=permit.z1;
            })) return false;
        const auto currentClaims=claimSettings(expansionConfigRoot,expansionMarker);
        const PlotCenter exactCenter{0,p.center_x,p.center_z};
        if (!claims || !currentClaims || !claims->permits(exactCenter) || !currentClaims->permits(exactCenter))
            return false;
        const auto reserved=[&](const ClaimPolicy& policy) {
            return std::any_of(policy.reserved.begin(),policy.reserved.end(),[&](const Reserved& r) {
                return r.dimension==area.dimension && r.x0<area.x1 && r.x1>area.x0 && r.z0<area.z1 && r.z1>area.z0;
            });
        };
        if (reserved(*claims) || reserved(*currentClaims)) return false;
        const auto currentTerrain=publicTerrainSettings(expansionConfigRoot,expansionMarker);
        if ((publicTerrain && publicTerrain->intersects(area)) ||
            (currentTerrain && currentTerrain->intersects(area))) return false;
        const auto overlaps=[&](const std::optional<PublicLanding>& landing) {
            return landing && landing->position.x-1<area.x1 && landing->position.x+2>area.x0 &&
                landing->position.z-1<area.z1 && landing->position.z+2>area.z0;
        };
        for (std::size_t i=0;i<freeLandmarks.size();++i) {
            if (overlaps(landings[i]) ||
                overlaps(landmarkSettings(expansionConfigRoot,expansionStorage,expansionMarker,freeLandmarks[i])))
                return false;
        }
        return inspectLoadedLandFootprint(player,area.x0,area.z0,area.x1,area.z1);
    }
    void expandLandCheck(CommandOrigin const& origin,CommandOutput& output) {
        constexpr std::string_view denied="未能核验本人宅地的下一阶扩建范围。没有改地籍、预留或扣费。";
        try {
            if (!active.load(std::memory_order_acquire) || !host.onBoundThread() || !expansionBounds ||
                !readExpansionWallet || origin.getOriginType()!=CommandOriginType::Player) {output.error(denied);return;}
            auto guard=host.guardTrustedDispatch();
            auto* entity=origin.getEntity();
            if (!guard || !entity || !entity->isPlayer()) {output.error(denied);return;}
            auto& player=static_cast<Player&>(*entity);
            if (!(origin.getSourceId()==player.getNetworkIdentifier()) ||
                origin.getSourceSubId()!=player.getClientSubId()) {output.error(denied);return;}
            const auto who=actor(player);
            const auto now=std::chrono::steady_clock::now();
            if (!who || !who->generation || now<nextExpansionReview) {output.error(denied);return;}
            nextExpansionReview=now+std::chrono::milliseconds(350);
            const auto [status,initial]=readExpansion(player,*who);
            if (status==EC_LIMIT_EXCEEDED) {output.success("本人这块宅地已达 96×96。没有改地籍或扣费。");return;}
            if (status!=EC_OK || !inspectExpansionGeometry(player,initial.value)) {output.error(denied);return;}
            const auto wallet=readExpansionWallet(player);
            const auto [fresh,again]=readExpansion(player,*who);
            if (fresh!=EC_OK || !sameExpansion(initial,again) || !inspectExpansionGeometry(player,again.value)) {
                output.error(denied);return;
            }
            const auto& next=again.value;
            const auto w=std::to_string(next.width),nw=std::to_string(next.next_width);
            const auto threshold=std::to_string(next.reputation_threshold),fee=std::to_string(next.price_minor/100);
            const std::string eligible=!wallet ? "账本状态暂不能核实。" :
                (wallet->reputation<next.reputation_threshold ? "当前江湖声望未达门槛。" :
                 wallet->minor<next.price_minor ? "声望已达门槛，但银两不足。" : "当前满足声望与银两条件。");
            output.success("宅地 "+std::to_string(next.land_id)+"："+w+"×"+w+" → "+nw+"×"+nw+
                "，中心不变。候选角点 ("+std::to_string(next.next_x0)+","+std::to_string(next.next_z0)+
                ") 至 ("+std::to_string(next.next_x0+static_cast<int>(next.next_width)-1)+","+
                std::to_string(next.next_z0+static_cast<int>(next.next_width)-1)+")。需声望 "+threshold+
                "（不会扣声望）与 "+fee+" 银两。"+eligible+
                "仅核验，不预留、不扩建、不扣费。");
        } catch (...) {output.error(denied);}
    }

    const EwExpansionWorldApi* landOriginalStore() noexcept {
        const EmServiceRequest req{sizeof(req),EM_STRUCT_VERSION,
            {EW_EXPANSION_JOURNAL_SERVICE,sizeof(EW_EXPANSION_JOURNAL_SERVICE)-1,0},
            EW_EXPANSION_JOURNAL_MAJOR,EW_EXPANSION_JOURNAL_MINOR,0,0};
        EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
        if(host.queryService(req,ref)!=EM_OK||!ref.generation||!ref.table||ref.table_size<sizeof(EwExpansionWorldApi))return nullptr;
        const auto* table=static_cast<const EwExpansionWorldApi*>(ref.table);
        return table->struct_size==sizeof(*table)&&table->struct_version==EW_EXPANSION_JOURNAL_VERSION&&
            table->api_major==EW_EXPANSION_JOURNAL_MAJOR&&table->operate?table:nullptr;
    }
    const EcExpansionFareApi* landEscrowStore() noexcept {
        const EmServiceRequest req{sizeof(req),EM_STRUCT_VERSION,
            {EC_EXPANSION_FARE_SERVICE,sizeof(EC_EXPANSION_FARE_SERVICE)-1,0},
            EC_EXPANSION_FARE_MAJOR,EC_EXPANSION_FARE_MINOR,0,0};
        EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
        if(host.queryService(req,ref)!=EM_OK||!ref.generation||!ref.table||ref.table_size<sizeof(EcExpansionFareApi))return nullptr;
        const auto* table=static_cast<const EcExpansionFareApi*>(ref.table);
        return table->struct_size==sizeof(*table)&&table->struct_version==EC_EXPANSION_FARE_VERSION&&
            table->api_major==EC_EXPANSION_FARE_MAJOR&&table->operate?table:nullptr;
    }
    bool paidLandScope(Player& player,const WorldTravelSession& who) {
        if(!active.load(std::memory_order_acquire)||!host.onBoundThread()||!who.generation||
           expansionPaidOptIn.empty()||player.isSimulated()||!player.isPlayerInitialized()||
           !player.isInWorld()||!hasVerifiedTravelSave(player,expansionStorage,expansionMarker)||
           !matchesMarkerFile(expansionPaidOptIn,expansionMarker)||!landOriginalStore()||!landEscrowStore())return false;
        const auto fresh=actor(player);
        return fresh&&sameTravelSession(who,*fresh);
    }
    std::optional<EwLandExpansionQuery> paidLandFeet(Player& player,const WorldTravelSession& who) {
        if(!paidLandScope(player,who)||!readyForFreeTravel(player))return {};
        const auto feet=player.getFeetPos();
        if(!std::isfinite(feet.x)||!std::isfinite(feet.y)||!std::isfinite(feet.z)||
           std::abs(feet.x)>roamLimit||std::abs(feet.z)>roamLimit||std::abs(feet.y)>2046)return {};
        return EwLandExpansionQuery{sizeof(EwLandExpansionQuery),EW_LAND_EXPANSION_VERSION,who.id,
            {instance,0,static_cast<int32_t>(std::floor(feet.x)),static_cast<int32_t>(std::floor(feet.y)),
                        static_cast<int32_t>(std::floor(feet.z))}};
    }
    world_expansion::NativeExpansionBridge paidLandBridge(Player& player,const WorldTravelSession& who,
            const EcNativePlayerIdentity* identity,const EcNativeIngressApi* ingress,bool explicitConsent) {
        return {
            [this,&player,who](const world_expansion::OwnerKey& k) {
                return equalId(k.owner,who.id)&&equalId(k.save,instance)&&paidLandScope(player,who);
            },
            [this,&player,who]{return paidLandFeet(player,who);},
            [this,&player,who](const EwLandExpansionCandidate& geometry) {
                return equalId(geometry.owner,who.id)&&equalId(geometry.world_instance,instance)&&
                    paidLandScope(player,who)&&inspectExpansionGeometry(player,geometry);
            },
            [this,&player,who](const EwExpansionWorldRequest& q,EwExpansionWorldProof& out)->EcStatus {
                if(!paidLandScope(player,who)||!equalId(q.owner,who.id)||!equalId(q.save,instance))return EC_DENIED;
                if(const auto* api=landOriginalStore())return api->operate(&q,&out);
                return EC_NOT_READY;
            },
            [this,&player,who,identity,ingress](EcExpansionFareRequest& q,EcExpansionFareProof& out)->EcStatus {
                if(!identity||!ingress||!paidLandScope(player,who)||!equalId(q.owner,who.id)||!equalId(q.save,instance))
                    return EC_DENIED;
                q.player=*identity;q.session=who.generation;
                if(const auto* api=landEscrowStore())return api->operate(ingress->bridge_nonce,&q,&out);
                return EC_NOT_READY;
            },explicitConsent};
    }

    void claimFirst(CommandOrigin const& origin,CommandOutput& output) {
        try {
            if (!active.load(std::memory_order_acquire) ||
                !host.onBoundThread() || !claims || (!instance.high && !instance.low) ||
                origin.getOriginType()!=CommandOriginType::Player) {
                output.error("此处未开放首块宅地申领。");
                return;
            }
            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch) { output.error("宅地服务暂不可用。"); return; }
            auto* entity=origin.getEntity();
            if (!entity || !entity->isPlayer()) { output.error("请从已认证的玩家会话申领。"); return; }
            auto& player=static_cast<Player&>(*entity);
            if (!isBoundSave(player) || !player.isInWorld() || !player.isAlive() ||
                (player.getPlayerGameType()!=GameType::Survival &&
                 player.getPlayerGameType()!=GameType::Adventure)) {
                output.error("请在获准的隔离存档内以生存或冒险模式申领。");
                return;
            }
            const auto live=actor(player);
            const auto* api=findPolicy(host);
            if (!live || !api || !api->observe) { output.error("宅地服务暂不可用。"); return; }

            const auto& feet=player.getPosition();
            if (!std::isfinite(feet.x) || !std::isfinite(feet.y) || !std::isfinite(feet.z) ||
                feet.x < -EW_COORDINATE_LIMIT || feet.x >= EW_COORDINATE_LIMIT ||
                feet.z < -EW_COORDINATE_LIMIT || feet.z >= EW_COORDINATE_LIMIT) {
                output.error("当前位置不在可核验的范围。");
                return;
            }
            const auto& source=player.getDimensionBlockSourceConst();
            if (feet.y < source.getMinHeight() || feet.y >= source.getMaxHeight()) {
                output.error("当前位置高度不在可核验的范围。");
                return;
            }
            // Use floor, not truncation toward zero, for negative coordinates.
            const PlotCenter center{static_cast<int>(player.getDimensionId()),
                                    static_cast<int>(std::floor(feet.x)),
                                    static_cast<int>(std::floor(feet.z))};
            if (!claims->permits(center) ||
                (publicTerrain && publicTerrain->intersects({center.dimension,center.x-plotHalf,center.z-plotHalf,
                    center.x+plotHalf,center.z+plotHalf})) ||
                std::any_of(landings.begin(),landings.end(),
                [&](const auto& landing) { return landing && landing->intersects(center); })) {
                output.error("请站在已核验的宅地中心；有禁区重叠的地块不能申领。");
                return;
            }
            const int y=static_cast<int>(std::floor(feet.y));
            const BlockPos min{center.x-plotHalf,y,center.z-plotHalf};
            const BlockPos max{center.x+plotHalf,y,center.z+plotHalf};
            // Pass the outer edge so neither a closed nor half-open chunk
            // query can omit the last plot column. At an aligned edge this
            // can conservatively require one extra neighboring chunk.
            // This is not operator verification of border/reservations.
            if (!source.areChunksFullyLoaded(min,max)) {
                output.error("宅地覆盖的区块尚未全部载入，请稍后再试。");
                return;
            }
            const auto id=issue();
            if (!id.high && !id.low) { output.error("宅地请求未能生成。"); return; }
            EwObservation event{};
            event.struct_size=sizeof(event);
            event.struct_version=EW_NATIVE_STRUCT_VERSION;
            event.operation=EW_OBS_FIRST_LAND;
            event.flags=EW_CHECKED_AREA;
            event.actor=live->id;
            event.event_id=id;
            event.position={instance,center.dimension,center.x,y,center.z};
            event.unix_ms=std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            const auto result=api->observe(&event);
            if (result==EC_OK) output.success("首块宅地已免费登记，使用 /ecore native invoke world land 查看。");
            else if (result==EC_CONFLICT) output.error("宅地与已登记地块重叠，未建立新宅地。");
            else if (result==EC_UNSUPPORTED || result==EC_LIMIT_EXCEEDED)
                output.error("首块免费宅地已申领；本入口不处理额外地块或扩建。");
            else output.error("宅地未确认登记。");
        } catch (...) { output.error("宅地未确认登记。"); }
    }

    void renderParticlePreview(CommandOrigin const& origin,CommandOutput& output) noexcept {
        try {
            if (!active.load(std::memory_order_acquire) || !host.onBoundThread() ||
                !particlePreview.available() || (!instance.low && !instance.high) ||
                origin.getOriginType()!=CommandOriginType::Player) {
                output.error("此处未开放个人风华预览。");return;
            }
            auto dispatch=host.guardTrustedDispatch();
            auto* entity=origin.getEntity();
            if (!dispatch || !entity || !entity->isPlayer()) {
                output.error("个人风华预览需要已认证的玩家会话。");return;
            }
            auto& player=*static_cast<Player*>(entity);
            if (player.isSimulated() || !player.isAlive() || !player.isInWorld() ||
                !isBoundSave(player) || (player.getPlayerGameType()!=GameType::Survival &&
                                         player.getPlayerGameType()!=GameType::Adventure)) {
                output.error("请在已获准的隔离存档内以生存或冒险模式预览。");return;
            }
            const auto session=actor(player);
            if (!session || !session->generation) {
                output.error("个人风华预览需要已认证的玩家会话。");return;
            }
            switch (particlePreview.request(host,player,session->id)) {
                case personal_particle::Result::Requested:
                    output.success("已向你发送单次风华预览，不会解锁、装备或向其他玩家显示。");break;
                case personal_particle::Result::Busy:
                    output.error("预览次数受限，请稍后再试。");break;
                case personal_particle::Result::LowTps:
                    output.error("当前没有稳定的区块节拍，预览已跳过。");break;
                case personal_particle::Result::Location:
                    output.error("请在明亮开阔的主世界面向无障碍的空气再试。");break;
                case personal_particle::Result::Disabled:
                    output.error("此处未配置获准的风华资源或预览已关闭。");break;
            }
        } catch (...) { output.error("个人风华预览不受支持。"); }
    }

    void openNoticeBoard(ll::event::PlayerInteractBlockEvent& event) noexcept {
        if (!active.load(std::memory_order_acquire) || event.isCancelled() || !host.onBoundThread()) return;
        try {
            if (!noticeBoard || (!instance.low && !instance.high)) return;
            const auto& position=event.blockPos();
            const auto& board=noticeBoard->position;
            if (position.x!=board.x || position.y!=board.y || position.z!=board.z) return;
            auto& player=event.self();
            if (player.isSimulated() || !player.isInWorld() || !player.isAlive() ||
                player.isSneaking() || !event.item().isNull() || !isBoundSave(player) ||
                static_cast<int>(player.getDimensionId())!=noticeBoard->dimension ||
                (player.getPlayerGameType()!=GameType::Survival &&
                 player.getPlayerGameType()!=GameType::Adventure)) return;
            const auto& feet=player.getPosition();
            const double dx=static_cast<double>(feet.x)-board.x-0.5;
            const double dy=static_cast<double>(feet.y)-board.y-0.5;
            const double dz=static_cast<double>(feet.z)-board.z-0.5;
            const double distance=dx*dx+dy*dy+dz*dz;
            if (!std::isfinite(distance) || distance>36.0) return;
            const auto& source=player.getDimensionBlockSourceConst();
            if (position.y<source.getMinHeight() || position.y>=source.getMaxHeight() ||
                !source.getChunkAt(position) || source.getBlock(position).getTypeName()!=lecternType) return;
            if (const auto hit=event.block(); hit && hit->getTypeName()!=lecternType) return;

            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch) return;
            const auto playerSession=actor(player);
            if (!playerSession || !playerSession->generation) return;
            const auto now=std::chrono::steady_clock::now();
            const auto sameSession=std::find_if(recentNotices.begin(),recentNotices.end(),
                [&](const RecentSessionAction& recent) {
                    return recent.until>now && recent.session.generation==playerSession->generation &&
                        recent.session.id.low==playerSession->id.low && recent.session.id.high==playerSession->id.high;
                });
            // One validated gesture may be emitted more than once by the engine.
            // Preserve the first form rather than also opening the vanilla lectern.
            if (sameSession!=recentNotices.end()) {
                if (handbook::readApi(host)) event.cancel();
                return;
            }
            // All board gestures lead to the same Published Content service as
            // the command. No sign/book text, block-entity NBT or user-supplied key.
            if (!handbook::home(host,player)) return;
            auto oldest=std::min_element(recentNotices.begin(),recentNotices.end(),
                [](const RecentSessionAction& a,const RecentSessionAction& b) { return a.until<b.until; });
            *oldest={*playerSession,now+noticeRepeatWindow};
            event.cancel();
        } catch (...) { /* Optional read-only view fails without disrupting vanilla. */ }
    }

    bool allowed(const EwNativeApi& api,EcPlayerId id,int dimension,
                 std::uint32_t action,const BlockPos& target) const {
        EwPolicyQuery query{};
        query.struct_size=sizeof(query);
        query.struct_version=EW_NATIVE_STRUCT_VERSION;
        query.action=action;
        query.actor=id;
        query.at={instance,dimension,target.x,target.y,target.z};
        return api.check(&query)==EC_OK;
    }

    void protectionNotice(Player& player,const char* message) noexcept {
        try {
            const auto who=actor(player);
            if (!who) return;
            const auto now=std::chrono::steady_clock::now();
            ProtectionHint* free=nullptr;
            for (auto& slot:recentProtectionHints) {
                if (slot.after>now && equalId(who->id,slot.player)) return;
                if (slot.after<=now && !free) free=&slot;
            }
            if (!free) return; // A flood may suppress hints; no policy decisions depend on a hint.
            *free={who->id,now+std::chrono::seconds(2)};
            player.sendMessage(message);
        } catch (...) {}
    }

    void enforceUse(ll::event::PlayerInteractBlockEvent& event) noexcept {
        if (!active.load(std::memory_order_acquire) || event.isCancelled() ||
            !host.onBoundThread() || (!containerProtection && !fixtureProtection)) return;
        bool matched=false;
        try {
            auto& player=event.self();
            if (!isBoundSave(player)) return;
            matched=true;
            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch) { event.cancel(); return; }
            if (fixtureProtection) {
                const auto proof=fixtures::inspect(player.getDimensionBlockSourceConst(),
                    event.blockPos(),event.block().as_ptr());
                if (proof.evidence!=fixtures::Evidence::NotFixture) {
                    const auto session=actor(player);
                    const auto* policy=findPolicy(host);
                    const auto dimension=static_cast<int>(player.getDimensionId());
                    const auto action=proof.family==fixtures::Family::Bed ? EW_BED :
                        proof.family==fixtures::Family::Door ? EW_DOOR : EW_REDSTONE;
                    // Never authorize the explosive bed-use branch. This is a
                    // restriction on the click, not a blast-protection claim.
                    const bool bedAllowed=proof.family!=fixtures::Family::Bed ||
                        (dimension==0 && player.getDimension().mayRespawnViaBed());
                    if (proof.evidence!=fixtures::Evidence::Verified || !session || !session->generation ||
                        !policy || (!instance.low && !instance.high) ||
                        !player.isInWorld() || player.isSimulatedPlayer() || !bedAllowed ||
                        std::any_of(proof.cells.begin(),proof.cells.begin()+proof.count,
                            [&](const BlockPos& at) {return !allowed(*policy,session->id,dimension,action,at);})) {
                        event.cancel();
                        protectionNotice(player,"此设施当前无法使用。请确认操作范围和维度后再试。");
                    }
                    return;
                }
            }
            if (!containerProtection) return;
            const auto footprint=inspectWorldContainer(player.getDimensionBlockSourceConst(),
                event.blockPos(),event.block().as_ptr());
            if (footprint.evidence==ContainerEvidence::NotStorage) return;
            const auto actorSession=actor(player);
            const auto* api=findPolicy(host);
            const auto dimension=static_cast<int>(player.getDimensionId());
            if (footprint.evidence!=ContainerEvidence::Verified || !actorSession || !api ||
                (!instance.low && !instance.high) ||
                std::any_of(footprint.cells.begin(),footprint.cells.begin()+footprint.count,
                    [&](const BlockPos& at) {return !allowed(*api,actorSession->id,dimension,EW_OPEN,at);})) {
                event.cancel();
                protectionNotice(player,"无法确认你有权操作该箱柜的全部格子。建造授权不等于箱柜权限；物品未移交。");
            }
        } catch (...) { if (matched) event.cancel(); }
    }

    template<class Event>
    void enforce(Event& event,uint32_t action) noexcept {
        if (!active.load(std::memory_order_acquire) || event.isCancelled() || !host.onBoundThread()) return;
        // These two LL engine gameplay events run on the game thread. Without
        // that thread we cannot safely identify the save; do not make a broad
        // cancellation decision affecting another world.
        bool matched=false;
        try {
            auto& player=event.self();
            if (!isBoundSave(player)) return; // Never affect a different world.
            matched=true;
            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch || (!instance.low && !instance.high)) { event.cancel(); return; }
            const auto live=actor(player);
            const auto* api=findPolicy(host);
            if (!live || !api) { event.cancel(); return; }
            const auto& target=event.pos();
            const auto dimension=static_cast<int>(player.getDimensionId());
            const auto isPublic=[&](const BlockPos& at) {
                return publicTerrain && publicTerrain->contains(dimension,at.x,at.z);
            };
            if (isPublic(target) || !allowed(*api,live->id,dimension,action,target)) {
                event.cancel();
                protectionNotice(player,"这里不允许本次建造操作。请在居所表单核对你自己的宅地边界与授权。");
                return;
            }
            if (action==EW_BREAK && fixtureProtection) {
                const auto proof=fixtures::inspect(player.getDimensionBlockSourceConst(),target);
                if (proof.evidence==fixtures::Evidence::Uncertain ||
                    (proof.evidence==fixtures::Evidence::Verified && proof.count==2 &&
                     (isPublic(proof.cells[1]) || !allowed(*api,live->id,dimension,EW_BREAK,proof.cells[1])))) {
                    event.cancel();
                    protectionNotice(player,"无法核验整个设施的操作权限，两部分都须在允许范围内。");
                    return;
                }
            }
            if (action==EW_BREAK && containerProtection) {
                const auto footprint=inspectWorldContainer(player.getDimensionBlockSourceConst(),target);
                if (footprint.evidence==ContainerEvidence::NotStorage) return;
                // Breaking a chest is also a path to its contents. Build rights
                // alone do not grant access to either half of that inventory.
                if (footprint.evidence!=ContainerEvidence::Verified ||
                    std::any_of(footprint.cells.begin(),footprint.cells.begin()+footprint.count,
                        [&](const BlockPos& at) {return isPublic(at) || !allowed(*api,live->id,dimension,EW_TAKE,at);})) {
                    event.cancel();
                    protectionNotice(player,"无法确认你有权操作该箱柜的全部格子。建造授权不等于箱柜权限；物品未移交。");
                }
            }
        } catch (...) { if (matched) event.cancel(); }
    }
};

WorldValidation::WorldValidation(eternal::host::Host& host,eternal::host::LogSink log,ResolveActor actor,
                                 IssueRequest issue,OpenNpcPanel openNpcBank,
                                 OpenNpcPanel openNpcInn,OpenNpcPanel openNpcCommissions,
                                 OpenNpcPanel openNpcMarket,OpenNpcPanel openNpcStalls,
          OpenNpcPanel openNpcReputation,OpenNpcPanel openNpcFenghua)
    : state_(std::make_shared<State>(host,std::move(log),std::move(actor),std::move(issue),
                                     std::move(openNpcBank),std::move(openNpcInn),std::move(openNpcCommissions),
                                     std::move(openNpcMarket),std::move(openNpcStalls),std::move(openNpcReputation),std::move(openNpcFenghua))) {}
WorldValidation::~WorldValidation() { disable(); }
void WorldValidation::disable() noexcept {
    state_->runtimeMotd.revoke();
    state_->serviceNpc.disable();
    state_->travel.disable();
    state_->duel.disable();
    state_->explosions.disable();
    state_->fire.disable();
    state_->automation.disable();
    state_->maintenance.disable();
    state_->deathLog.disable();
    state_->remains.disable();
    state_->cleanupPreview.disable();
    state_->active.store(false,std::memory_order_release);
}
std::optional<EcId128> WorldValidation::fenghuaWorld(Level& level) noexcept {
    try {
        auto& s=*state_;
        if(!s.active.load(std::memory_order_acquire)||!s.host.onBoundThread()||s.level!=&level||
           (!s.instance.low&&!s.instance.high)||s.acquisitionStorage.empty())return {};
        auto live=ll::service::getLevel();
        if(!live || &*live!=&level || level.getLevelStorage().getFullPath().value!=s.rawStorage||
           !matchesMarkerFile(s.fenghuaOptIn,s.acquisitionInstance)||
           !matchesMarker(s.acquisitionStorage,s.acquisitionInstance))return {};
        return s.instance;
    }catch(...){return {};}
}
std::optional<EcId128> WorldValidation::consignmentExpiryWorld(Level& level) noexcept {
    try {
        auto& s=*state_;
        if(!s.active.load(std::memory_order_acquire)||!s.host.onBoundThread()||s.level!=&level||
           (s.instance.low==0&&s.instance.high==0)||s.acquisitionStorage.empty())return {};
        const auto live=ll::service::getLevel();
        const auto current=level.getLevelStorage().getFullPath().value;
        if(!live||&*live!=&level||current!=s.rawStorage||
           !fs::equivalent(s.acquisitionStorage,fs::canonical(fs::u8path(current))))return {};
        if(fs::symlink_status(s.consignmentExpiryOptIn).type()!=fs::file_type::regular||
           !matchesMarkerFile(s.consignmentExpiryOptIn,s.acquisitionInstance)||
           !matchesMarker(s.acquisitionStorage,s.acquisitionInstance))return {};
        return s.instance;
    }catch(...){return {};}
}
std::optional<EcId128> WorldValidation::acquisitionWorld(Player& player) noexcept {
    try {
        auto& s=*state_;
        if(!s.active.load(std::memory_order_acquire)||!s.host.onBoundThread()||
           (s.instance.low==0&&s.instance.high==0)||s.acquisitionStorage.empty()||
           !player.isInWorld()||!player.isAlive()||!s.actor(player)||
           !s.hasVerifiedTravelSave(player,s.acquisitionStorage,s.acquisitionInstance))return {};
        const auto marker=s.acquisitionStorage/".eternalworld-acquisition-validation-id";
        if(fs::symlink_status(marker).type()!=fs::file_type::regular||
           fs::symlink_status(s.acquisitionOptIn).type()!=fs::file_type::regular||
           !matchesMarkerFile(marker,s.acquisitionInstance)||
           !matchesMarkerFile(s.acquisitionOptIn,s.acquisitionInstance))return {};
        return s.instance;
    }catch(...){return {};}
}
bool WorldValidation::openPublicStation(Player& player,std::function<bool(Player&)> session,std::function<void(Player&)> arrived,std::function<bool(Player&)> back) noexcept {
    try { return state_ && state_->openStation(player,std::move(session),state_,false,std::move(arrived),std::move(back)); }
    catch (...) {return false;}
}

std::optional<PrivateHomeLease> WorldValidation::privateHomeLease(Player& player) noexcept {
    try {
        auto& state=*state_;
        if (!state.active.load(std::memory_order_acquire) || !state.host.onBoundThread() ||
            !state.homeMarkEnabled || (!state.instance.low && !state.instance.high) ||
            !player.isInWorld() || !player.isAlive() || !state.isBoundSave(player) ||
            !state.actor(player)) return {};
        std::uint64_t provider{};
        if (!findPolicy(state.host,&provider) || !provider) return {};
        return PrivateHomeLease{state.instance,provider};
    } catch (...) { return {}; }
}
bool WorldValidation::ordinaryHomeAvailable(Player& player) noexcept {
    try {
        auto& state=*state_;
        return state.ordinaryGate(player) && state.homeWallet() && state.ordinaryHomeApi();
    } catch (...) {return false;}
}
void WorldValidation::visitOrdinaryHome(Player& player,uint32_t slot,EcRequestId revision,
                                       const EcNativePlayerIdentity& identity,const EcNativeIngressApi& ingress) noexcept {
    state_->goToOrdinaryHome(player,slot,revision,identity,ingress);
}
std::string WorldValidation::ordinaryHomeOrder(Player& player,const EcNativePlayerIdentity& identity,
    const EcNativeIngressApi& ingress,EcId128 order,bool release) noexcept {
    try {return state_->checkHomeOrder(player,identity,ingress,order,release);}
    catch (...) {return {};}
}
std::optional<world_expansion::Approved> WorldValidation::landExpansionOffer(Player& player) {
    try {
        auto& s=*state_;
        auto guard=s.host.guardTrustedDispatch();
        if(!guard)return {};
        const auto who=s.actor(player);
        if(!who||!s.paidLandScope(player,*who))return {};
        const auto order=s.issue();
        if(!world_expansion::present(order))return {};
        return s.paidLandBridge(player,*who,nullptr,nullptr,false).newQuote({who->id,s.instance,order});
    } catch (...) {return {};}
}
void WorldValidation::buyLandExpansion(Player& player,const world_expansion::Approved& approved,
        const EcNativePlayerIdentity& identity,const EcNativeIngressApi& ingress) noexcept {
    try {
        auto& s=*state_;
        auto guard=s.host.guardTrustedDispatch();
        const auto who=s.actor(player);
        if(!guard||!who||!s.paidLandScope(player,*who))return;
        const auto key=State::orderText(approved.terms.original.order);
        const auto native=s.paidLandBridge(player,*who,&identity,&ingress,true);
        const auto callbacks=native.callbacks();
        const world_expansion::Recovery workflow(callbacks);
        if(workflow.reserve(approved)!=world_expansion::Outcome::Reserved) {
            s.notifyTravelSession(*who,"扩建未得到完整确认。若已有原单，请用 /ecore land-expansion-order "+key+" 核验。");
            return;
        }
        const auto result=workflow.settleConfirmed(approved);
        s.notifyTravelSession(*who,result==world_expansion::Outcome::Settled ?
            "已扩建且原单结算，未扣声望。原单："+key :
            "扩建原单待核对："+key+"。请查询精确原单；不会自动重扣或退款。");
    } catch (...) {}
}
std::string WorldValidation::landExpansionOrder(Player& player,const EcNativePlayerIdentity& identity,
        const EcNativeIngressApi& ingress,EcId128 order,uint32_t action) noexcept {
    using namespace world_expansion;
    try {
        auto& s=*state_;
        auto guard=s.host.guardTrustedDispatch();
        const auto who=s.actor(player);
        if(!guard||!who||!s.paidLandScope(player,*who)||action>2||(action&&!present(order)))return {};
        const auto native=s.paidLandBridge(player,*who,&identity,&ingress,action==1);
        const auto callbacks=native.callbacks();
        const Recovery workflow(callbacks);
        const OwnerKey k{who->id,s.instance,order};
        if(action==1) {
            const auto result=workflow.recoverExplicitly(k);
            if(result==Outcome::Settled)return "实地扩建和原账单均已确认："+State::orderText(order);
            if(result==Outcome::Cancelled)return "该原单已关闭："+State::orderText(order);
            return "原单仍待核对。未确认新的扣费或地籍变更："+State::orderText(order);
        }
        if(action==2) {
            const auto result=workflow.cancelExplicitly(k);
            if(result==Outcome::Cancelled)return "已确认该原单未开始扩建且钱包已关闭："+State::orderText(order);
            return "这笔原单未确认关闭；已开始或结果不明时不会退款："+State::orderText(order);
        }
        const auto original=native.worldStatus(k);
        if(!original.authoritative)return {};
        if(!original.row)return "没有查到本人该路由的原单。";
        const auto& r=*original.row;
        const auto text=State::orderText(r.terms.original.order);
        const auto paid=native.walletStatus(r.terms.original);
        if(!paid.authoritative||(paid.row&&!same(paid.row->terms,r.terms)))
            return "原单 "+text+"：钱包或地籍待核对。";
        if(r.phase==WorldPhase::Settled&&paid.row&&paid.row->phase==WalletPhase::Captured&&
           equal(r.captureProof,paid.row->finalProof)&&equal(r.hold,paid.row->hold)&&equal(r.attempt,paid.row->attempt))
            return "原单 "+text+"：已核验扩建并结算。未扣声望。";
        if(r.phase==WorldPhase::Cancelled&&paid.row&&
           (paid.row->phase==WalletPhase::Void||paid.row->phase==WalletPhase::Released)&&equal(r.cancelProof,paid.row->finalProof))
            return "原单 "+text+"：未扩建，钱包已确认关闭。";
        return "原单 "+text+"：尚未结清。可用 /ecore land-expansion-order resume "+text+
            " 继续核对；未开始的原单可以用 cancel 关闭。";
    } catch (...) {return {};}
}

void WorldValidation::configureLandInspection(ReadLandWallet read) {
    state_->readExpansionWallet=std::move(read);
}

void WorldValidation::configurePaidTravel(PairAuthenticate authenticate) {
    auto& s=*state_;
    s.pairAuthenticate=std::move(authenticate);
    const auto access=std::weak_ptr<State>(state_);
    s.travel.configurePaid(
        [access] {
            try {
                const auto current=access.lock();
                return current && current->pairAuthenticate && current->travelJournalSave &&
                    !current->paidPairOptIn.empty() && current->pairWallet() &&
                    matchesMarkerFile(current->paidPairOptIn,current->travelJournalSave->marker);
            } catch (...) {return false;}
        },
        [access](Player& a,Player& b) {
            try {
                const auto state=access.lock();
                if (!state) return false;
                const auto from=state->actor(a),to=state->actor(b);
                return from && to && state->inspectPairLanding(a,b,*from,*to).has_value();
            } catch (...) {return false;}
        },
        [access](Player& a,Player& b,const TravelValidation::PaidHandoff& handoff) {
            if (const auto state=access.lock();state && state->pairAuthenticate) {
                state->pairAuthenticate(a,b,[&](const EcNativePlayerIdentity& from,const EcNativePlayerIdentity& to,
                                               const EcNativeIngressApi& ingress) {
                    state->goWithPair(a,b,handoff,from,to,ingress);
                });
            }
        });
}
std::string WorldValidation::pairFareOrder(Player& player,const EcNativePlayerIdentity& identity,
        const EcNativeIngressApi& ingress,EcId128 order,bool release) noexcept {
    try {return state_->checkPairOrder(player,identity,ingress,order,release);}
    catch (...) {return {};}
}

std::optional<EcId128> WorldValidation::roamFareOffer(Player& player) noexcept {
    try {
        auto& s=*state_;
        auto dispatch=s.host.guardTrustedDispatch();
        if (!dispatch || !s.roamScope(player) || !s.roamWallet() ||
            !s.actor(player) || !readyForFreeTravel(player)) return {};
        return s.instance;
    } catch (...) {return {};}
}
void WorldValidation::roam(Player& player,EcId128 world,const EcNativePlayerIdentity& identity,
                           const EcNativeIngressApi& ingress) noexcept {
    state_->goRoaming(player,world,identity,ingress);
}
std::string WorldValidation::roamFareOrder(Player& player,const EcNativePlayerIdentity& identity,
        const EcNativeIngressApi& ingress,EcId128 order,bool release) noexcept {
    try {return state_->checkRoamOrder(player,identity,ingress,order,release);}
    catch (...) {return {};}
}

std::pair<bool,std::string> WorldValidation::remoteFare(Player& player,std::string_view command,
    const EcNativePlayerIdentity& identity,const EcNativeIngressApi& ingress) noexcept {
    try{return state_->remoteCommand(player,command,identity,ingress);}
    catch(...){return {false,"远方地标结果未确认。请先用 /ecore remote-landmark order 核验本人原单。"};}
}

std::optional<DeathFareOffer> WorldValidation::deathFareOffer(Player& player) noexcept {
    try {
        auto& state=*state_;
        auto dispatch=state.host.guardTrustedDispatch();
        if (!dispatch || !state.deathFareGate(player) || !state.deathWallet()) return {};
        const auto who=state.actor(player);
        if (!who) return {};
        const auto landing=state.eligibleDeathLanding(player,*who);
        if (!landing) return {};
        return DeathFareOffer{landing->value.at.world_instance,landing->value.original_death,
                              landing->value.observed_at_unix_ms};
    } catch (...) {return {};}
}
void WorldValidation::returnToDeath(Player& player,const DeathFareOffer& offer,const EcNativePlayerIdentity& identity,
                                     const EcNativeIngressApi& ingress) noexcept {
    state_->goToDeathOriginal(player,offer,identity,ingress);
}
std::string WorldValidation::deathFareOrder(Player& player,const EcNativePlayerIdentity& identity,
    const EcNativeIngressApi& ingress,EcId128 order,bool release) noexcept {
    try {return state_->checkDeathOrder(player,identity,ingress,order,release);}
    catch (...) {return {};}
}
bool WorldValidation::publicHomesAvailable(Player& player) noexcept {
    try {
        auto& state=*state_;
        return state.publicHomesAllowed(player) && state.publicHomeApi();
    } catch (...) {return false;}
}
EcStatus WorldValidation::inspectPrivateHomeSlot(Player& player,uint32_t slot,EcRequestId revision) noexcept {
    return privateHomeSlot(player,slot,revision,false);
}
EcStatus WorldValidation::publishHomeSlot(Player& player,uint32_t slot,EcRequestId revision) noexcept {
    return privateHomeSlot(player,slot,revision,true);
}
EcStatus WorldValidation::privateHomeSlot(Player& player,uint32_t slot,EcRequestId revision,bool publish) noexcept {
    try {
        const auto scope=privateHomeLease(player);
        if (!scope || slot<1 || slot>4 || (!revision.low && !revision.high)) return EC_DENIED;
        auto& state=*state_;
        auto dispatch=state.host.guardTrustedDispatch();
        if (!dispatch || (publish && !publicHomesAvailable(player))) return EC_NOT_READY;
        const auto session=state.actor(player);
        if (!session || (player.getPlayerGameType()!=GameType::Survival &&
                         player.getPlayerGameType()!=GameType::Adventure)) return EC_DENIED;
        const EmServiceRequest lookup{sizeof(lookup),EM_STRUCT_VERSION,
            {EW_HOME_INSPECTION_SERVICE,sizeof(EW_HOME_INSPECTION_SERVICE)-1,0},
            EW_HOME_INSPECTION_MAJOR,EW_HOME_INSPECTION_MINOR,0,0};
        EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
        if (state.host.queryService(lookup,ref)!=EM_OK || !ref.table ||
            ref.table_size<sizeof(EwHomeInspectionApi)) return EC_NOT_READY;
        const auto* api=static_cast<const EwHomeInspectionApi*>(ref.table);
        if (api->struct_size<sizeof(*api) || api->struct_size>ref.table_size ||
            api->struct_version!=EW_HOME_INSPECTION_VERSION ||
            api->api_major!=EW_HOME_INSPECTION_MAJOR || !api->resolve) return EC_ABI_MISMATCH;
        const EwPrivateHomeQuery query{sizeof(query),EW_HOME_INSPECTION_VERSION,
            session->id,scope->world,revision,slot,0};
        EwPrivateHomeLocation first{sizeof(first),EW_HOME_INSPECTION_VERSION,{},0};
        const auto status=api->resolve(&query,&first);
        if (status!=EC_OK) return status;
        const auto& pos=first.candidate;
        if (first.struct_size!=sizeof(first) || first.struct_version!=EW_HOME_INSPECTION_VERSION ||
            first.reserved || pos.world_instance.low!=scope->world.low ||
            pos.world_instance.high!=scope->world.high || !state.isBoundSave(player))
            return EC_DENIED;
        if (!inspectPrivateHomeLanding(player,pos.dimension,BlockPos{pos.x,pos.y,pos.z}))
            return EC_NOT_READY;
        // Use the service and candidate only in this dispatch. A second
        // lookup fences a changed mark or land grant while reading the scene.
        EwPrivateHomeLocation rechecked{sizeof(rechecked),EW_HOME_INSPECTION_VERSION,{},0};
        const auto rc=api->resolve(&query,&rechecked);
        if (rc!=EC_OK) return rc;
        const auto& after=rechecked.candidate;
        if (rechecked.struct_size!=sizeof(rechecked) || rechecked.struct_version!=EW_HOME_INSPECTION_VERSION ||
            rechecked.reserved || after.world_instance.low!=pos.world_instance.low ||
            after.world_instance.high!=pos.world_instance.high || after.dimension!=pos.dimension ||
            after.x!=pos.x || after.y!=pos.y || after.z!=pos.z) return EC_CONFLICT;
        if (!state.isBoundSave(player) || static_cast<int>(player.getDimensionId())!=pos.dimension)
            return EC_NOT_READY;
        if (!publish) return EC_OK; // Inspection never reveals a coordinate.
        const auto auth=state.actor(player);
        std::uint64_t currentProvider{};
        const auto* policy=findPolicy(state.host,&currentProvider);
        if (!auth || !sameTravelSession(*session,*auth) || !policy || !policy->observe ||
            currentProvider!=scope->providerGeneration || !publicHomesAvailable(player) ||
            !inspectPrivateHomeLanding(player,pos.dimension,BlockPos{pos.x,pos.y,pos.z})) return EC_NOT_READY;
        const auto key=state.issue();
        if (!key.low && !key.high) return EC_NOT_READY;
        EwObservation change{};
        change.struct_size=sizeof(change);
        change.struct_version=EW_NATIVE_STRUCT_VERSION;
        change.operation=EW_OBS_SHARE_HOME;
        change.flags=EW_SHARE_CONFIRMED;
        change.actor=auth->id;
        change.event_id=key;
        change.position=pos;
        change.unix_ms=std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        change.home_slot=slot;
        change.home_revision=revision;
        return policy->observe(&change);
    } catch (...) {return EC_INTERNAL_ERROR;}
}

void WorldValidation::onTravelTick(Level& level) noexcept {
    auto& state=*state_;
    state.travel.onTick(level);
    state.deathLog.onTick(level);
    state.remains.onTick(level);
    state.cleanupPreview.onTick(level,state.remains);
    // Always give an off-thread disable an opportunity to restore while a
    // live bound game thread exists, even when the World gate is now closed.
    state.runtimeMotd.tick(level,[&] {
        return state.active.load(std::memory_order_acquire) && state.level==&level &&
            matchesMarkerFile(state.motdOptIn,state.motdInstance) &&
            matchesMarkerFile(state.motdMarker,state.motdInstance);
    });
    try {
        // Reuse the authoritative level tick; never create a timer or send a
        // particle from a tick. Only the exact bound save contributes samples.
        if (state.active.load(std::memory_order_acquire) && state.host.onBoundThread() &&
            state.particlePreview.available() && state.level==&level &&
            level.getLevelStorage().getFullPath().value==state.rawStorage)
            state.particlePreview.tick();
    } catch (...) { state.particlePreview.reset(); }
}
void WorldValidation::onTravelDisconnect(WorldTravelSession session) noexcept {
    state_->travel.onDisconnect(session);
    state_->deathLog.onDisconnect(session);
}

bool WorldValidation::enable(const fs::path& modDirectory) {
    auto& state=*state_;
    disable();
    bool matchedStorage=false;
    try {
        const auto configured=settings(modDirectory);
        if (!configured) return true; // Production/default: no listeners, no behavior change.
        if (!state.host.onBoundThread()) throw std::runtime_error("World validation must bind on the game thread");
        auto live=ll::service::getLevel();
        if (!live) throw std::runtime_error("World validation could not resolve the live level");
        const auto storageText=live->getLevelStorage().getFullPath().value;
        if (storageText.empty()) throw std::runtime_error("Missing live storage path");
        const auto storage=fs::canonical(fs::u8path(storageText));
        // No seed/display-name comparisons, path creation, or file writes.
        std::error_code compareError;
        if (!fs::equivalent(configured->storage,storage,compareError) || compareError) {
            state.log(EM_LOG_WARNING,"World validation inactive: storage does not match the configured isolated save");
            return true;
        }
        matchedStorage=true;
        state.rawStorage=storageText;
        state.remoteLandmarkFile=modDirectory/"config"/"world-remote-landmarks-validation.tsv";
        state.remoteQuotes={};
        state.acquisitionStorage=storage;
        state.acquisitionInstance=configured->instanceText;
        state.acquisitionOptIn=modDirectory/"config"/"acquisition-validation-id.txt";
        state.consignmentExpiryOptIn=modDirectory/"config"/"consignment-expiry-validation-id.txt";
        state.fenghuaOptIn=modDirectory/"config"/"presentation-fenghua.id";
        state.level=&*live;
        state.instance={}; // Exact path opted in, but deny edits until the marker proves the save identity.
        state.claims.reset();
        state.expansionBounds.reset();
        state.expansionStorage.clear();
        state.expansionMarker.clear();
        state.expansionConfigRoot.clear();
        state.expansionPaidOptIn.clear();
        state.nextExpansionReview={};
        state.publicTerrain.reset();
        state.landings={};
        state.recentFreeTravel={};
        state.homeMarkEnabled=false;
        state.primaryHomeSave.reset();
        state.publicHomeSave.reset();
        state.ordinaryHomeSave.reset();
        state.deathReturnSave.reset();
        state.roam.reset();
        state.travelJournalSave.reset();
        state.paidPairOptIn.clear();
        state.nextRoamDraw={};
        state.recentRoamDraws={};
        state.deathFareOptIn.clear();
        state.recentDeathChecks={};
        state.recentPublicHomes={};
        state.noticeBoard.reset();
        state.recentNotices={};
        state.particlePreview.reset();
        state.containerProtection=false;
        state.fixtureProtection=false;
        try { state.fixtureProtection=fixtureOptIn(modDirectory,configured->instanceText); }
        catch (...) { state.log(EM_LOG_WARNING,"Isolated World fixture-validation identifier invalid; extension inactive"); }
        try { state.containerProtection=containerOptIn(modDirectory,configured->instanceText); }
        catch (...) { state.log(EM_LOG_WARNING,"Isolated World container-validation identifier invalid; extension inactive"); }
        try {
            if (matchesMarker(storage,configured->instanceText)) state.instance=configured->instance;
        } catch (...) {
            // A missing/bad marker does not widen the scope to other worlds.
        }
        auto& bus=ll::event::EventBus::getInstance();
        // Same lifetime convention as LLAdapter: keep resident listeners across
        // disable/enable, with an atomic inactive gate and no dangling captures.
        const std::weak_ptr<State> access=state_;
        if (!state.destroy)
            state.destroy=bus.emplaceListener<ll::event::PlayerDestroyBlockEvent>(
                [access](auto& event) { if (auto owner=access.lock()) owner->enforce(event,EW_BREAK); },
                ll::event::EventPriority::Highest);
        if (!state.place)
            state.place=bus.emplaceListener<ll::event::PlayerPlacingBlockEvent>(
                [access](auto& event) { if (auto owner=access.lock()) owner->enforce(event,EW_PLACE); },
                ll::event::EventPriority::Highest);
        if ((state.containerProtection || state.fixtureProtection) && !state.use)
            state.use=bus.emplaceListener<ll::event::PlayerInteractBlockEvent>(
                [access](auto& event) { if (auto owner=access.lock()) owner->enforceUse(event); },
                ll::event::EventPriority::Highest);
        if (!state.destroy || !state.place || ((state.containerProtection || state.fixtureProtection) && !state.use))
            throw std::runtime_error("World validation listener registration failed");
        const bool identified=(state.instance.low || state.instance.high);
        if (identified) state.publicTerrain=publicTerrainSettings(modDirectory,configured->instanceText);
        if (identified) {
            try {
                state.claims=claimSettings(modDirectory,configured->instanceText);
                if (state.claims && !state.claimCommandRegistered) {
                    ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                        "ecore","江湖核心：身份与权限诊断",CommandPermissionLevel::Any)
                        .overload().text("claim-first-plot")
                        .execute([access](CommandOrigin const& origin,CommandOutput& output) {
                            if (auto owner=access.lock()) owner->claimFirst(origin,output);
                            else output.error("宅地服务暂不可用。");
                        });
                    state.claimCommandRegistered=true;
                }
            } catch (...) {
                state.claims.reset();
                state.log(EM_LOG_WARNING,"Isolated World first-plot command inactive: verified geometry unavailable");
            }
        }
        if (identified) {
            try {
                state.noticeBoard=noticeBoardSettings(modDirectory,configured->instanceText);
                if (state.noticeBoard && !state.noticeInteract)
                    state.noticeInteract=bus.emplaceListener<ll::event::PlayerInteractBlockEvent>(
                        [access](auto& event) { if (auto owner=access.lock()) owner->openNoticeBoard(event); });
                if (state.noticeBoard && !state.noticeInteract)
                    throw std::runtime_error("Isolated Content notice board listener unavailable");
            } catch (...) {
                state.noticeBoard.reset();
                state.log(EM_LOG_WARNING,"Isolated Content notice board inactive: validation configuration or listener unavailable");
            }
        }
        if (identified) {
            try {
                if (particlePreviewOptIn(modDirectory,configured->instanceText)) {
                    if (!state.particlePreviewCommandRegistered) {
                        ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                            "ecore","江湖核心：身份与权限诊断",CommandPermissionLevel::Any)
                            .overload().text("particle-preview")
                            .execute([access](CommandOrigin const& origin,CommandOutput& output) {
                                if (auto owner=access.lock()) owner->renderParticlePreview(origin,output);
                                else output.error("个人风华预览暂不可用。");
                            });
                        state.particlePreviewCommandRegistered=true;
                    }
                    state.particlePreview.reset(true);
                }
            } catch (...) {
                state.particlePreview.reset();
                state.log(EM_LOG_WARNING,"Isolated particle preview inactive: missing verified opt-in");
            }
        }
        if (identified) {
            for (std::size_t i=0;i<freeLandmarks.size();++i) {
                const auto& landmark=freeLandmarks[i];
                try {
                    state.landings[i]=landmarkSettings(modDirectory,storage,configured->instanceText,landmark);
                    if (!state.landings[i] || state.landmarkRegistered[i]) continue;
                    auto& command=ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                        "ecore","江湖核心：身份与权限诊断",CommandPermissionLevel::Any);
                    // Keep only the static index. The current save must opt in
                    // again on each enable, even for already bound commands.
                    auto visit=[access,i](CommandOrigin const& origin,CommandOutput& output) {
                        if (auto owner=access.lock()) owner->goToLandmark(i,origin,output);
                        else output.error("此处未开放该免费地标。");
                    };
                    if (landmark.warp) command.overload().text("warp").text(landmark.warp).execute(std::move(visit));
                    else command.overload().text("hub").execute(std::move(visit));
                    state.landmarkRegistered[i]=true;
                } catch (...) {
                    // Preserve a valid platform's claim exclusion if only
                    // command registration failed. Never disable other routes.
                    state.log(EM_LOG_WARNING,"Isolated World landmark inactive: configuration or command unavailable");
                }
            }
        }
        if (identified) {
            state.expansionStorage=storage;
            state.expansionMarker=configured->instanceText;
            state.expansionConfigRoot=modDirectory;
            try {
                if(homeOptIn(modDirectory,configured->instanceText,landPaidName))
                    state.expansionPaidOptIn=modDirectory/"config"/landPaidName;
            } catch (...) {
                state.log(EM_LOG_WARNING,"Isolated paid land expansion inactive: invalid private identifier");
            }
            try {
                state.expansionBounds=approvedRegionSettings(modDirectory,configured->instanceText,landExpansionName);
                if (state.expansionBounds && state.claims && state.readExpansionWallet) {
                    if (!state.expansionCommandRegistered) {
                        ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                            "ecore","江湖核心：身份与权限诊断",CommandPermissionLevel::Any)
                            .overload().text("land-expand-check")
                            .execute([access](CommandOrigin const& origin,CommandOutput& output) {
                                if (auto owner=access.lock()) owner->expandLandCheck(origin,output);
                                else output.error("宅地扩建核验暂不可用。没有扣费。");
                            });
                        state.expansionCommandRegistered=true;
                    }
                }
            } catch (...) {
                state.expansionBounds.reset();
                state.log(EM_LOG_WARNING,"Isolated land expansion preflight inactive: invalid configuration");
            }
            state.configureHome(modDirectory,configured->instanceText,access);
            state.configurePrimaryHome(modDirectory,storage,configured->instanceText,access);
            state.configurePublicHome(modDirectory,storage,configured->instanceText,access);
            try {
                if (state.homeMarkEnabled && homeOptIn(modDirectory,configured->instanceText,ordinaryHomeName)) {
                    state.ordinaryHomeOptIn=modDirectory/"config"/ordinaryHomeName;
                    state.ordinaryHomeSave=State::VerifiedSave{storage,configured->instanceText};
                }
            } catch (...) {
                state.log(EM_LOG_WARNING,"Isolated ordinary home inactive: identifier unavailable");
            }
        }
        if (blastOptIn(modDirectory,configured->instanceText))
            state.explosions.enable(*live,state.rawStorage,state.instance,state.publicTerrain);
        if (fireOptIn(modDirectory,configured->instanceText))
            state.fire.enable(state.host,*live,state.rawStorage,state.instance,state.publicTerrain);
        if (identified && homeOptIn(modDirectory,configured->instanceText,"world-automation-validation.id"))
            state.automation.enable(state.host,*live,state.rawStorage,state.instance,state.publicTerrain);
        if (identified)
            state.maintenance.enable(state.host,modDirectory,configured->instanceText);
        state.duel.enable(modDirectory,configured->instanceText,state.instance,*live,state.rawStorage);
        if (identified && findPolicy(state.host))
            state.log(EM_LOG_INFO,"Isolated World validation: block break and place policies armed");
        else
            state.log(EM_LOG_WARNING,"Isolated World validation: block edits denied until identity and policy are ready");
        state.active.store(true,std::memory_order_release);
        if (identified) {
            state.travelJournalSave=State::VerifiedSave{storage,configured->instanceText};
            try {state.roam=approvedRegionSettings(modDirectory,configured->instanceText,roamName);}
            catch (...) {state.log(EM_LOG_WARNING,"Isolated roam inactive: invalid region configuration");}
            try {
                if (homeOptIn(modDirectory,configured->instanceText,pairTravelName))
                    state.paidPairOptIn=modDirectory/"config"/pairTravelName;
            } catch (...) {
                state.log(EM_LOG_WARNING,"Isolated paid player-pair route inactive: invalid identifier");
            }
            state.travel.enable(modDirectory,configured->instanceText,*live,state.rawStorage);
            try {
                const auto enabled=modDirectory/"config"/"world-remains-validation.id";
                const auto saved=storage/".eternalworld-remains-validation-id";
                if(fs::symlink_status(enabled).type()==fs::file_type::regular&&
                   fs::symlink_status(saved).type()==fs::file_type::regular&&
                   matchesMarkerFile(enabled,configured->instanceText)&&matchesMarkerFile(saved,configured->instanceText)) {
                    EcId128 durable{};
                    try {
                        const auto policy=modDirectory/"config"/"world-remains-reload-validation.id";
                        const auto marker=storage/".eternalworld-remains-reload-validation-id";
                        if(fs::symlink_status(policy).type()==fs::file_type::regular&&
                           fs::symlink_status(marker).type()==fs::file_type::regular&&
                           matchesMarkerFile(policy,configured->instanceText)&&
                           matchesMarkerFile(marker,configured->instanceText))durable=state.instance;
                    }catch(...){state.log(EM_LOG_WARNING,"Invalid isolated remains reload marker");}
                    state.remains.enable(state.host,state.log,*live,state.rawStorage,state.actor,durable);
                }
            }catch(...){state.remains.disable();}
            state.cleanupPreview.enable(state.host,state.log,modDirectory,storage,*live,state.rawStorage,
                configured->instanceText,state.actor);
            try {
                const auto file=modDirectory/"config"/deathLogName;
                std::error_code error;
                const auto status=fs::symlink_status(file,error);
                if (status.type()!=fs::file_type::not_found ||
                    (error && error!=std::errc::no_such_file_or_directory)) {
                    if (error || status.type()!=fs::file_type::regular ||
                        !matchesMarkerFile(file,configured->instanceText))
                        throw std::runtime_error("Invalid isolated death-log identifier");
                    state.deathLog.enable(state.host,*live,state.rawStorage,state.instance,state.actor,state.issue);
                    state.configureDeathReturn(modDirectory,storage,configured->instanceText,access);
                }
            } catch (...) {
                state.deathLog.disable();
                state.log(EM_LOG_WARNING,"Isolated death log inactive: identifier or observer unavailable");
            }
        }
        if (identified) {
            try {
                const auto path=modDirectory/"config"/motdName;
                std::error_code error;
                if (fs::symlink_status(path,error).type()==fs::file_type::regular && !error &&
                    matchesMarkerFile(path,configured->instanceText)) {
                    state.motdOptIn=path;
                    state.motdMarker=storage/markerName;
                    state.motdInstance=configured->instanceText;
                    state.runtimeMotd.arm(state.rawStorage);
                }
            } catch (...) {
                state.runtimeMotd.revoke();
                state.log(EM_LOG_WARNING,"Isolated MOTD inactive: invalid validation opt-in");
            }
        }
        if (identified) {
            try {
                state.serviceNpc.enable(*live,state.rawStorage,state.instance,configured->instanceText,modDirectory,
                    [access](Player& player,WorldServiceNpc::NpcLease lease) {
                        if (auto owner=access.lock()) return owner->openStation(player,std::move(lease),access);
                        return false;
                    },
                    [access](Player& player,WorldServiceNpc::NpcLease lease) {
                        if (auto owner=access.lock()) return owner->openStation(player,std::move(lease),access,true);
                        return false;
                    });
            } catch (...) {
                state.serviceNpc.disable();
                state.log(EM_LOG_WARNING,"Isolated service NPCs inactive: binding or interaction hook unavailable");
            }
        }
        return true;
    } catch (...) {
        state.runtimeMotd.revoke();
        state.duel.disable();
        state.explosions.disable();
        state.fire.disable();
        state.automation.disable();
        state.maintenance.disable();
        state.deathLog.disable();
        state.remains.disable();
        state.cleanupPreview.disable();
        state.log(EM_LOG_ERROR,"World validation refused to arm: check isolated configuration and listeners");
        // No matching save is known: do not deny play in an unrelated world.
        // Registration failure for an exact opted-in world fails Host Enable.
        return !matchedStorage;
    }
}
} // namespace eternal::adapter
