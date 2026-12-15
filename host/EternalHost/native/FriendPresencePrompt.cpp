#include "FriendPresencePrompt.hpp"
#include "EternalSDK/Life/native_friend_presence_abi.h"
#include "mc/legacy/ActorUniqueID.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/level/Level.h"
#include <algorithm>
#include <string>

namespace eternal::adapter {
namespace {
bool same(EcPlayerId left,EcPlayerId right) {
    return left.low==right.low && left.high==right.high;
}
bool same(PresenceSession left,PresenceSession right) {
    return same(left.id,right.id) && left.generation==right.generation;
}
const ElFriendPresenceNative* endpoint(eternal::host::Host& host) {
    const EmServiceRequest request{sizeof(EmServiceRequest),EM_STRUCT_VERSION,
        {EL_FRIEND_PRESENCE_NATIVE_SERVICE,sizeof(EL_FRIEND_PRESENCE_NATIVE_SERVICE)-1,0},
        EL_FRIEND_PRESENCE_NATIVE_MAJOR,EL_FRIEND_PRESENCE_NATIVE_MINOR,0,0};
    EmServiceReference result{sizeof(EmServiceReference),EM_STRUCT_VERSION};
    if (host.queryService(request,result)!=EM_OK || !result.table ||
        result.api_major!=EL_FRIEND_PRESENCE_NATIVE_MAJOR ||
        result.table_size<sizeof(ElFriendPresenceNative)) return nullptr;
    const auto* api=static_cast<const ElFriendPresenceNative*>(result.table);
    return api->struct_size>=sizeof(*api) && api->struct_size<=result.table_size &&
        api->struct_version==EL_FRIEND_PRESENCE_NATIVE_VERSION &&
        api->api_major==EL_FRIEND_PRESENCE_NATIVE_MAJOR && api->may_share && api->match?api:nullptr;
}
bool realOnline(Level& level,Player& player) {
    return !player.isSimulated() && player.isPlayerInitialized() && !player.isLoading() &&
           &player.getLevel()==&level;
}
} // namespace

FriendPresencePrompt::FriendPresencePrompt(eternal::host::Host& host,Resolve resolve)
    :host_(host),resolve_(std::move(resolve)) {}
void FriendPresencePrompt::enable() noexcept {
    if (!host_.onBoundThread()) return;
    pending_.clear();
    subjectCooldown_.clear();
    viewerCooldown_.clear();
    enabled_.store(true,std::memory_order_release);
}
void FriendPresencePrompt::revoke() noexcept {
    // LL Disable may be on a stopping thread. It cannot mutate game-thread data.
    enabled_.store(false,std::memory_order_release);
}
void FriendPresencePrompt::candidate(PresenceSession session,std::uint64_t coreEpoch) noexcept {
    if (!enabled_.load(std::memory_order_acquire) || !host_.onBoundThread() || !coreEpoch ||
        !session.generation || (!session.id.low&&!session.id.high) || pending_.size()>=64)
        return;
    const auto now=Clock::now();
    const Key key{session.id.high,session.id.low};
    if (const auto cooled=subjectCooldown_.find(key);cooled!=subjectCooldown_.end() && cooled->second>now)
        return;
    if (std::any_of(pending_.begin(),pending_.end(),[&](const auto& p){return same(p.session.id,session.id);}))
        return;
    // The origin callback is cancellable. Store value evidence only; no raw
    // engine Player, text, provider table or permission remains in this queue.
    try {pending_.push_back({session,coreEpoch,now+std::chrono::seconds(8)});}
    catch (...) {} // A dropped candidate is never converted into a later prompt.
}
void FriendPresencePrompt::left(PresenceSession session) noexcept {
    if (!host_.onBoundThread()) return;
    std::erase_if(pending_,[&](const auto& entry){return same(entry.session,session);});
}
void FriendPresencePrompt::tick(Level& level,std::uint64_t coreEpoch) noexcept {
    if (!enabled_.load(std::memory_order_acquire) || !host_.onBoundThread() || pending_.empty()) return;
    try {
        auto dispatch=host_.guardTrustedDispatch();
        if (!dispatch) return;
        const auto now=Clock::now();
        std::erase_if(pending_,[&](const auto& entry){return entry.expires<=now || entry.epoch!=coreEpoch;});
        std::erase_if(subjectCooldown_,[&](const auto& entry){return entry.second<=now;});
        std::erase_if(viewerCooldown_,[&](const auto& entry){return entry.second<=now;});
        if (pending_.empty()) return;
        const auto* api=endpoint(host_);
        if (!api) {pending_.clear();return;} // No provider; never queue notices for later.
        struct Ready {PresenceSession session;ActorUniqueID serverActor;};
        std::vector<Ready> ready;
        ready.reserve(4);
        std::size_t checked=0;
        // Pass 1 verifies initialization completed on that exact live generation.
        // Carry only the server entity ID into pass 2, not its pointer.
        level.forEachPlayer([&](Player& subject) {
            if (ready.size()>=4 || ++checked>256 || !enabled_.load(std::memory_order_acquire)) return false;
            if (!realOnline(level,subject)) return true;
            const auto live=resolve_(subject);
            if (!live) return true;
            const auto candidate=std::find_if(pending_.begin(),pending_.end(),
                [&](const auto& current){return same(current.session,*live);});
            if (candidate==pending_.end()) return true;
            pending_.erase(candidate);
            const Key key{live->id.high,live->id.low};
            if (subjectCooldown_.size()>=1024 || subjectCooldown_.contains(key) ||
                api->may_share(live->id)!=EC_OK) return true;
            const auto id=subject.getOrCreateUniqueID();
            if (id!=ActorUniqueID::INVALID_ID() && id.rawID)
                ready.push_back({*live,id});
            return true;
        });
        if (ready.empty()) return;

        // Pass 2 considers verified currently-online recipients only. No nested
        // Level enumeration, no retained Player pointer, no offline queue.
        checked=0;
        level.forEachPlayer([&](Player& viewer) {
            if (++checked>256 || !enabled_.load(std::memory_order_acquire)) return false;
            if (!realOnline(level,viewer)) return true;
            const auto receiver=resolve_(viewer);
            if (!receiver) return true;
            const Key viewerKey{receiver->id.high,receiver->id.low};
            if (viewerCooldown_.size()>=1024 || viewerCooldown_.contains(viewerKey)) return true;
            for (const auto& arrival:ready) {
                if (same(arrival.session.id,receiver->id)) continue;
                auto* subject=level.getPlayer(arrival.serverActor);
                if (!subject || !realOnline(level,*subject)) continue;
                const auto source=resolve_(*subject);
                if (!source || !same(*source,arrival.session)) continue;
                std::uint64_t relationship{};
                if (api->match(source->id,receiver->id,&relationship)!=EC_OK || !relationship) continue;
                const auto recipient=resolve_(viewer);
                if (!recipient || !same(*recipient,*receiver) || !realOnline(level,viewer) ||
                    !enabled_.load(std::memory_order_acquire)) return true;
                viewerCooldown_.emplace(viewerKey,now+std::chrono::seconds(5));
                if (subjectCooldown_.size()<1024) {
                    const Key subjectKey{source->id.high,source->id.low};
                    subjectCooldown_.try_emplace(subjectKey,now+std::chrono::minutes(5));
                }
                // This identifier is already visible in the recipient's private
                // friend records. No name, world location or account identifier.
                viewer.sendMessage("江湖知己 #"+std::to_string(relationship)+" 已上线。");
                return true;
            }
            return true;
        });
    } catch (...) {
        // State is not retried later: a failed/ambiguous delivery is not grounds for
        // revealing an old presence event to a new connection.
        pending_.clear();
    }
}
} // namespace eternal::adapter
