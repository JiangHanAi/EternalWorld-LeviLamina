#pragma once

#include "PresentationTheme.hpp"
#include "EternalSDK/UI/login_poem_abi.h"
#include "mc/network/packet/SetTitlePacket.h"
#include "mc/world/actor/player/Player.h"
#include <array>
#include <optional>
#include "mc/world/level/Level.h"
#include <atomic>
#include <chrono>
#include <iterator>
#include <string>
#include <vector>

namespace eternal::adapter::presentation {
struct LoginPoemSession { EcPlayerId id{}; uint64_t generation{}; };

class LoginPoem final {
    using Clock=std::chrono::steady_clock;
    struct Pending { LoginPoemSession session; uint64_t epoch; Clock::time_point expires; };
    Host& host_;
    std::atomic_bool active_{false};
    std::vector<Pending> pending_; // owned by the bound game thread.
    struct RecentPreference { EcPlayerId actor{}; Clock::time_point until{}; };
    std::array<RecentPreference,64> recentPreferences_{};
    Clock::time_point nextPreference_{};

    bool permitPreference(EcPlayerId actor) noexcept {
        const auto now=Clock::now();
        if (now<nextPreference_) return false;
        RecentPreference* available=nullptr;
        for (auto& current:recentPreferences_) {
            if (sameActor(current.actor,actor)) {
                if (now<current.until) return false;
                available=&current;
                break;
            }
            if (!available && now>=current.until) available=&current;
        }
        if (!available) return false;
        *available={actor,now+std::chrono::seconds(2)};
        nextPreference_=now+std::chrono::milliseconds(200);
        return true;
    }

    static bool sameActor(EcPlayerId a,EcPlayerId b) {
        return a.low==b.low && a.high==b.high;
    }
    static bool same(LoginPoemSession a,LoginPoemSession b) {
        return sameActor(a.id,b.id) && a.generation==b.generation;
    }
    static bool ready(Level& level,Player& player) {
        return !player.isSimulated() && player.isPlayerInitialized() && !player.isLoading() &&
               &player.getLevel()==&level;
    }
    const EpLoginPoemNativeApi* endpoint() {
        const EmServiceRequest request{sizeof(request),EM_STRUCT_VERSION,
            view(EP_LOGIN_POEM_SERVICE),EP_LOGIN_POEM_MAJOR,EP_LOGIN_POEM_MINOR,0,0};
        EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
        if (host_.queryService(request,ref)!=EM_OK || !ref.table || !ref.generation || ref.reserved ||
            ref.struct_size!=sizeof(ref) || ref.struct_version!=EM_STRUCT_VERSION ||
            ref.api_major!=EP_LOGIN_POEM_MAJOR || ref.api_minor<EP_LOGIN_POEM_MINOR ||
            ref.table_size<sizeof(EpLoginPoemNativeApi)) return nullptr;
        const auto* api=static_cast<const EpLoginPoemNativeApi*>(ref.table);
        return api->struct_size>=sizeof(*api) && api->struct_size<=ref.table_size &&
            api->struct_version==EM_STRUCT_VERSION && api->api_major==EP_LOGIN_POEM_MAJOR &&
            api->api_minor>=EP_LOGIN_POEM_MINOR && api->reserve && api->record_attempt &&
            api->read_surface && api->set_surface && api->reserve_surface ? api : nullptr;
    }
    template<std::size_t N> static std::string text(const char (&bytes)[N]) {
        const auto end=std::find(std::begin(bytes),std::end(bytes),'\0');
        if (end==std::end(bytes) || end==std::begin(bytes)) return {};
        const std::string_view value(bytes,static_cast<std::size_t>(end-std::begin(bytes)));
        if (value.find("§")!=value.npos || std::any_of(value.begin(),value.end(),[](unsigned char c) {
            return c<32 || c==127;
        })) return {};
        return std::string(value);
    }
public:
    explicit LoginPoem(Host& host):host_(host) {}
    void start() noexcept {
        active_.store(false,std::memory_order_release);
        if (!host_.onBoundThread()) return;
        pending_.clear();
        recentPreferences_={};nextPreference_={};
        try {
            auto dispatch=host_.guardTrustedDispatch();
            if (dispatch && endpoint()) active_.store(true,std::memory_order_release);
        } catch (...) {}
    }
    void stop() noexcept {active_.store(false,std::memory_order_release);}

    // Only a currently authenticated caller, established by LLAdapter, may
    // obtain or store the caller's own setting. No other account input.
    std::optional<uint32_t> preference(LoginPoemSession viewer,std::optional<uint32_t> setting) noexcept {
        if (!active_.load(std::memory_order_acquire) || !host_.onBoundThread() ||
            !host_.isDispatching() || !viewer.generation || (!viewer.id.low && !viewer.id.high) ||
            (setting && *setting>EP_LOGIN_POEM_QUIET) || !permitPreference(viewer.id)) return {};
        try {
            const auto* api=endpoint();
            if (!api) return {};
            const EpLoginPoemPlayer request{sizeof(request),EM_STRUCT_VERSION,viewer.id,viewer.generation,0};
            if (setting) return api->set_surface(&request,*setting)==EM_OK ? setting : std::nullopt;
            uint32_t current=UINT32_MAX;
            if (api->read_surface(&request,&current)!=EM_OK || current>EP_LOGIN_POEM_QUIET) return {};
            return current;
        } catch (...) {return {};}
    }

    void candidate(LoginPoemSession session,uint64_t coreEpoch) noexcept {
        if (!active_.load(std::memory_order_acquire) || !host_.onBoundThread() || !coreEpoch ||
            !session.generation || (!session.id.low && !session.id.high) || pending_.size()>=64) return;
        try {
            // Only genuine pre-init observations are queued; no regeneration
            // during a startup scan or on a duplicate for the same actor.
            if (std::any_of(pending_.begin(),pending_.end(),[&](const auto& row) {
                return sameActor(row.session.id,session.id);
            })) return;
            pending_.push_back({session,coreEpoch,Clock::now()+std::chrono::seconds(12)});
        } catch (...) {}
    }
    void left(LoginPoemSession session) noexcept {
        if (!host_.onBoundThread()) return;
        std::erase_if(pending_,[&](const auto& row){return same(row.session,session);});
    }

    template<class Resolve>
    void tick(Level& level,uint64_t coreEpoch,Resolve&& resolve) noexcept {
        if (!active_.load(std::memory_order_acquire) || !host_.onBoundThread() || pending_.empty()) return;
        try {
            auto dispatch=host_.guardTrustedDispatch();
            if (!dispatch) return;
            const auto now=Clock::now();
            std::erase_if(pending_,[&](const auto& row){return row.expires<=now || row.epoch!=coreEpoch;});
            if (pending_.empty()) return;
            const auto* api=endpoint();
            if (!api) {pending_.clear();return;}
            std::size_t examined=0, processed=0;
            level.forEachPlayer([&](Player& player) {
                if (++examined>256 || processed>=1 || pending_.empty() ||
                    !active_.load(std::memory_order_acquire)) return false;
                if (!ready(level,player)) return true;
                const auto session=resolve(player);
                if (!session) return true;
                const auto candidate=std::find_if(pending_.begin(),pending_.end(),[&](const auto& row) {
                    return same(row.session,*session);
                });
                if (candidate==pending_.end()) return true;
                pending_.erase(candidate);
                ++processed;
                const EpLoginPoemPlayer request{sizeof(request),EM_STRUCT_VERSION,
                    session->id,session->generation,0};
                EpLoginPoemOutput out{sizeof(out),EM_STRUCT_VERSION};
                uint32_t surface=UINT32_MAX;
                if (api->reserve_surface(&request,&out,&surface)!=EM_OK ||
                    (surface!=EP_LOGIN_POEM_CHAT && surface!=EP_LOGIN_POEM_CENTER)) return true;
                if (out.struct_size!=sizeof(out) || out.struct_version!=EM_STRUCT_VERSION ||
                    !out.revision || out.reserved || out.tail_reserved[0] || out.tail_reserved[1]) return true;
                auto line=text(out.line);
                const auto author=text(out.author);
                const auto title=text(out.title);
                if (line.empty() || author.empty() || title.empty()) return true;
                const auto color=text(out.color);
                const bool center=surface==EP_LOGIN_POEM_CENTER && line.size()<=120;
                const auto verified=resolve(player);
                if (!active_.load(std::memory_order_acquire) || !ready(level,player) ||
                    !verified || !same(*verified,*session)) return true;
                // The reservation is already durable. Unconfirmed outcomes
                // must not replay at the same service day, even after restart.
                if (center) {
                    // One typed title, only to this player; never clear or
                    // change global/title timing. Long verses use chat intact.
                    SetTitlePacket packet(SetTitlePacketPayload::TitleType::Title,
                        styled(std::move(line),color),std::optional<std::string>{});
                    try {player.sendNetworkPacket(packet);} catch (...) {}
                } else {
                    const auto message="今日诗笺："+styled(std::move(line),color)+" ｜ "+author+"《"+title+"》";
                    try {player.sendMessage(message);} catch (...) {}
                }
                (void)api->record_attempt(&request,out.service_day);
                return true;
            });
        } catch (...) {
            // Do not retry an ambiguous or partially prepared login.
            pending_.clear();
        }
    }
};
} // namespace eternal::adapter::presentation
