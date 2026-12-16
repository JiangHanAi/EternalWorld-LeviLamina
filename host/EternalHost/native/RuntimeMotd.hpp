#pragma once

#include "PresentationOverlay.hpp"
#include "ll/api/service/Bedrock.h"
#include "ll/api/service/GamingStatus.h"
#include "mc/network/ServerNetworkHandler.h"
#include "mc/server/ServerInstance.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/storage/LevelStorage.h"
#include "mc/deps/core/file/PathBuffer.h"
#include <atomic>
#include <chrono>
#include <optional>
#include <string>
#include <utility>

namespace eternal::adapter::presentation {
// Keep all borrowed server objects on the bound game thread and re-resolve
// them before writing. Stored addresses are comparison tokens, not references.
class RuntimeMotd final {
    using Clock=std::chrono::steady_clock;
    struct Target {
        const Level* level{};
        const ServerInstance* server{};
        ServerNetworkHandler* handler{};
        bool operator==(const Target&) const = default;
    };
    struct Lease {
        Target target{};
        std::string baseline, written;
    };
    Host& host_;
    eternal::host::LogSink log_;
    std::atomic_bool armed_{};
    std::string storage_;
    std::optional<Lease> lease_;
    Clock::time_point next_{}, nextWrite_{};

    std::optional<Target> target() const {
        const auto level=ll::service::getLevel();
        const auto server=ll::service::getServerInstance();
        const auto handler=ll::service::getServerNetworkHandler();
        if(!level || !server || !handler || !*server->mIsDedicatedServer ||
           level->getLevelStorage().getFullPath().value!=storage_) return {};
        return Target{&*level,&*server,&*handler};
    }
    void warning(std::string_view reason) const noexcept {
        try { if(log_) log_(EM_LOG_WARNING,reason); } catch (...) {}
    }
    void restore() noexcept {
        if(!lease_) return;
        // Never reacquire silently after an unexpected writer or provider change.
        auto old=std::move(*lease_);
        lease_.reset();
        try {
            const auto live=target();
            if(!live || *live!=old.target) return;
            auto& handler=*live->handler;
            auto& current=*handler.mServerName;
            if(current!=old.written || *live->server->mServerName!=old.baseline)
                return; // A changed live name or configured baseline belongs to another owner.
            current.swap(old.baseline); // Byte-exact original, no allocation.
            if(*handler.mAllowIncoming && ll::getGamingStatus()==ll::GamingStatus::Running)
                handler.updateServerAnnouncement();
        } catch (...) { warning("Isolated MOTD: could not refresh the restored announcement"); }
    }
public:
    RuntimeMotd(Host& host,eternal::host::LogSink log) : host_(host),log_(std::move(log)) {}
    void arm(std::string storage) {
        if(!host_.onBoundThread() || storage.empty()) return;
        revoke();
        storage_=std::move(storage);
        next_={};
        nextWrite_={};
        armed_.store(true,std::memory_order_release);
    }
    void revoke() noexcept {
        armed_.store(false,std::memory_order_release);
        // Off-thread stopping must never mutate a network handler. A resident
        // tick restores when available; process shutdown discards this state.
        if(host_.onBoundThread()) restore();
    }
    template<class Authorized>
    void tick(Level& eventLevel,Authorized&& authorized) noexcept {
        if(!host_.onBoundThread()) return;
        if(!armed_.load(std::memory_order_acquire)) {restore();return;}
        const auto when=Clock::now();
        if(when<next_) return;
        next_=when+std::chrono::seconds(1);
        try {
            if(!lease_ && ll::getGamingStatus()==ll::GamingStatus::Starting) return;
            const auto live=target();
            if(!live || live->level!=&eventLevel || !authorized() ||
               ll::getGamingStatus()!=ll::GamingStatus::Running || !*live->handler->mAllowIncoming) {
                revoke();return;
            }
            auto dispatch=host_.guardTrustedDispatch();
            const auto* api=dispatch?readApi(host_):nullptr;
            if(!api) {revoke();return;}
            auto& handler=*live->handler;
            auto& current=*handler.mServerName;
            if(lease_ && (*live!=lease_->target || current!=lease_->written ||
                          *live->server->mServerName!=lease_->baseline)) {
                revoke(); // If replaced, do not overwrite the other writer.
                warning("Isolated MOTD released: the active server name or instance changed");
                return;
            }
            // No borrowing an already modified or empty server announcement.
            if(!lease_ && (current.empty() || current.size()>512 || current!=*live->server->mServerName)) {
                revoke();
                warning("Isolated MOTD refused: active server name is not the configured baseline");
                return;
            }
            if(when<nextWrite_) return;

            Json model;
            const auto frame=now(true);
            if(readObject([&](EpJsonBuffer* out) {return api->motd(&frame,out);},model)!=EM_OK) {
                revoke();return;
            }
            const auto title=label(model,"title",96);
            const auto subtitle=label(model,"subtitle",120);
            if(title.empty() || subtitle.empty()) {revoke();return;}
            auto desired=title+" · "+subtitle;
            // Single Minecraft ServerName field. Never spoof the separate
            // level-name/protocol fields or rely on newline behavior.
            if(desired.find(';')!=desired.npos) {revoke();return;}
            if(desired.size()>128) desired=title; // Avoid dropping partial UTF-8 characters.
            if(desired==current || !armed_.load(std::memory_order_acquire)) return;
            auto staged=desired; // Complete allocations before mutating the engine field.
            if(!lease_) lease_.emplace(Lease{*live,current,std::move(desired)});
            else lease_->written.swap(desired);
            current.swap(staged);
            handler.updateServerAnnouncement(); // Same operation as LeviLamina v26.51.6 at startup.
            nextWrite_=when+std::chrono::seconds(5);
        } catch (...) {
            warning("Isolated MOTD disabled after a runtime or configuration error");
            revoke();
        }
    }
};
} // namespace eternal::adapter::presentation
