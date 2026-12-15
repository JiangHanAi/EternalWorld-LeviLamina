#pragma once

#include "PresentationOverlay.hpp"
#include "EternalSDK/Core/core_abi.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/dimension/DimensionType.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>

namespace eternal::adapter::personal_hud {
struct Session {
    EcPlayerId id{};
    std::uint64_t generation{};
    bool operator==(const Session& other) const noexcept {
        return generation==other.generation && id.low==other.id.low && id.high==other.id.high;
    }
    bool valid() const noexcept { return generation && (id.low || id.high); }
};
enum class Enable { Ok, Unavailable, Full };
enum class Mode { On, Off, Status };

class PersonalHud final {
    using Clock=std::chrono::steady_clock;
    struct Slot { Session session{}; std::uint64_t epoch{}; };
    static constexpr size_t maxPerSlice=8, slices=4;
    static constexpr auto interval=std::chrono::milliseconds(300);
    eternal::host::Host& host_;
    std::atomic_bool active_{false};
    std::mutex mutex_;
    std::array<Slot,maxPerSlice*slices> slots_{};
    Clock::time_point next_{};
    size_t phase_{};

    static std::string currentStats(Player& player) {
        if(!player.isInWorld() || !player.isAlive()) return {};
        const auto& p=player.getPosition();
        constexpr double limit=30000000.0;
        const double x=p.x,y=p.y,z=p.z;
        if(!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) ||
           std::abs(x)>limit || std::abs(y)>limit || std::abs(z)>limit)
            return {};
        const int dimension=static_cast<int>(player.getDimensionId());
        constexpr std::array<std::string_view,3> names{"主世界","下界","末地"};
        std::string text;
        if(dimension>=0 && static_cast<size_t>(dimension)<names.size())
            text=std::string(names[static_cast<size_t>(dimension)])+" · ";
        text+="坐标 "+std::to_string(static_cast<int>(std::floor(x)))+" / "+
            std::to_string(static_cast<int>(std::floor(y)))+" / "+
            std::to_string(static_cast<int>(std::floor(z)));
        const auto health=player.getHealth(), maxHealth=player.getMaxHealth();
        if(maxHealth>0 && health>=0 && health<=maxHealth)
            text+="  ｜  生命 "+std::to_string(health)+"/"+std::to_string(maxHealth);
        return text;
    }

public:
    explicit PersonalHud(eternal::host::Host& host) : host_(host) {}
    void start() {
        std::lock_guard lock(mutex_);
        slots_={};next_={};phase_=0;
        active_.store(true,std::memory_order_release);
    }
    void revoke() noexcept {
        active_.store(false,std::memory_order_release);
        try {
            std::lock_guard lock(mutex_);
            slots_={};next_={};phase_=0;
        } catch (...) {}
    }
    void remove(Session session) noexcept {
        if(!session.valid()) return;
        try {
            std::lock_guard lock(mutex_);
            for(auto& row:slots_) if(row.session==session) row={};
        } catch (...) {}
    }
    bool enabled(Session session,std::uint64_t epoch) {
        if(!active_.load(std::memory_order_acquire) || !session.valid() || !epoch) return false;
        std::lock_guard lock(mutex_);
        return std::any_of(slots_.begin(),slots_.end(),[&](const Slot& row) {
            return row.epoch==epoch && row.session==session;
        });
    }
    // The caller has already validated the target via the current Core/engine
    // binding. Do not send from the command itself (repeated toggles cannot
    // bypass the packet rate limit).
    Enable add(Session session,std::uint64_t epoch) {
        if(!session.valid() || !epoch || !host_.onBoundThread() ||
           !active_.load(std::memory_order_acquire) || !presentation::readApi(host_))
            return Enable::Unavailable;
        std::lock_guard lock(mutex_);
        if(!active_.load(std::memory_order_acquire)) return Enable::Unavailable;
        Slot* available=nullptr;
        for(auto& row:slots_) {
            if(row.epoch==epoch && row.session==session) return Enable::Ok;
            if(!available && row.epoch!=epoch) available=&row;
        }
        if(!available) return Enable::Full;
        *available={session,epoch};
        return Enable::Ok;
    }
    // Resolve live players in this event's actual Level. The preliminary
    // engine-session lookup is cheap; only subscribed players get full
    // re-authentication. No engine player pointers are stored across ticks.
    template<class Lookup>
    void tick(Level& level,std::uint64_t epoch,Lookup&& resolve) noexcept {
        if(!epoch || !active_.load(std::memory_order_acquire) || !host_.onBoundThread()) return;
        try {
            const auto when=Clock::now();
            std::array<Session,maxPerSlice> due{};
            size_t count=0;
            {
                std::lock_guard lock(mutex_);
                if(!active_.load(std::memory_order_acquire) || when<next_) return;
                next_=when+interval;
                const auto slice=phase_;
                phase_=(phase_+1)%slices;
                for(auto& row:slots_) if(row.epoch && row.epoch!=epoch) row={};
                for(size_t i=slice;i<slots_.size();i+=slices) {
                    if(slots_[i].epoch!=epoch || !slots_[i].session.valid()) continue;
                    due[count++]=slots_[i].session;
                }
            }
            if(!count) return;
            auto dispatch=host_.guardTrustedDispatch();
            if(!dispatch) return;
            const auto* api=presentation::readApi(host_);
            if(!api) {
                // With Presentation absent, a player must opt in again once
                // support returns. A stopped provider can't resume old HUDs.
                for(size_t i=0;i<count;++i) remove(due[i]);
                return;
            }
            const auto frame=presentation::now(); // no motion
            size_t remaining=count;
            level.forEachPlayer([&](Player& player) {
                const auto known=resolve(player,false);
                if(!known) return true;
                const auto hit=std::find(due.begin(),due.begin()+count,*known);
                if(hit==due.begin()+count) return true;
                const auto authenticated=resolve(player,true);
                if(!authenticated || *authenticated!=*known) return true;
                *hit={};
                --remaining;
                if(!enabled(*authenticated,epoch)) return remaining!=0;
                const auto text=currentStats(player);
                if(!text.empty()) (void)presentation::sendNotice(player,*api,frame,EP_NOTICE_ACTIONBAR,text);
                return remaining!=0;
            });
            // A missed disconnect cannot retain unbounded observer state.
            for(size_t i=0;i<count;++i) if(due[i].valid()) remove(due[i]);
        } catch (...) { /* Never propagate presentation failure into a level tick. */ }
    }
};
} // namespace eternal::adapter::personal_hud
