#pragma once

#include "PresentationOverlay.hpp"
#include "CompactHudState.hpp"
#include "EternalSDK/Core/core_abi.h"
#include "EternalSDK/Life/native_hud_abi.h"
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
enum class Mode { On, Checkin, Off, Status, Compact };

class PersonalHud final {
    using Clock=std::chrono::steady_clock;
    struct Slot {
        Session session{};
        std::uint64_t epoch{};
        Mode mode{Mode::Off};
        Clock::time_point walletUntil{},compactNext{};
        CompactReading compact{};
    };
    static constexpr size_t maxPerSlice=8, slices=4;
    static constexpr auto interval=std::chrono::milliseconds(300);
    eternal::host::Host& host_;
    std::atomic_bool active_{false};
    std::mutex mutex_;
    std::array<Slot,maxPerSlice*slices> slots_{};
    Clock::time_point next_{};
    size_t phase_{};
    std::array<size_t,slices> cursor_{};
    // Budget belongs to the slot, not any person's identity. An off/on
    // pair cannot reset the timer by emptying and reclaiming the same slot.
    std::array<Clock::time_point,maxPerSlice*slices> nextCheckin_{};
    struct WalletBudget { EcPlayerId player{}; Clock::time_point until{}; };
    std::array<WalletBudget,64> walletBudget_{};
    Clock::time_point nextWallet_{};

    void clear() noexcept {
        slots_={};next_={};phase_=0;cursor_={};nextCheckin_={};
        walletBudget_={};nextWallet_={};
    }

    // Only the Host controller can discover life.native.* services. Never
    // retain a provider across ticks or pass an account supplied by a command.
    const ElHudNative* checkinApi() const {
        const EmServiceRequest request{sizeof(request),EM_STRUCT_VERSION,
            presentation::view(EL_HUD_NATIVE_SERVICE),EL_HUD_NATIVE_MAJOR,EL_HUD_NATIVE_MINOR,0,0};
        EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
        if(host_.queryService(request,ref)!=EM_OK || !ref.table ||
           ref.api_major!=EL_HUD_NATIVE_MAJOR || ref.table_size<sizeof(ElHudNative)) return nullptr;
        const auto* api=static_cast<const ElHudNative*>(ref.table);
        return api->struct_size>=sizeof(*api) && api->struct_size<=ref.table_size &&
               api->struct_version==EL_HUD_NATIVE_VERSION && api->api_major==ref.api_major &&
               api->api_minor==ref.api_minor && api->today ? api : nullptr;
    }
    static std::int64_t serviceDay(std::uint64_t ms) {
        // Match Life::shanghaiCycle, with an explicit guard before addition.
        return ms>=259200000 && ms<=253402271999999ULL ?
            static_cast<std::int64_t>((ms+14400000)/86400000) : -1;
    }
    CompactReading readCheckin(Session viewer,const EpFrame& frame,Clock::time_point now) const {
        const auto* api=checkinApi();
        ElHudCheckin result{sizeof(result),EL_HUD_NATIVE_VERSION};
        if(!api || api->today(viewer.id,&result)!=EC_OK ||
           result.struct_size!=sizeof(result) || result.struct_version!=EL_HUD_NATIVE_VERSION ||
           result.reserved || result.service_day<0 || result.service_day!=serviceDay(frame.unix_ms) ||
           result.service_day!=serviceDay(presentation::now().unix_ms)) return {};
        switch(result.state) {
        case EL_HUD_UNREQUESTED: return {CheckinSignal::Unrequested,result.service_day,now};
        case EL_HUD_AWAITING_SETTLEMENT: return {CheckinSignal::Pending,result.service_day,now};
        case EL_HUD_SETTLED: return {CheckinSignal::Settled,result.service_day,now};
        default: return {};
        }
    }
    static std::string_view checkinPulse(CheckinSignal signal) noexcept {
        switch(signal) {
        case CheckinSignal::Unrequested: return "今日尚未签到  ｜  /ecore life";
        case CheckinSignal::Pending: return "今日签到已登记  ｜  奖励待结算";
        case CheckinSignal::Settled: return "今日已签到";
        default: return {};
        }
    }
    CompactReading revisitCompact(Session session,std::uint64_t epoch,
                                   const CompactReading* sample,bool& enabled) {
        std::lock_guard lock(mutex_);
        enabled=false;
        if(!active_.load(std::memory_order_acquire)) return {};
        for (auto& row:slots_) if (row.epoch==epoch && row.session==session && row.mode==Mode::Compact) {
            enabled=true;
            if(sample) row.compact=*sample; // Drop a previous success if the new query fails.
            return row.compact;
        }
        return {};
    }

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
        clear();
        active_.store(true,std::memory_order_release);
    }
    void revoke() noexcept {
        active_.store(false,std::memory_order_release);
        try {
            std::lock_guard lock(mutex_);
            clear();
        } catch (...) {}
    }
    void remove(Session session) noexcept {
        if(!session.valid()) return;
        try {
            std::lock_guard lock(mutex_);
            for(auto& row:slots_) if(row.session==session) row={};
        } catch (...) {}
    }
    Mode setting(Session session,std::uint64_t epoch) {
        if(!active_.load(std::memory_order_acquire) || !session.valid() || !epoch) return Mode::Off;
        std::lock_guard lock(mutex_);
        for(const auto& row:slots_) if(row.epoch==epoch && row.session==session) return row.mode;
        return Mode::Off;
    }
    // The caller has already validated the target via the current Core/engine
    // binding. Do not send from the command itself (repeated toggles cannot
    // bypass the packet rate limit).
    Enable add(Session session,std::uint64_t epoch,Mode mode) {
        if(!session.valid() || !epoch || !host_.onBoundThread() ||
           !active_.load(std::memory_order_acquire) || !presentation::readApi(host_) ||
           (mode!=Mode::On && mode!=Mode::Checkin && mode!=Mode::Compact) || (mode==Mode::Checkin && !checkinApi()))
            return Enable::Unavailable;
        std::lock_guard lock(mutex_);
        if(!active_.load(std::memory_order_acquire)) return Enable::Unavailable;
        Slot* available=nullptr;
        for(auto& row:slots_) {
            if(row.epoch==epoch && row.session==session) {
                if (row.mode!=mode) row.compact={}; // Never restore another mode's displayed state.
                row.mode=mode; // Changing views does not restart the sample timer.
                return Enable::Ok;
            }
            if(!available && row.epoch!=epoch) available=&row;
        }
        if(!available) return Enable::Full;
        *available={session,epoch,mode};
        return Enable::Ok;
    }
    // Reserve once for a player-initiated wallet peek only. Budget persists
    // across sessions and off/on toggles, but stores no financial values.
    bool permitWallet(Session session) {
        if (!session.valid() || !host_.onBoundThread() || !host_.isDispatching()) return false;
        std::lock_guard lock(mutex_);
        const auto when=Clock::now();
        if (!active_.load(std::memory_order_acquire) || when<nextWallet_) return false;
        WalletBudget* available=nullptr;
        for (auto& row:walletBudget_) {
            if (row.player.low==session.id.low && row.player.high==session.id.high) {
                if (when<row.until) return false;
                available=&row;
                break;
            }
            if (!available && when>=row.until) available=&row;
        }
        if (!available) return false;
        *available={session.id,when+std::chrono::minutes(2)};
        nextWallet_=when+std::chrono::seconds(10);
        return true;
    }

    // No private text is retained. Pause only this existing subscription so
    // it cannot immediately overwrite the freshly requested wallet pulse.
    void holdForWallet(Session session,std::uint64_t epoch) {
        if (!session.valid() || !epoch || !host_.onBoundThread()) return;
        std::lock_guard lock(mutex_);
        if (!active_.load(std::memory_order_acquire)) return;
        for (auto& slot:slots_) if (slot.epoch==epoch && slot.session==session) {
            slot.walletUntil=Clock::now()+std::chrono::seconds(3);
            return;
        }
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
            Session sample{};
            size_t count=0;
            {
                std::lock_guard lock(mutex_);
                if(!active_.load(std::memory_order_acquire) || when<next_) return;
                next_=when+interval;
                const auto slice=phase_;
                phase_=(phase_+1)%slices;
                for(auto& row:slots_) if(row.epoch && row.epoch!=epoch) row={};
                // One optional indexed read per slice, with a rotating first
                // candidate so reconnects cannot monopolize the read budget.
                const auto first=cursor_[slice];
                for(size_t n=0;n<maxPerSlice;++n) {
                    const auto index=(first+n)%maxPerSlice;
                    const auto position=slice+index*slices;
                    auto& slot=slots_[position];
                    if(slot.epoch!=epoch || !slot.session.valid() || when<slot.walletUntil) continue;
                    if(slot.mode==Mode::Compact) {
                        if(when<slot.compactNext) continue;
                        slot.compactNext=when+compactCadence;
                    }
                    due[count++]=slot.session;
                    if(!sample.valid() && (slot.mode==Mode::Checkin || slot.mode==Mode::Compact) &&
                        when>=nextCheckin_[position]) {
                        sample=slot.session;
                        nextCheckin_[position]=when+std::chrono::seconds(20);
                        cursor_[slice]=(index+1)%maxPerSlice;
                    }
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
                const auto mode=setting(*authenticated,epoch);
                if(mode==Mode::Off || !player.isPlayerInitialized() || player.isLoading() ||
                   &player.getLevel()!=&level) return remaining!=0;
                if(!player.isInWorld() || !player.isAlive()) return remaining!=0;
                std::string text;
                if(mode==Mode::Compact) {
                    CompactReading update{};
                    const auto apply=sample==*authenticated;
                    if(apply) {
                        update=readCheckin(*authenticated,frame,when);
                        if(resolve(player,true)!=authenticated) return remaining!=0;
                    }
                    bool stillEnabled{};
                    const auto read=revisitCompact(*authenticated,epoch,apply?&update:nullptr,stillEnabled);
                    if(!stillEnabled)return remaining!=0;
                    text=compactCaption(read,serviceDay(presentation::now().unix_ms),when);
                    const auto health=player.getHealth(),maxHealth=player.getMaxHealth();
                    if(maxHealth>0 && health>=0 && health<=maxHealth)
                        text+="  ｜  生命 "+std::to_string(health)+"/"+std::to_string(maxHealth);
                } else text=currentStats(player);
                if(text.empty()) return remaining!=0;
                if(mode==Mode::Checkin && sample==*authenticated) {
                    // Replace one normal frame; do not add packets, persist
                    // personal state or replay stale reminders after signing.
                    const auto pulse=checkinPulse(readCheckin(*authenticated,frame,when).signal);
                    if(resolve(player,true)!=authenticated || setting(*authenticated,epoch)!=mode)
                        return remaining!=0;
                    if(!pulse.empty()) text=pulse;
                }
                (void)presentation::sendNotice(player,*api,frame,EP_NOTICE_ACTIONBAR,text);
                return remaining!=0;
            });
            // A missed disconnect cannot retain unbounded observer state.
            for(size_t i=0;i<count;++i) if(due[i].valid()) remove(due[i]);
        } catch (...) { /* Never propagate presentation failure into a level tick. */ }
    }
};
} // namespace eternal::adapter::personal_hud
