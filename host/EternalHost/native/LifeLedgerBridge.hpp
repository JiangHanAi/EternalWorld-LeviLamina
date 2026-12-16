#pragma once
#include "EternalSDK/Life/native_makeup_material_abi.h"
#include "runtime/Host.hpp"
#include "NativeHandbookOriginal.hpp"
#include "EternalSDK/Core/native_ingress_abi.h"
#include "EternalSDK/Core/native_makeup_fee_abi.h"
#include "EternalSDK/Core/native_makeup_wallet_abi.h"
#include "EternalSDK/Core/native_paid_title_abi.h"
#include "EternalSDK/Core/native_authorized_reward_ledger_abi.h"
#include "EternalSDK/Core/commerce_inventory_abi.h"
#include "EternalSDK/Life/native_checkin_xp_abi.h"
#include "EternalSDK/Life/native_commission_xp_abi.h"
#include "EternalSDK/Life/native_makeup_draw_abi.h"
#include "EternalSDK/Life/native_streak15_xp_abi.h"
#include "EternalSDK/Life/native_makeup_start_abi.h"
#include "EternalSDK/Life/native_makeup_xp_abi.h"
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

class Level;
class Player;
namespace eternal::adapter::life_ledger {
enum class PaidTitleAction { Read, Buy, Equip };
bool paidTitleAvailable(eternal::host::Host&,const std::filesystem::path&,Level&) noexcept;
EcStatus paidTitle(eternal::host::Host&,const std::filesystem::path&,Level&,const EcNativeIngressApi&,
    const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,std::uint32_t rank,PaidTitleAction,EcPaidTitleOriginal&) noexcept;
std::optional<native_handbook::Original> verifiedHandbookOriginal(eternal::host::Host&,const std::filesystem::path&,
    Player&,EcPlayerId,const ItemStack* gesture=nullptr) noexcept;
EcStatus pickupStarterItem(eternal::host::Host&,const std::filesystem::path&,Level&,EcPlayerId,
                           std::string_view claim,std::uint32_t line,std::int64_t attempt,
                           EcCommercePrepareClaim,EcCommerceApplyStack,void*) noexcept;
EcStatus claimCommissionXp(eternal::host::Host&,const std::filesystem::path&,Level&,const EcNativeIngressApi&,
                        const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,EcId128 observerWorld,std::string_view,
                        std::int64_t,ElCommissionXpLiveApply,void*,EcId128& attempt) noexcept;
EcStatus reserveHistoricalMakeup(eternal::host::Host&,const std::filesystem::path&,Level&,EcPlayerId,
                                std::int64_t missedDay,EcId128& reservation) noexcept;
// Internal only until historical reward recovery is wired; do not expose a standalone game charge.
EcStatus fundHistoricalMakeup(eternal::host::Host&,const std::filesystem::path&,Level&,const EcNativeIngressApi&,
    const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,std::int64_t missedDay,bool debit,EcMakeupFeeResult&,
    const ElHistoricalMakeupStartResult* newStart=nullptr,bool preflight=false) noexcept;
// Both actions read the original Core fee; neither ever submits a debit.
EcStatus historicalMakeupDraw(eternal::host::Host&,const std::filesystem::path&,Level&,const EcNativeIngressApi&,
    const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,std::int64_t missedDay,
    bool freeze,ElHistoricalMakeupDrawResult&) noexcept;
// Internal only; deliberately no caller from an interactive route until full native-XP closing exists.
EcStatus streak15Wallet(eternal::host::Host&,const std::filesystem::path&,Level&,const EcNativeIngressApi&,
    const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,std::int64_t calendarMonth,bool settle,
    EcStreak15WalletResult&) noexcept;
// Internal only. A newly observed write still returns pending. A success
// requires an original wallet, the original permit, and independent save review.
using Streak15XpSessionProof=bool (*)(void*) noexcept;
EcStatus streak15Xp(eternal::host::Host&,const std::filesystem::path&,Player&,const EcNativeIngressApi&,
    const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,std::int64_t calendarMonth,bool issue,
    Streak15XpSessionProof currentSession,void*,ElStreak15XpProgress&) noexcept;
// Internal only: reads the original fixed wallet legs or settles them exactly once.
EcStatus historicalMakeupWallet(eternal::host::Host&,const std::filesystem::path&,Level&,const EcNativeIngressApi&,
    const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,std::int64_t missedDay,bool settle,EcMakeupWalletResult&) noexcept;
// Isolated historical XP only. No fee or draw creation, no public command.
EcStatus historicalMakeupXp(eternal::host::Host&,const std::filesystem::path&,Player&,const EcNativeIngressApi&,
    const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,std::int64_t missedDay,
    bool issue,ElHistoricalMakeupXpResult&) noexcept;
// Private delivery leg. Only final historical settlement may call advance=true.
EcStatus historicalMakeupMaterial(eternal::host::Host&,const std::filesystem::path&,Level&,
    const EcNativeIngressApi&,const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,std::int64_t missedDay,
    bool advance,EcRequestId admission,EcCommercePrepareClaim,EcCommerceApplyStack,void*,
    EcMakeupMaterialProof&) noexcept;
struct MakeupCloseProgress {
    bool reserved{},paid{},frozen{},wallet{},xp{},material{},empty{},ready{},closed{},created{};
};
using MakeupSessionProof=bool (*)(void*) noexcept;
enum class MakeupPaidAction { Check, Start, Continue };
struct MakeupPaidProgress {
    bool ready{},startPinned{},fee{},wallet{},material{},xp{};
};
EcStatus historicalMakeupPaid(eternal::host::Host&,const std::filesystem::path&,Player&,const EcNativeIngressApi&,
    const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,std::int64_t missedDay,MakeupPaidAction,
    EcId128 materialAttempt,EcCommercePrepareClaim,EcCommerceApplyStack,void* inventory,
    MakeupSessionProof alive,void* lease,MakeupPaidProgress&) noexcept;
// No debit, draw freeze, native grant, payout or retry. Status is read-only;
// close can register the original day only after each proven reward leg.
EcStatus historicalMakeupClose(eternal::host::Host&,const std::filesystem::path&,Player&,const EcNativeIngressApi&,
    const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,std::int64_t missedDay,bool close,
    MakeupSessionProof,void*,MakeupCloseProgress&) noexcept;
EcStatus finalizeCheckin(eternal::host::Host&,const std::filesystem::path&,Level&,const EcNativeIngressApi&,
                         const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,std::string_view,std::int64_t& day) noexcept;
EcStatus claimCheckinMaterial(eternal::host::Host&,const std::filesystem::path&,Level&,const EcNativeIngressApi&,
    const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,std::string_view,std::int64_t,EcCommercePrepareClaim,
    EcCommerceApplyStack,void*,std::int64_t& day,std::int64_t& original) noexcept;
EcStatus claimCheckinXp(eternal::host::Host&,const std::filesystem::path&,Level&,const EcNativeIngressApi&,
                        const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,std::string_view,
                        std::int64_t,ElCheckinXpLiveApply,void*) noexcept;
enum class CommissionOutcome { Invalid,Disabled,NoMatch,Unconfirmed,Linked,OriginalNeedsLink,XpOnly };
CommissionOutcome commissionLedger(eternal::host::Host&,const std::filesystem::path&,Level&,
    const EcNativeIngressApi&,const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,EcId128 commissionWorld,
    std::string_view,std::string* claimReceipt=nullptr,EcAuthorizedRewardResult* verifiedWallet=nullptr) noexcept;
EcStatus finalizeCommission(eternal::host::Host&,const std::filesystem::path&,Level&,
    const EcNativeIngressApi&,const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,EcId128 commissionWorld,
    std::string_view claim,EcId128& completion) noexcept;
enum class Outcome { Invalid, Disabled, NoMatch, Unconfirmed, Linked, OriginalNeedsLink };
Outcome applyStarterSilver(eternal::host::Host&,const std::filesystem::path&,Level&,const EcNativeIngressApi&,
                           const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,std::string_view,bool) noexcept;
Outcome apply(eternal::host::Host&,const std::filesystem::path&,Level&,const EcNativeIngressApi&,
              const EcNativePlayerIdentity&,EcPlayerId,std::uint64_t,std::string_view) noexcept;
}
