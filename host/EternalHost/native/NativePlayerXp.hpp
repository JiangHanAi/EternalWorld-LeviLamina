#pragma once
#include "mc/world/actor/player/Player.h"
#include "mc/world/attribute/AttributeInstance.h"
#include "mc/world/attribute/AttributeInstanceConstRef.h"
#include <cmath>
#include <cstdint>
#include <optional>

namespace eternal::adapter::native_player_xp {
// Observations may nest with gameplay hooks. Distinct isolated reward
// attempts already count only after save review; exclude them from orb XP.
inline thread_local std::uint64_t directAwardSequence{};
inline std::uint64_t directAwardEpoch() noexcept {return directAwardSequence;}
// LeviLamina v26.51.6 Player.cpp uses a normalized EXPERIENCE fraction
// and the LEVEL attribute. Do not confuse native levels with raw XP points.
inline std::optional<std::int64_t> total(Player& player) {
    const auto level=player.getAttribute(Player::LEVEL());
    const auto experience=player.getAttribute(Player::EXPERIENCE());
    const auto* levels=*level.mPtr;
    const auto* fraction=*experience.mPtr;
    if(!levels||!fraction)return {};
    const float lv=*levels->mCurrentValue,progress=*fraction->mCurrentValue;
    if(!std::isfinite(lv)||lv<0||lv>10000||std::floor(lv)!=lv||
       !std::isfinite(progress)||progress<0||progress>=1)return {};
    const auto count=static_cast<int>(lv);
    const auto need=count<15?2*count+7:count<30?5*count-38:9*count-158;
    const auto points=static_cast<int>(std::round(progress*static_cast<float>(need)));
    if(points<0||points>=need)return {};
    return Player::getXpNeededForLevelRange(0,count)+points;
}
/* Native game-thread primitive only; not a service or a command. A caller
 * must authenticate, recheck its exact world, and durably journal its private
 * frozen intent FIRST. Neither returned equality nor a server tick proves save. */
inline std::int64_t applyExact(Player& player,Level& scope,std::int64_t before,
                               std::int64_t amount) noexcept {
    try {
        const auto mode=player.getPlayerGameType();
        if(player.isSimulated()||!player.isPlayerInitialized()||player.isLoading()||!player.isAlive()||
           &player.getLevel()!=&scope||(mode!=GameType::Survival&&mode!=GameType::Adventure)||
           amount<1||amount>1000000)return -1;
        const auto current=total(player);
        if(!current||*current!=before)return -1;
        ++directAwardSequence;
        player.addExperience(static_cast<int>(amount));
        return total(player).value_or(-1); // Engine memory only.
    }catch(...){return -1;}
}
} // namespace eternal::adapter::native_player_xp
