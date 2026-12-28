#include "EternalSDK/Life/makeup_material.hpp"
#include "EternalSDK/Life/streak_material_policy.hpp"
#include "EternalSDK/Commerce/native_consignment_expiry_abi.h"
#include "EternalSDK/Commerce/acquisition_wire.hpp"
#include "LLAdapter.hpp"
#include "LoginPoem.hpp"
#include "PersonalHud.hpp"
#include "SelfLedgerHud.hpp"
#include "DefaultTitle.hpp"
#include "FenghuaPanel.hpp"
#include "ContentEditorPanel.hpp"
#include "EventPassForm.hpp"
#include "ContentHandbook.hpp"
#include "MobileMenuCommands.hpp"
#include "PlayerMenuInput.hpp"
#include "NewcomerRoute.hpp"
#include "CoreRewardFlow.hpp"
#include "ll/api/event/player/PlayerInteractBlockEvent.h"
#include "mc/world/level/block/Block.h"
#include "mc/world/level/BlockSource.h"
#include "CommissionHall.hpp"
#include "CommerceInbox.hpp"
#include "CommerceMarket.hpp"
#include "CommerceBankPanel.hpp"
#include "CommerceConsignments.hpp"
#include "CommerceAudit.hpp"
#include "EncountersValidation.hpp"
#include "ManagementPanel.hpp"
#include "LifePanel.hpp"
#include "LifeLedgerBridge.hpp"
#include "EternalSDK/Life/makeup_date.hpp"
#include "NativePlayerXp.hpp"
#include "WorldValidation.hpp"
#include "WorldHomePanel.hpp"
#include "LifeCommissionHooks.hpp"
#include "LifeXpObserver.hpp"
#include "FriendPresencePrompt.hpp"
#include "EternalSDK/Core/native_ingress_abi.h"
#include "EternalSDK/Core/native_first_join_abi.h"
#include "EternalSDK/Core/commerce_inventory_abi.h"
#include "EternalSDK/Life/checkin_material.hpp"
#include "EternalSDK/Life/native_life_abi.h"
#include "EternalSDK/World/native_world_abi.h"
#include <algorithm>
#include <vector>
#include "ll/api/command/CommandHandle.h"
#include "ll/api/command/CommandRegistrar.h"
#include "ll/api/event/EventBus.h"
#include "ll/api/event/player/PlayerJoinEvent.h"
#include "ll/api/event/player/PlayerUseItemEvent.h"
#include "ll/api/event/player/PlayerDisconnectEvent.h"
#include "ll/api/event/world/ServerLevelTickEvent.h"
#include "ll/api/form/SimpleForm.h"
#include "ll/api/service/Bedrock.h"
#include "ll/api/service/GamingStatus.h"
#include "mc/entity/components/UserEntityIdentifierComponent.h"
#include "mc/network/NetworkIdentifier.h"
#include "mc/server/commands/CommandOrigin.h"
#include "mc/server/commands/CommandOriginType.h"
#include "mc/server/commands/CommandOutput.h"
#include "mc/server/commands/CommandRawText.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/ShapeType.h"
#include "mc/world/level/dimension/DimensionType.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/item/Item.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/item/alchemy/Potion.h"
#include "mc/world/effect/MobEffectIds.h"
#include "mc/world/item/SaveContext.h"
#include "mc/deps/nbt/CompoundTag.h"
#include <nlohmann/json.hpp>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <optional>
#include <random>
#include <unordered_map>

namespace eternal::adapter {
struct NativeParams { CommandRawText request; };
namespace {
EcUtf8View view(std::string_view text) { return {text.data(), static_cast<uint32_t>(text.size()), 0}; }
bool uuid(std::string_view text, EcUuid& out) {
    if (text.size() != 36) return false;
    unsigned byte = 0;
    for (unsigned i = 0; i < text.size();) {
        if (i == 8 || i == 13 || i == 18 || i == 23) { if (text[i++] != '-') return false; continue; }
        unsigned value{};
        auto result = std::from_chars(text.data()+i, text.data()+i+2, value, 16);
        if (result.ec != std::errc{} || result.ptr != text.data()+i+2) return false;
        out.bytes[byte++] = static_cast<uint8_t>(value); i += 2;
    }
    return byte == 16;
}
constexpr std::string_view stackPrefix = "bds-le1:";
std::string encodeStack(const ItemStack& stack) {
    if (stack.isNull() || !stack.mCount || stack.mCount > stack.getMaxStackSize()) return {};
    const auto tag = stack.save(SaveContext{SaveContext::SaveUseCase::SaveToDisk});
    if (!tag) return {};
    const auto binary = tag->toBinaryNbt();
    if (binary.empty() || binary.size() > (EC_COMMERCE_INVENTORY_MAX_NBT-stackPrefix.size())/2) return {};
    constexpr char hex[] = "0123456789abcdef";
    std::string result(stackPrefix);
    result.reserve(stackPrefix.size()+binary.size()*2);
    for (unsigned char b : binary) {
        result.push_back(hex[b >> 4]);
        result.push_back(hex[b & 15]);
    }
    return result;
}
std::optional<ItemStack> decodeStack(std::string_view value) {
    if (!value.starts_with(stackPrefix) || value.size() > EC_COMMERCE_INVENTORY_MAX_NBT) return {};
    value.remove_prefix(stackPrefix.size());
    if (value.empty() || value.size()%2) return {};
    std::string binary;
    binary.reserve(value.size()/2);
    auto digit=[](char c)->int { return c >= '0' && c <= '9' ? c-'0' :
                                c >= 'a' && c <= 'f' ? c-'a'+10 : -1; };
    for (size_t i = 0; i < value.size(); i += 2) {
        const int a = digit(value[i]), b = digit(value[i+1]);
        if (a < 0 || b < 0) return {};
        binary.push_back(static_cast<char>((a<<4)|b));
    }
    auto tag = CompoundTag::fromBinaryNbt(binary);
    if (!tag) return {};
    auto stack = ItemStack::fromTag(*tag);
    if (stack.isNull() || !stack.mCount || stack.mCount > stack.getMaxStackSize()) return {};
    return stack;
}
bool registeredCheckinPotion(const eternal::sdk::CheckinNativeStack& plan) {
    if (!plan.aux) return true;
    const bool healing=plan.code==eternal::sdk::checkinHealingCode && plan.aux==21;
    const bool nightVision=plan.code==eternal::sdk::checkinNightVisionCode && plan.aux==5;
    if (!healing && !nightVision) return false;

    const auto& registry=Potion::mPotionsById();
    const auto variant=healing?PotionVariant::Heal:PotionVariant::NightVision;
    const auto type=healing?MobEffectIds::Heal:MobEffectIds::NightVision;
    const auto registered=[&](int aux) -> const MobEffectInstance* {
        const auto& potion=registry[static_cast<std::size_t>(aux)];
        if (!potion || potion->mId!=aux || potion->mVar!=variant || potion->mEffects->size()!=1)
            return nullptr;
        // The 26.60 server exports the ID registry only. Require a unique
        // name and ID across that live registry, including other variants.
        const auto& name=potion->mNameId.get();
        if (name.empty() || std::count_if(registry.begin(),registry.end(),[&](const auto& entry) {
            return entry && (entry->mId==aux || entry->mNameId.get()==name);
        })!=1) return nullptr;
        const auto& effect=potion->mEffects->front();
        return effect.mId==static_cast<unsigned>(type) && effect.mAmplifier==0?&effect:nullptr;
    };
    const auto* effect=registered(plan.aux);
    if (!effect) return false;
    if (healing) return true; // Exact ID, variant, effect and base amplifier verified above.
    // Verify that the runtime standard Night Vision is distinct from the
    // extended duration. A missing or remapped registry refuses delivery.
    const auto* longer=registered(6);
    const auto standardTicks=effect->mDuration->mValue;
    return longer && standardTicks>0 && longer->mDuration->mValue>standardTicks;
}
struct InventoryWork {
    Player* player;
    int slot{-1};
    bool take;
    std::string expectedAfter;
    std::uint32_t starterLine{};
    int sourceCount{};
    Level* checkinLevel{};
    std::int64_t checkinDay{-1};
    Level* makeupLevel{};
    std::uint64_t excludedSlots{}; // Batch preflight allocates disjoint empty slots.
};
uint32_t EC_CALL applyStack(void* context, uint32_t apply, EcUtf8View item, EcUtf8View nbt) noexcept {
    bool touched = false;
    try {
        if (!context || !item.data || !nbt.data) return EC_COMMERCE_INVENTORY_UNCHANGED;
        auto& work = *static_cast<InventoryWork*>(context);
        auto& player = *work.player;
        auto& inventory = player.getInventory();
        const std::string_view encoded(nbt.data,nbt.length);
        if (work.take) {
            // Validate the exact source twice: first before journalling,
            // then again immediately before clearing only that hotbar slot.
            if (work.slot < 0 || work.slot > 8 || work.slot != player.getSelectedItemSlot() ||
                work.slot >= inventory.getContainerSize() || work.sourceCount < 1 ||
                work.sourceCount > 64 || encoded.empty()) return EC_COMMERCE_INVENTORY_UNCHANGED;
            const auto& source = inventory.getItem(work.slot);
            if (source.isNull() || restrictedInventoryItem(source) || source.mCount != work.sourceCount ||
                source.getTypeName() != std::string_view(item.data,item.length) ||
                encodeStack(source) != encoded || encodeStack(player.getSelectedItem()) != encoded)
                return EC_COMMERCE_INVENTORY_UNCHANGED;
            if (!apply) return EC_COMMERCE_INVENTORY_APPLIED;
            touched = true;
            inventory.setItem(work.slot,ItemStack::EMPTY_ITEM());
            if (!inventory.getItem(work.slot).isNull() || player.getSelectedItemSlot() != work.slot ||
                !player.getSelectedItem().isNull()) return EC_COMMERCE_INVENTORY_UNKNOWN;
        } else {
            constexpr std::string_view marketPrefix="market-v1:";
            const std::string_view itemId(item.data,item.length);
            std::optional<ItemStack> stack;
            std::optional<eternal::sdk::CheckinNativeStack> checkinPlan;
            std::string expected(encoded);
            constexpr std::string_view starterPrefix="starter-v1:";
            if(work.checkinLevel) {
                const auto mode=player.getPlayerGameType();
                const auto at=std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count();
                checkinPlan=eternal::sdk::checkinNativeStack(itemId,encoded);
                if(work.starterLine||!checkinPlan||player.isSimulated()||!player.isPlayerInitialized()||
                   player.isLoading()||!player.isAlive()||&player.getLevel()!=work.checkinLevel||
                   (mode!=GameType::Survival&&mode!=GameType::Adventure)||at<259200000||
                   at>253402271999999LL||(at+14400000)/86400000!=work.checkinDay||
                   !registeredCheckinPotion(*checkinPlan)) return EC_COMMERCE_INVENTORY_UNCHANGED;
            }
            if(work.makeupLevel) {
                const auto mode=player.getPlayerGameType();
                checkinPlan=eternal::sdk::makeupNativeStack(itemId,encoded);
                if(work.starterLine||work.checkinLevel||!checkinPlan||player.isSimulated()||
                   !player.isPlayerInitialized()||player.isLoading()||!player.isAlive()||
                   &player.getLevel()!=work.makeupLevel||(mode!=GameType::Survival&&mode!=GameType::Adventure)||
                   !registeredCheckinPotion(*checkinPlan))return EC_COMMERCE_INVENTORY_UNCHANGED;
            }
            if (work.starterLine) {
                // This callback accepts no generic stack, market instruction or client-supplied quantity.
                struct Entry {std::string_view item,nbt;};
                constexpr std::array<Entry,4> exact{{
                    {"minecraft:bread","starter-v1:8"},{"minecraft:torch","starter-v1:16"},
                    {"minecraft:wooden_sword","starter-v1:1"},{"minecraft:leather_boots","starter-v1:1"}
                }};
                if(work.starterLine>exact.size()||exact[work.starterLine-1].item!=itemId||
                   exact[work.starterLine-1].nbt!=encoded)return EC_COMMERCE_INVENTORY_UNCHANGED;
            }
            if (work.checkinLevel||work.makeupLevel||work.starterLine||encoded.starts_with(marketPrefix)) {
                int count{},aux{};
                if (checkinPlan) {
                    count=static_cast<int>(checkinPlan->count);
                    aux=checkinPlan->aux;
                } else {
                    const auto amount=encoded.substr((work.starterLine?starterPrefix:marketPrefix).size());
                    const auto number=std::from_chars(amount.data(),amount.data()+amount.size(),count);
                    if (number.ec!=std::errc{} || number.ptr!=amount.data()+amount.size() || count<1 || count>64)
                        return EC_COMMERCE_INVENTORY_UNCHANGED;
                }
                stack.emplace();
                stack->reinit(itemId,count,aux);
                if (stack->isNull() || stack->mCount!=count || count>stack->getMaxStackSize())
                    return EC_COMMERCE_INVENTORY_UNCHANGED;
                if (aux) {
                    const auto native=stack->mItem;
                    if (!native || !native->uniqueAuxValues() || !native->isValidAuxValue(aux) ||
                        stack->getTypeName()!=itemId || stack->getAuxValue()!=aux)
                        return EC_COMMERCE_INVENTORY_UNCHANGED;
                }
                expected=encodeStack(*stack);
                if (expected.empty()) return EC_COMMERCE_INVENTORY_UNCHANGED;
                if (aux||work.makeupLevel) {
                    const auto roundtrip=decodeStack(expected);
                    if (!roundtrip || roundtrip->getTypeName()!=itemId || roundtrip->mCount!=count ||
                        roundtrip->getAuxValue()!=aux) return EC_COMMERCE_INVENTORY_UNCHANGED;
                }
            } else {
                const auto decoded=decodeStack(encoded);
                if (!decoded) return EC_COMMERCE_INVENTORY_UNCHANGED;
                stack.emplace(*decoded);
            }
            if (stack->getTypeName()!=itemId) return EC_COMMERCE_INVENTORY_UNCHANGED;
            const int size = inventory.getContainerSize();
            if(!apply){
                for(int i=0;i<size&&i<36;++i){
                    if((work.excludedSlots&(UINT64_C(1)<<i))||!inventory.getItem(i).isNull())continue;
                    work.slot=i;
                    work.expectedAfter=std::move(expected);
                    return EC_COMMERCE_INVENTORY_APPLIED;
                }
                return EC_COMMERCE_INVENTORY_UNCHANGED;
            }
            const auto slot=work.slot;
            if(slot<0||slot>=size||slot>=36||!inventory.getItem(slot).isNull()||
               work.expectedAfter!=expected)return EC_COMMERCE_INVENTORY_UNCHANGED;
            // Never choose a different slot after Commerce journals this plan.
            touched = true;
            inventory.setItem(slot,*stack);
            if (encodeStack(inventory.getItem(slot)) != expected) return EC_COMMERCE_INVENTORY_UNKNOWN;
        }
        player.sendInventory(false);
        // This only synchronizes live state. No durable save is acknowledged.
        return EC_COMMERCE_INVENTORY_APPLIED;
    } catch (...) {
        return touched ? EC_COMMERCE_INVENTORY_UNKNOWN : EC_COMMERCE_INVENTORY_UNCHANGED;
    }
}
uint32_t EC_CALL prepareClaimStack(void* context,EcUtf8View item,EcUtf8View nbt,
                                   EcCommerceClaimPlan* output) noexcept {
    if(!context||!output||output->struct_size!=sizeof(*output)||output->reserved)
        return EC_COMMERCE_INVENTORY_UNCHANGED;
    auto& work=*static_cast<InventoryWork*>(context);
    if(work.take)return EC_COMMERCE_INVENTORY_UNCHANGED;
    const auto result=applyStack(context,0,item,nbt);
    if(result!=EC_COMMERCE_INVENTORY_APPLIED)return result;
    output->slot=static_cast<uint32_t>(work.slot);
    output->expected_after=view(work.expectedAfter);
    return result;
}
struct StarterBatchWork {
    Player* player{};
    std::function<bool()> alive;
    std::array<InventoryWork,4> lines{};
};
inline constexpr std::array<std::string_view,4> starterItemIds{"minecraft:bread","minecraft:torch","minecraft:wooden_sword","minecraft:leather_boots"};
inline constexpr std::array<std::string_view,4> starterItemInstructions{"starter-v1:8","starter-v1:16","starter-v1:1","starter-v1:1"};
std::uint32_t EC_CALL prepareStarterBatch(void* context,std::uint32_t mask,EcCommerceClaimPlan* plans) noexcept {
    try {
        if(!context||!plans||!mask||mask>15)return EC_COMMERCE_INVENTORY_UNCHANGED;
        auto& work=*static_cast<StarterBatchWork*>(context);
        if(!work.player||!work.alive||!work.alive())return EC_COMMERCE_INVENTORY_UNCHANGED;
        std::uint64_t occupied{};
        for(std::size_t i=0;i<work.lines.size();++i)if(mask&(1u<<i)){
            auto& line=work.lines[i];
            line=InventoryWork{work.player,-1,false,{},static_cast<std::uint32_t>(i+1)};
            line.excludedSlots=occupied;
            const auto actual=prepareClaimStack(&line,view(starterItemIds[i]),view(starterItemInstructions[i]),&plans[i]);
            if(actual!=EC_COMMERCE_INVENTORY_APPLIED||line.slot<0||line.slot>=36||
               (occupied&(UINT64_C(1)<<line.slot)))return EC_COMMERCE_INVENTORY_UNCHANGED;
            occupied|=UINT64_C(1)<<line.slot;
        }
        return work.alive()?EC_COMMERCE_INVENTORY_APPLIED:EC_COMMERCE_INVENTORY_UNCHANGED;
    }catch(...){return EC_COMMERCE_INVENTORY_UNCHANGED;}
}
std::uint32_t EC_CALL applyStarterBatch(void* context,std::uint32_t mask) noexcept {
    try{
        if(!context||!mask||mask>15)return EC_COMMERCE_INVENTORY_UNCHANGED;
        auto& work=*static_cast<StarterBatchWork*>(context);
        if(!work.player||!work.alive||!work.alive())return EC_COMMERCE_INVENTORY_UNCHANGED;
        auto& inventory=work.player->getInventory();
        // Check every planned slot before applying the first, never pick another slot.
        for(std::size_t i=0;i<work.lines.size();++i)if(mask&(1u<<i)){
            const auto& line=work.lines[i];
            if(line.player!=work.player||line.starterLine!=i+1||line.slot<0||line.slot>=36||
               line.slot>=inventory.getContainerSize()||line.expectedAfter.empty()||!inventory.getItem(line.slot).isNull())
                return EC_COMMERCE_INVENTORY_UNCHANGED;
        }
        for(std::size_t i=0;i<work.lines.size();++i)if(mask&(1u<<i)){
            if(!work.alive()||applyStack(&work.lines[i],1,view(starterItemIds[i]),view(starterItemInstructions[i]))!=EC_COMMERCE_INVENTORY_APPLIED)
                return EC_COMMERCE_INVENTORY_UNKNOWN;
        }
        return EC_COMMERCE_INVENTORY_APPLIED;
    }catch(...){return EC_COMMERCE_INVENTORY_UNKNOWN;}
}
struct XpWork {Player* player;Level* level;};
int64_t EC_CALL applyCheckinXp(void* context,int64_t day,int64_t before,int64_t amount) noexcept {
    try {
        if(!context||amount<60||amount>120)return -1;
        auto& work=*static_cast<XpWork*>(context);
        auto& player=*work.player;
        const auto at=std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        if(at<259200000||at>253402271999999LL||(at+14400000)/86400000!=day)return -1;
        return native_player_xp::applyExact(player,*work.level,before,amount);
    }catch(...){return -1;}
}
int64_t EC_CALL applyCommissionXp(void* context,int64_t closes,int64_t before,int64_t amount) noexcept {
    try {
        if(!context||amount<1||amount>1000000)return -1;
        auto& work=*static_cast<XpWork*>(context);
        const auto at=std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        if(at<=0||at>=closes||!work.player||!work.level)return -1;
        return native_player_xp::applyExact(*work.player,*work.level,before,amount);
    }catch(...){return -1;}
}
std::string commissionIdText(EcId128 id) {
    if(!id.high&&!id.low)return {};
    constexpr char hex[]="0123456789abcdef";
    std::string text(32,'0');
    for(unsigned i=0;i<16;++i) {
        text[i]=hex[(id.high>>((15-i)*4))&15];
        text[16+i]=hex[(id.low>>((15-i)*4))&15];
    }
    return text;
}
std::string commissionXpAttemptText(EcId128 id) {
    const auto text=commissionIdText(id);
    return text.empty()?std::string{}:" 尝试号 "+text+"。";
}
struct Identity {
    EcNativePlayerIdentity value{sizeof(EcNativePlayerIdentity), EC_NATIVE_INGRESS_STRUCT_VERSION};
    std::string name;
    std::string key;
    void bindName() { value.display_name = view(name); }
};
std::optional<Identity> authenticated(Player& player) {
    if (player.isSimulated()) return {};
    const auto component = player.getEntityContext().tryGetComponent<UserEntityIdentifierComponent>();
    if (!component || component->mAuthenticationType != PlayerAuthenticationType::Full) return {};
    const auto& info = component->mTrustedPlayerInfo.get();
    const auto& xuid = info.Xuid.get();
    if (xuid.empty() || xuid.front() == '0') return {};
    Identity result;
    auto parsed = std::from_chars(xuid.data(), xuid.data()+xuid.size(), result.value.trusted_xuid);
    if (parsed.ec != std::errc{} || parsed.ptr != xuid.data()+xuid.size() || !result.value.trusted_xuid) return {};
    const auto trusted = info.AuthenticatedUuid->asString();
    result.key = component->mClientUUID->asString();
    if (!uuid(trusted, result.value.trusted_uuid) || !uuid(result.key, result.value.client_uuid)
        || std::memcmp(&result.value.trusted_uuid, &result.value.client_uuid, sizeof(EcUuid))) return {};
    result.name = player.getRealName();
    result.value.is_fully_authenticated = 1;
    return result;
}
}

struct LLAdapter::Impl {
    eternal::host::Host& host;
    eternal::host::LogSink log;
    std::atomic_bool active{false};
    bool registered{};
    bool mobileMenuScanned{}; // bound game thread only
    std::chrono::steady_clock::time_point nextConsignmentExpiry{}; // Active Host game thread only.
    uint64_t sequence{};
    struct Session {
        EcUuid client; uint64_t generation; EcPlayerId player; uint64_t xuid;
        std::chrono::steady_clock::time_point handbookAfter{},managementClockAfter{};
        player_menu::Gate playerMenu;
        newcomer::Notes newcomerRoute{};
        EcId128 fenghuaPackWorld{}; // Only a genuine join while the matching kit is mandatory and loaded.
        std::optional<Vec3> fenghuaLastPosition;
        fenghua::Clock::time_point fenghuaLastSample{},fenghuaAssetUntil{};
        std::uint32_t fenghuaAsset{};
        struct Streak15Ticket {
            life_ledger::Streak15Offer source;
            EcId128 id;
            std::uint64_t epoch;
            std::chrono::steady_clock::time_point expires;
        };
        std::optional<Streak15Ticket> streak15Ticket;
        struct StreakBundleTicket {
            life_ledger::StreakBundleOffer source;
            EcId128 id;
            std::uint64_t epoch;
            std::chrono::steady_clock::time_point expires;
        };
        std::optional<StreakBundleTicket> streakBundleTicket;
        std::chrono::steady_clock::time_point eventPassAfter{};
    };
    fenghua::Cadence fenghuaCadence;
    std::size_t fenghuaCursor{};
    Level* fenghuaTickLevel{};
    std::uint64_t fenghuaTickEpoch{};

    // Associate the accepted generation with this actual engine connection.
    // A late disconnect from an earlier connection must not revoke a new one.
    std::unordered_map<Player*, Session> sessions;
    ll::event::ListenerPtr joins, disconnects, ticks, handbookGestures, playerClockSurface;
    std::filesystem::path modDirectory;
    WorldValidation worldValidation;
    EncountersValidation encountersValidation;
    LifeCommissionHooks commissionHooks;
    LifeXpObserver orbXp;
    FriendPresencePrompt friendPresence;
    personal_hud::PersonalHud personalHud;
    presentation::LoginPoem loginPoem;
    struct PanelAccess { std::recursive_mutex mutex; Impl* owner{}; };
    std::shared_ptr<PanelAccess> panelAccess=std::make_shared<PanelAccess>();
    Impl(eternal::host::Host& h, eternal::host::LogSink sink, std::filesystem::path directory)
        : host(h), log(std::move(sink)), modDirectory(std::move(directory)),
          worldValidation(host,log,[this](Player& player) { return liveSession(player); },
                          [this] { return requestId(); },
                          [this](Player& player,std::function<bool(Player&)> lease) {
                              return openCommerceBankFor(player,std::move(lease));
                          },
                          [this](Player& player,std::function<bool(Player&)> lease) {
                              return openServiceNpcInn(player,std::move(lease));
                          },
                          [this](Player& player,std::function<bool(Player&)> lease) {
                              return openServiceNpcCommissions(player,std::move(lease));
                          },
                          [this](Player& player,std::function<bool(Player&)> lease) {
                              return openCommerceMarketFor(player,false,std::move(lease));
                          },
                          [this](Player& player,std::function<bool(Player&)> lease) {
                              return openCommerceMarketFor(player,true,std::move(lease));
                          },
                          [this](Player& player,std::function<bool(Player&)> lease) {
                              return openReputationFor(player,std::move(lease));
                          },
                          [this](Player& player,std::function<bool(Player&)> lease) {
                              return openFenghuaFor(player,std::move(lease));
                          }),
          encountersValidation(host,log,[this](Player& player)->std::optional<EncountersValidation::Session> {
              const auto session=liveSession(player);
              if(!session)return {};
              return EncountersValidation::Session{session->id,session->generation};
          },[this](Level& level,const ElVerifiedHostileDefeat& fact) {
              return commissionHooks.freezeEncounter(level,fact);
          },[this](Level& level,const ElEncounterCommissionFact& fact) {
              return commissionHooks.commitEncounter(level,fact);
          }),
          commissionHooks(host,log,[this](Player& player) { return liveActor(player); }),
          orbXp(host,log,[this](Player& player)->std::optional<LifeXpObserver::Session> {
              const auto verified=liveSession(player);
              if(!verified)return {};
              return LifeXpObserver::Session{verified->id,verified->generation};
          }),
          friendPresence(host,[this](Player& player)->std::optional<PresenceSession> {
              const auto session=liveSession(player);
              if (!session) return {};
              return PresenceSession{session->id,session->generation};
          }), personalHud(host), loginPoem(host) {
        panelAccess->owner=this;
        worldValidation.configureLandInspection([this](Player& player)->std::optional<WorldValidation::LandWallet> {
            if (!active || !host.onBoundThread()) return {};
            auto identity=authenticated(player);
            const auto current=liveSession(player);
            const auto* api=ingress();
            if (!identity || !current || !api) return {};
            identity->bindName();
            using self_ledger_hud::Asset;
            const auto rep=self_ledger_hud::read(*api,identity->value,current->id,requestId(),Asset::Reputation);
            const auto coins=self_ledger_hud::read(*api,identity->value,current->id,requestId(),Asset::Money);
            if (!rep || !coins) return {};
            return WorldValidation::LandWallet{*coins,*rep};
        });
        worldValidation.configurePaidTravel([this](Player& inviter,Player& receiver,const WorldValidation::PairAction& execute) {
            if (!active || !host.onBoundThread() || !execute) return;
            auto a=authenticated(inviter),b=authenticated(receiver);
            const auto* api=ingress();
            if (!a || !b || !api || !liveSession(inviter) || !liveSession(receiver)) return;
            a->bindName();b->bindName();
            execute(a->value,b->value,*api);
        });
    }
    void invalidatePanels() noexcept {
        std::lock_guard lock(panelAccess->mutex);
        panelAccess->owner=nullptr;
    }
    std::optional<WorldTravelSession> liveSession(Player& player) {
        if (!active || !host.onBoundThread()) return {};
        const auto identity=authenticated(player);
        const auto session=sessions.find(&player);
        if (!identity || session==sessions.end() || !session->second.generation ||
            session->second.xuid!=identity->value.trusted_xuid ||
            std::memcmp(&session->second.client,&identity->value.client_uuid,sizeof(EcUuid)) ||
            (!session->second.player.low && !session->second.player.high)) return {};
        return WorldTravelSession{session->second.player,session->second.generation};
    }
    std::optional<EcPlayerId> liveActor(Player& player) {
        const auto session=liveSession(player);
        return session ? std::optional<EcPlayerId>{session->id} : std::nullopt;
    }
    const EcNativeIngressApi* ingress() {
        if (!active || !host.onBoundThread()) return nullptr;
        const EmServiceRequest request{sizeof(EmServiceRequest), EM_STRUCT_VERSION,
            {EC_NATIVE_INGRESS_SERVICE_ID, sizeof(EC_NATIVE_INGRESS_SERVICE_ID)-1, 0},
            EC_NATIVE_INGRESS_MAJOR, EC_NATIVE_INGRESS_MINOR, 0, 0};
        EmServiceReference reference{sizeof(EmServiceReference), EM_STRUCT_VERSION};
        if (host.queryService(request, reference) != EM_OK || reference.table_size < sizeof(EcNativeIngressApi)) return nullptr;
        const auto* api = static_cast<const EcNativeIngressApi*>(reference.table);
        if (!api || api->struct_size < sizeof(*api) || api->struct_version != EC_NATIVE_INGRESS_STRUCT_VERSION
            || api->api_major != EC_NATIVE_INGRESS_MAJOR || !api->authenticated_player || !api->native_command
            || !api->complete_action || !api->disconnect || !api->tick) return nullptr;
        return api;
    }
    EcRequestId requestId() {
        return {++sequence, static_cast<uint64_t>(std::chrono::system_clock::now().time_since_epoch().count())};
    }
    void lifeJoin(const EcNativeIngressApi& ingressApi,const EcNativePlayerIdentity& identity,
                  const EcNativeJoinResult& authenticated) {
        auto dispatch=host.guardTrustedDispatch();
        if(!dispatch||!ingressApi.instance_epoch||authenticated.struct_size!=sizeof(authenticated)||
           authenticated.struct_version!=EC_NATIVE_INGRESS_STRUCT_VERSION||authenticated.created>1||
           authenticated.reserved0||authenticated.reserved1||
           !authenticated.session_generation||(!authenticated.player_id.low&&!authenticated.player_id.high))return;
        const auto query=[&](std::string_view name,EmServiceReference& ref) {
            const EmServiceRequest request{sizeof(request),EM_STRUCT_VERSION,
                {name.data(),static_cast<uint32_t>(name.size()),0},EC_FIRST_JOIN_MAJOR,EC_FIRST_JOIN_MINOR,0,0};
            return host.queryService(request,ref);
        };
        const auto table=[]<class T>(const EmServiceReference& ref)->const T* {
            if(ref.reserved||!ref.generation||!ref.table||ref.table_size<sizeof(T)||ref.api_major!=EC_FIRST_JOIN_MAJOR||
               ref.api_minor<EC_FIRST_JOIN_MINOR)return nullptr;
            const auto* api=static_cast<const T*>(ref.table);
            return api->struct_size>=sizeof(T)&&api->struct_size<=ref.table_size&&
                   api->struct_version==EC_FIRST_JOIN_VERSION&&api->api_major==EC_FIRST_JOIN_MAJOR&&
                   api->api_minor>=EC_FIRST_JOIN_MINOR?api:nullptr;
        };
        EmServiceReference coreRef{sizeof(coreRef),EM_STRUCT_VERSION},lifeRef{sizeof(lifeRef),EM_STRUCT_VERSION};
        const auto coreStatus=query(EC_FIRST_JOIN_SERVICE,coreRef),lifeStatus=query(EL_FIRST_JOIN_SERVICE,lifeRef);
        // Only the lack of a versioned provider allows compatibility with the genuine
        // one-shot old creation signal. A conflicting or malformed provider never does.
        if((coreStatus!=EM_OK&&coreStatus!=EM_NOT_FOUND)||(lifeStatus!=EM_OK&&lifeStatus!=EM_NOT_FOUND))return;
        const auto* core=coreStatus==EM_OK?table.operator()<EcFirstJoinApi>(coreRef):nullptr;
        const auto* life=lifeStatus==EM_OK?table.operator()<ElFirstJoinApi>(lifeRef):nullptr;
        if((coreStatus==EM_OK&&(!core||!core->read))||(lifeStatus==EM_OK&&(!life||!life->apply)))return;
        if(core&&life) {
            const EcFirstJoinQuery source{sizeof(source),EC_FIRST_JOIN_VERSION,identity,authenticated.player_id,
                                         authenticated.session_generation,0};
            EcFirstJoinFact fact{sizeof(fact),EC_FIRST_JOIN_VERSION};
            const auto status=core->read(ingressApi.bridge_nonce,&source,&fact);
            if(status==EC_NOT_FOUND&&!authenticated.created)return; // A pre-006 player: do not guess first join.
            if(status!=EC_OK||fact.struct_size!=sizeof(fact)||fact.struct_version!=EC_FIRST_JOIN_VERSION||
               fact.reserved||fact.first_seen_unix_ms<=0||fact.session_generation!=authenticated.session_generation||
               fact.player_id.low!=authenticated.player_id.low||fact.player_id.high!=authenticated.player_id.high||
               life->apply(&fact)!=EC_OK)
                log(EM_LOG_WARNING,"Life first-join plan not confirmed; durable Core origin may be retried");
            return;
        }
        if(authenticated.created!=1)return;
        const EmServiceRequest request{sizeof(EmServiceRequest),EM_STRUCT_VERSION,
            {EL_NATIVE_SERVICE_ID,sizeof(EL_NATIVE_SERVICE_ID)-1,0}, EL_NATIVE_MAJOR,EL_NATIVE_MINOR,0,0};
        EmServiceReference reference{sizeof(EmServiceReference),EM_STRUCT_VERSION};
        if (host.queryService(request,reference)!=EM_OK || reference.table_size<sizeof(ElNativeApi)) return;
        const auto* api=static_cast<const ElNativeApi*>(reference.table);
        if (!api || api->struct_size<sizeof(*api) || api->struct_version!=EL_NATIVE_VERSION ||
            api->api_major!=EL_NATIVE_MAJOR || !api->on_authenticated_join) return;
        const ElNativeJoin join{sizeof(join),EL_NATIVE_VERSION,authenticated.player_id,authenticated.created,0};
        if (api->on_authenticated_join(&join)!=EC_OK)
            log(EM_LOG_WARNING,"Life onboarding record not confirmed");
    }
    void worldJoin(const EcNativeJoinResult& authenticated) {
        auto dispatch=host.guardTrustedDispatch();
        if (!dispatch) return;
        const EmServiceRequest request{sizeof(EmServiceRequest),EM_STRUCT_VERSION,
            {EW_NATIVE_SERVICE,sizeof(EW_NATIVE_SERVICE)-1,0},EW_NATIVE_MAJOR,EW_NATIVE_MINOR,0,0};
        EmServiceReference reference{sizeof(EmServiceReference),EM_STRUCT_VERSION};
        if (host.queryService(request,reference)!=EM_OK || reference.table_size<sizeof(EwNativeApi)) return;
        const auto* api=static_cast<const EwNativeApi*>(reference.table);
        if (!api || api->struct_size<sizeof(*api) || api->struct_version!=EW_NATIVE_STRUCT_VERSION ||
            api->api_major!=EW_NATIVE_MAJOR || !api->observe) return;
        EwObservation joined{};
        joined.struct_size=sizeof(joined);
        joined.struct_version=EW_NATIVE_STRUCT_VERSION;
        joined.operation=EW_OBS_JOIN;
        joined.actor=authenticated.player_id;
        if (api->observe(&joined)!=EC_OK) log(EM_LOG_WARNING,"World membership record not confirmed");
    }
    void join(Player& player,bool observedInitialization=false) {
        try {
            const auto* api = ingress(); auto identity = authenticated(player);
            if (!api || !identity) return;
            // LL PlayerJoinEvent is before the cancellable local initialization
            // handler; never treat that event alone as completed presence.
            const bool genuine=observedInitialization&&!player.isPlayerInitialized()&&
                std::none_of(sessions.begin(),sessions.end(),[&](const auto& entry) {
                    return std::memcmp(&entry.second.client,&identity->value.client_uuid,sizeof(EcUuid))==0;
                });
            const auto epoch=api->instance_epoch;
            identity->bindName();
            EcNativeJoinResult result{sizeof(result), EC_NATIVE_INGRESS_STRUCT_VERSION};
            const auto status = api->authenticated_player(api->bridge_nonce, &identity->value, &result);
            if (status == EC_OK) {
                std::erase_if(sessions, [&](const auto& entry) {
                    if (std::memcmp(&entry.second.client,&identity->value.client_uuid,sizeof(EcUuid)) != 0)
                        return false;
                    commissionHooks.resetWalking(entry.first);
                    worldValidation.onTravelDisconnect({entry.second.player,entry.second.generation});
                    personalHud.remove({entry.second.player,entry.second.generation});
                    return true;
                });
                commissionHooks.resetWalking(&player);
                sessions[&player] = {identity->value.client_uuid, result.session_generation, result.player_id,
                                     identity->value.trusted_xuid};
                log(EM_LOG_INFO, "Core authenticated online player accepted");
                lifeJoin(*api,identity->value,result);
                worldJoin(result);
                if (genuine) {
                    if(const auto world=worldValidation.fenghuaWorld(player.getLevel());
                       world&&fenghua::mandatoryKit(player.getLevel()))
                        sessions.at(&player).fenghuaPackWorld=*world;
                    friendPresence.candidate({result.player_id,result.session_generation},epoch);
                    loginPoem.candidate({result.player_id,result.session_generation},epoch);
                }
            }
            else log(EM_LOG_WARNING, "Core refused authenticated identity; no authority was granted");
        } catch (...) { log(EM_LOG_ERROR, "Core identity adapter failed safely"); }
    }
    void leave(Player& player) {
        try {
            if (!host.onBoundThread()) return;
            const auto found = sessions.find(&player);
            if (found == sessions.end()) return;
            const auto confirmed=found->second;
            orbXp.flush(); // Actual disconnect of a current authenticated session.
            commissionHooks.flush(); // Drain original walking facts before removing this live identity.
            commissionHooks.resetWalking(&player);
            sessions.erase(found);
            personalHud.remove({confirmed.player,confirmed.generation});
            friendPresence.left({confirmed.player,confirmed.generation});
            loginPoem.left({confirmed.player,confirmed.generation});
            worldValidation.onTravelDisconnect({confirmed.player,confirmed.generation});
            const auto* api = ingress();
            if (!api) return;
            const EcNativeDisconnectRequest request{sizeof(request), EC_NATIVE_INGRESS_STRUCT_VERSION,
                confirmed.client, confirmed.generation, 0};
            api->disconnect(api->bridge_nonce, &request);
        } catch (...) { log(EM_LOG_ERROR, "Core disconnect adapter failed safely"); }
    }
    // Core produces all button meaning. This bridge never executes JSON commands.
    void form(Player& player, const EcNativeReply& reply, std::string_view payload) {
        auto identity = authenticated(player);
        if (!identity) return;
        const auto json = nlohmann::json::parse(payload);
        if (!json.is_object() || !json.contains("title") || !json["title"].is_string()
            || !json.contains("content") || !json["content"].is_string()
            || !json.contains("buttons") || !json["buttons"].is_array() || json["buttons"].size() > 16) return;
        ll::form::SimpleForm page(json["title"].get<std::string>(), json["content"].get<std::string>());
        for (const auto& button : json["buttons"]) {
            if (button.is_string()) page.appendButton(button.get<std::string>());
            else if (button.is_object() && button.contains("text") && button["text"].is_string()) page.appendButton(button["text"].get<std::string>());
            else return;
        }
        const auto target = identity->value.trusted_uuid;
        const auto targetXuid = identity->value.trusted_xuid;
        const auto action = reply.pending_action;
        const auto count = static_cast<int>(json["buttons"].size());
        page.sendTo(player, [this, target, targetXuid, action, count](Player& sender, int selected, ll::form::FormCancelReason cancelled) {
            try {
                auto dispatch = host.guardTrustedDispatch();
                if (!dispatch) return;
                const auto* api = ingress(); auto current = authenticated(sender);
                if (!api || !current || current->value.trusted_xuid != targetXuid
                    || std::memcmp(&current->value.trusted_uuid, &target, sizeof(target))) return;
                current->bindName();
                EcNativeActionCompletionRequest request{sizeof(request), EC_NATIVE_INGRESS_STRUCT_VERSION};
                request.request_id = requestId(); request.player = current->value; request.pending_action = action;
                request.selected_button = cancelled || selected < 0 || selected >= count ? -1 : selected;
                std::array<char, EC_NATIVE_MAX_REPLY_UTF8_BYTES> storage{};
                EcUtf8Buffer output{storage.data(), static_cast<uint32_t>(storage.size()), 0};
                EcNativeReply response{sizeof(response), EC_NATIVE_INGRESS_STRUCT_VERSION};
                const auto status = api->complete_action(api->bridge_nonce, &request, &response, &output);
                if (status == EC_BUFFER_TOO_SMALL || !output.required || output.required > storage.size()) return;
                sender.sendMessage(std::string_view(storage.data(), output.required-1));
            } catch (...) { log(EM_LOG_ERROR, "Core form completion failed safely"); }
        });
    }
    void commandText(CommandOrigin const& origin, CommandOutput& output, std::string_view input) {
        try {
            auto dispatch = host.guardTrustedDispatch();
            if (!dispatch) { output.error("EternalCore is not ready"); return; }
            const auto* api = ingress();
            if (!api) { output.error("EternalCore is not ready"); return; }
            EcNativeCommandRequest request{sizeof(request), EC_NATIVE_INGRESS_STRUCT_VERSION};
            request.request_id = requestId();
            request.command_text = view(input);
            std::optional<Identity> identity;
            Player* player = nullptr;
            if (origin.getOriginType() == CommandOriginType::Player) {
                auto* entity = origin.getEntity();
                if (!entity || !entity->isPlayer()) { output.error("Authenticated player origin required"); return; }
                player = static_cast<Player*>(entity); identity = authenticated(*player);
                // Do not treat a delegated command as a direct authenticated Owner/player action.
                if(!(origin.getSourceId()==player->getNetworkIdentifier())||origin.getSourceSubId()!=player->getClientSubId()) {
                    output.error("Please run this command from your authenticated game client");return;
                }
                if (!identity) { output.error("BDS full authentication required"); return; }
                identity->bindName(); request.player = identity->value; request.origin = EC_NATIVE_ORIGIN_PLAYER;
            } else if (origin.getOriginType() == CommandOriginType::DedicatedServer) request.origin = EC_NATIVE_ORIGIN_SERVER_CONSOLE;
            else { output.error("Unsupported command origin"); return; }
            std::array<char, EC_NATIVE_MAX_REPLY_UTF8_BYTES> storage{};
            EcUtf8Buffer text{storage.data(), static_cast<uint32_t>(storage.size()), 0};
            EcNativeReply reply{sizeof(reply), EC_NATIVE_INGRESS_STRUCT_VERSION};
            const auto status = api->native_command(api->bridge_nonce, &request, &reply, &text);
            if (status == EC_BUFFER_TOO_SMALL || !text.required || text.required > storage.size()) { output.error("Core diagnostic reply unavailable"); return; }
            const std::string payload(storage.data(), text.required-1);
            if (status != EC_OK || reply.result != EC_OK) { output.error(payload); return; }
            if (reply.flags & EC_NATIVE_REPLY_SIMPLE_FORM) {
                if (!player) { output.error("Player UI requires authenticated player origin"); return; }
                form(*player, reply, payload); output.success("Core authority validation form opened");
            } else output.success(payload);
        } catch (...) { output.error("Core native adapter failed safely"); }
    }
    void sweepConsignmentExpiry(Level& level) noexcept {
        try {
            if(!active||!host.onBoundThread())return;
            const auto now=std::chrono::steady_clock::now();
            if(now<nextConsignmentExpiry)return;
            nextConsignmentExpiry=now+std::chrono::seconds(12);
            auto dispatch=host.guardTrustedDispatch();
            if(!dispatch)return;
            const auto world=worldValidation.consignmentExpiryWorld(level);
            if(!world)return;
            const EmServiceRequest q{sizeof(q),EM_STRUCT_VERSION,
                {EC_NATIVE_CONSIGNMENT_EXPIRY_SERVICE,sizeof(EC_NATIVE_CONSIGNMENT_EXPIRY_SERVICE)-1,0},
                EC_NATIVE_CONSIGNMENT_EXPIRY_MAJOR,EC_NATIVE_CONSIGNMENT_EXPIRY_MINOR,0,0};
            EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
            if(host.queryService(q,ref)!=EM_OK||!ref.generation||ref.reserved||
               ref.table_size<sizeof(EcNativeConsignmentExpiryApi)||!ref.table)return;
            const auto* api=static_cast<const EcNativeConsignmentExpiryApi*>(ref.table);
            if(api->struct_size!=sizeof(*api)||api->struct_version!=EC_NATIVE_CONSIGNMENT_EXPIRY_VERSION||
               api->api_major!=EC_NATIVE_CONSIGNMENT_EXPIRY_MAJOR||api->api_minor!=EC_NATIVE_CONSIGNMENT_EXPIRY_MINOR||
               !api->sweep)return;
            (void)api->sweep(*world); // Database-only; no player or engine stacks are touched.
        }catch(...){}
    }
    static bool inventoryMode(Player& player) {
        return player.getPlayerGameType()==GameType::Survival||
               player.getPlayerGameType()==GameType::Adventure;
    }
    void acquisitionPayout(CommandOrigin const& origin,CommandOutput& output,std::string_view args) noexcept {
        using namespace eternal::sdk;
        const auto pending=[&] {output.error("原收购结果待核验。只用 recover 原单，不要重新交货或提交新报价。");};
        try {
            const bool confirm=args.starts_with("confirm ");
            if(!confirm&&!args.starts_with("recover ")) {
                output.error("用法：/ecore acquisition confirm|recover <本人原收购单号>。");return;
            }
            args.remove_prefix(8);
            std::int64_t order=0;
            const auto parsed=std::from_chars(args.data(),args.data()+args.size(),order);
            if(args.empty()||args.front()<'1'||args.front()>'9'||parsed.ec!=std::errc{}||
               parsed.ptr!=args.data()+args.size()||order<=0) {
                output.error("请填写准确原收购单号。");return;
            }
            if(!active||!host.onBoundThread()||origin.getOriginType()!=CommandOriginType::Player||
               !origin.getEntity()||!origin.getEntity()->isPlayer()) {
                output.error("收购到账仅限本人认证游戏会话。");return;
            }
            auto& player=*static_cast<Player*>(origin.getEntity());
            if(!(origin.getSourceId()==player.getNetworkIdentifier())||origin.getSourceSubId()!=player.getClientSubId()||
               !inventoryMode(player)||!player.isPlayerInitialized()||player.isLoading()) {
                output.error("请由本人在生存或冒险模式提交。");return;
            }
            auto dispatch=host.guardTrustedDispatch();
            auto identity=authenticated(player);
            const auto session=liveSession(player);
            const auto world=worldValidation.acquisitionWorld(player);
            const auto* gate=ingress();
            if(!dispatch||!identity||!session||!world||!gate||!gate->instance_epoch) {
                output.error("当前没有可核验的隔离存档或游戏会话，未开始新付款。");return;
            }
            identity->bindName();
            const auto alive=[&] {
                const auto current=liveSession(player);
                const auto save=worldValidation.acquisitionWorld(player);
                return current&&save&&acquisitionIdEqual(current->id,session->id)&&
                    current->generation==session->generation&&acquisitionIdEqual(*save,*world)&&inventoryMode(player);
            };
            const auto service=[&]<class T>(std::string_view name)->const T* {
                const EmServiceRequest request{sizeof(request),EM_STRUCT_VERSION,
                    {name.data(),static_cast<uint32_t>(name.size()),0},EC_ACQUISITION_PAYOUT_MAJOR,
                    EC_ACQUISITION_PAYOUT_MINOR,0,0};
                EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
                if(host.queryService(request,ref)!=EM_OK||!ref.generation||!ref.table||ref.reserved||
                   ref.table_size<sizeof(T)||ref.api_major!=EC_ACQUISITION_PAYOUT_MAJOR||
                   ref.api_minor<EC_ACQUISITION_PAYOUT_MINOR)return nullptr;
                const auto* t=static_cast<const T*>(ref.table);
                return t->struct_size==sizeof(T)&&t->struct_version==EC_ACQUISITION_PAYOUT_VERSION&&
                    t->api_major==EC_ACQUISITION_PAYOUT_MAJOR&&t->api_minor==EC_ACQUISITION_PAYOUT_MINOR&&t->execute?
                    t:nullptr;
            };
            const auto* commercial=service.operator()<EcAcquisitionApprovalApi>(EC_ACQUISITION_APPROVAL_SERVICE);
            const auto* ledger=service.operator()<EcAcquisitionEarningApi>(EC_ACQUISITION_EARNING_SERVICE);
            if(!commercial||!ledger) {output.error("专用隔离收购政策尚未启用。");return;}
            EcAcquisitionApprovalRequest q{sizeof(q),EC_ACQUISITION_PAYOUT_VERSION,EC_ACQUISITION_READ,0,
                *world,session->id,{},order};
            EcAcquisitionApprovalReply local{sizeof(local),EC_ACQUISITION_PAYOUT_VERSION};
            const auto validLocal=[&](const EcAcquisitionApprovalReply& x) {
                return x.struct_size==sizeof(x)&&x.struct_version==EC_ACQUISITION_PAYOUT_VERSION&&!x.reserved&&
                    (x.flags==0||x.flags==EC_ACQUISITION_STAGED||
                     x.flags==(EC_ACQUISITION_STAGED|EC_ACQUISITION_RECORDED))&&
                    acquisitionOriginValid(x.origin)&&x.origin.order_id==order&&
                    acquisitionIdEqual(x.origin.world,*world)&&acquisitionIdEqual(x.origin.seller,session->id)&&
                    (x.flags?(acquisitionId(x.original_attempt)&&x.staged_at_ms>=x.origin.approved_at_ms):
                             (!acquisitionId(x.original_attempt)&&x.staged_at_ms==0))&&
                    (x.flags&EC_ACQUISITION_RECORDED?(acquisitionId(x.receipt)&&x.completed_at_ms>=x.staged_at_ms):
                                                     (!acquisitionId(x.receipt)&&x.completed_at_ms==0));
            };
            const auto status=commercial->execute(&q,nullptr,&local);
            if(status==EC_NOT_FOUND) {output.error("没有本人可核验的隔离批准单。");return;}
            if(status!=EC_OK||!validLocal(local)||!alive())return pending();
            EcAcquisitionEarnRequest earn{sizeof(earn),EC_ACQUISITION_PAYOUT_VERSION,EC_ACQUISITION_READ,0,
                identity->value,session->generation,local.origin,local.original_attempt,local.staged_at_ms};
            EcAcquisitionEarnReply proof{sizeof(proof),EC_ACQUISITION_PAYOUT_VERSION};
            const auto first=ledger->execute(gate->bridge_nonce,&earn,&proof);
            if(first!=EC_OK) {
                if(local.flags||first==EC_CONFLICT||first==EC_STORAGE_FAILURE||first==EC_PENDING)return pending();
                if(!confirm||first!=EC_NOT_FOUND) {
                    output.error("未开始新的入账。需要当前原报价和精确的 Core 单笔授权。");return;
                }
                if(!alive())return pending();
                // Stage once, with the original exact quote, before the only write call.
                q.action=EC_ACQUISITION_BEGIN;q.attempted_request=requestId();
                EcAcquisitionApprovalReply staged{sizeof(staged),EC_ACQUISITION_PAYOUT_VERSION};
                if(!acquisitionId(q.attempted_request)||commercial->execute(&q,nullptr,&staged)!=EC_OK||
                   !validLocal(staged)||staged.flags!=EC_ACQUISITION_STAGED||
                   !acquisitionIdEqual(staged.original_attempt,q.attempted_request)||
                   !sameAcquisitionOrigin(staged.origin,local.origin)||!alive())return pending();
                local=staged;
                earn.action=EC_ACQUISITION_BEGIN;earn.original_attempt=staged.original_attempt;
                earn.staged_at_ms=staged.staged_at_ms;
                proof={sizeof(proof),EC_ACQUISITION_PAYOUT_VERSION};
                const auto applied=ledger->execute(gate->bridge_nonce,&earn,&proof);
                // Read the exact original even if the write reply was interrupted;
                // this can recover only a committed receipt, never execute again.
                (void)applied;
                if(!alive())return pending();
                earn.action=EC_ACQUISITION_READ;
                proof={sizeof(proof),EC_ACQUISITION_PAYOUT_VERSION};
                if(ledger->execute(gate->bridge_nonce,&earn,&proof)!=EC_OK)return pending();
            }
            if(!local.flags||proof.struct_size!=sizeof(proof)||proof.struct_version!=EC_ACQUISITION_PAYOUT_VERSION||
               !acquisitionOriginValid(proof.origin)||!sameAcquisitionOrigin(proof.origin,local.origin)||
               !acquisitionId(proof.receipt)||!acquisitionIdEqual(proof.original_attempt,local.original_attempt)||
               proof.staged_at_ms!=local.staged_at_ms||proof.completed_at_ms<local.staged_at_ms||
               !alive())return pending();
            q.action=EC_ACQUISITION_FINISH;q.attempted_request={};
            EcAcquisitionApprovalReply closed{sizeof(closed),EC_ACQUISITION_PAYOUT_VERSION};
            if(commercial->execute(&q,&proof,&closed)!=EC_OK||!validLocal(closed)||
               closed.flags!=(EC_ACQUISITION_STAGED|EC_ACQUISITION_RECORDED)||
               !sameAcquisitionOrigin(closed.origin,proof.origin)||
               !acquisitionIdEqual(closed.original_attempt,proof.original_attempt)||
               !acquisitionIdEqual(closed.receipt,proof.receipt)||closed.completed_at_ms!=proof.completed_at_ms)
                return pending();
            const auto fraction=std::to_string(closed.origin.amount_minor%100);
            output.success("Core 原收购已入账 "+std::to_string(closed.origin.amount_minor/100)+"."+
                (fraction.size()==1?"0":"")+fraction+" 两；整批托管已收讫，不会重复付款。");
        } catch (...) {pending();}
    }
    const EcCommerceInventoryApi* inventoryService(bool withPlan=false) {
        if(!active||!host.onBoundThread())return nullptr;
        // Only the isolated Commerce validation build publishes this Host-only service.
        const auto minor=withPlan?EC_COMMERCE_INVENTORY_MINOR:EC_COMMERCE_INVENTORY_BASE_MINOR;
        const auto size=withPlan?sizeof(EcCommerceInventoryApi):EC_COMMERCE_INVENTORY_V1_1_SIZE;
        const EmServiceRequest request{sizeof(EmServiceRequest),EM_STRUCT_VERSION,
            {EC_COMMERCE_INVENTORY_SERVICE,sizeof(EC_COMMERCE_INVENTORY_SERVICE)-1,0},
            EC_COMMERCE_INVENTORY_MAJOR,minor,0,0};
        EmServiceReference reference{sizeof(EmServiceReference),EM_STRUCT_VERSION};
        if(host.queryService(request,reference)!=EM_OK||reference.table_size<size)return nullptr;
        const auto* api=static_cast<const EcCommerceInventoryApi*>(reference.table);
        if(!api||api->struct_size<size||api->struct_size>reference.table_size||
           api->api_major!=EC_COMMERCE_INVENTORY_MAJOR||api->api_minor<minor||
           api->reserved||!api->take||!api->claim||(withPlan&&(!api->claim_if_attempt||!api->claim_with_plan)))
            return nullptr;
        return api;
    }
    EcStatus claimInventory(Player& player,EcPlayerId actor,std::uint64_t id,
                            std::optional<std::int64_t> expectedAttempt={}) {
        if(!inventoryMode(player))return EC_DENIED;
        const auto* api=inventoryService(true);
        if(!api)return EC_NOT_READY; // Do not bypass the slot plan on an older provider.
        InventoryWork work{&player,-1,false};
        // Do not capture the provider or the callbacks across form events.
        const auto attempt=expectedAttempt?static_cast<std::uint64_t>(*expectedAttempt):UINT64_MAX;
        return api->claim_with_plan(actor,id,attempt,prepareClaimStack,applyStack,&work);
    }
    EcStatus historicalMakeupItems(Player& player,std::int64_t missed,bool advance,
                                  EcMakeupMaterialProof& proof) noexcept {
        const auto* api=ingress();auto who=authenticated(player);const auto session=liveSession(player);
        if(!api||!who||!session||!inventoryMode(player)||!player.isPlayerInitialized()||player.isLoading())
            return EC_DENIED;
        who->bindName();
        InventoryWork work{&player,-1,false};
        work.makeupLevel=&player.getLevel();
        return life_ledger::historicalMakeupMaterial(host,modDirectory,player.getLevel(),*api,who->value,
            session->id,session->generation,missed,advance,advance?requestId():EcRequestId{},
            prepareClaimStack,applyStack,&work,proof);
    }
    void inventoryCommand(CommandOrigin const& origin, CommandOutput& output, const NativeParams& params) {
        try {
            auto dispatch = host.guardTrustedDispatch();
            if (!dispatch || !active || origin.getOriginType() != CommandOriginType::Player) {
                output.error("Commerce inventory requires an authenticated player"); return;
            }
            auto* entity=origin.getEntity();
            if (!entity || !entity->isPlayer()) { output.error("Player required"); return; }
            auto* player=static_cast<Player*>(entity);
            const auto actor=liveActor(*player);
            if(!actor){output.error("Core session required");return;}
            if(!inventoryMode(*player)){
                output.error("Commerce inventory requires survival or adventure mode");return;
            }
            const auto* api=inventoryService();
            if(!api){output.error("Commerce inventory is not enabled");return;}
            const std::string_view args(params.request.mText);
            if (args=="deposit"||args=="deposit-acquisition"||args=="deposit-consignment") {
                const bool earning=args=="deposit-acquisition",consignment=args=="deposit-consignment";
                const bool isolate=earning||consignment;
                std::optional<EcId128> world;
                const EcAcquisitionIntakeApi* intake=nullptr;
                if(isolate) {
                    if(!(origin.getSourceId()==player->getNetworkIdentifier())||
                       origin.getSourceSubId()!=player->getClientSubId()||!player->isPlayerInitialized()||player->isLoading()) {
                        output.error("请从本人客户端进入隔离存档后提交。");return;
                    }
                    world=earning?worldValidation.acquisitionWorld(*player):
                        worldValidation.consignmentExpiryWorld(player->getLevel());
                    const EmServiceRequest q{sizeof(q),EM_STRUCT_VERSION,
                        {EC_ACQUISITION_INTAKE_SERVICE,sizeof(EC_ACQUISITION_INTAKE_SERVICE)-1,0},
                        EC_ACQUISITION_PAYOUT_MAJOR,EC_ACQUISITION_PAYOUT_MINOR,0,0};
                    EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
                    if(!world||host.queryService(q,ref)!=EM_OK||!ref.generation||ref.reserved||
                       ref.table_size<sizeof(EcAcquisitionIntakeApi)||!ref.table) {
                        output.error("当前未绑定专用隔离商贸存档，不扣物品。");return;
                    }
                    intake=static_cast<const EcAcquisitionIntakeApi*>(ref.table);
                    if(intake->struct_size!=sizeof(*intake)||intake->struct_version!=EC_ACQUISITION_PAYOUT_VERSION||
                       intake->api_major!=EC_ACQUISITION_PAYOUT_MAJOR||intake->api_minor!=EC_ACQUISITION_PAYOUT_MINOR||
                       !intake->take) {output.error("隔离商贸托管版本不符，不扣物品。");return;}
                }
                InventoryWork work{player,player->getSelectedItemSlot(),true};
                const auto& stack=player->getSelectedItem();
                if(restrictedInventoryItem(stack)){
                    output.error("手册、管理时钟及受保护物品不能托管、收购或寄售。");return;
                }
                const auto encoded=encodeStack(stack);
                if (encoded.empty() || work.slot<0 || work.slot>8) { output.error("Select a supported item stack"); return; }
                work.sourceCount=stack.mCount;
                const auto item=stack.getTypeName();
                const auto restored=decodeStack(encoded);
                // No intake for engine data the current release cannot restore exactly.
                if (!restored || encodeStack(*restored)!=encoded) { output.error("This item cannot be stored faithfully"); return; }
                const auto name=stack.getDescriptionName();
                const std::string_view display=name.empty() || name.size()>256 ?
                    std::string_view(item) : std::string_view(name);
                std::array<char,80> storage{};
                EcUtf8Buffer reply{storage.data(),static_cast<uint32_t>(storage.size()),0};
                const auto submit=requestId();
                const auto slot=static_cast<uint32_t>(work.slot),count=static_cast<uint32_t>(work.sourceCount);
                if(earning&&!eternal::sdk::recyclePrice(item)) {
                    output.error("此物品不在收购报价目录内；未扣取。");return;
                }
                const auto result=isolate?
                    intake->take(*world,*actor,submit,slot,count,view(item),view(encoded),view(display),applyStack,&work,&reply):
                    api->take(*actor,submit,slot,count,view(item),view(encoded),view(display),applyStack,&work,&reply);
                if (result==EC_PENDING && reply.required>1 && reply.required<=storage.size()) {
                    const std::string ref(storage.data(),reply.required-1);
                    output.success("Deposit pending saved-inventory review: "+ref+" (not listable yet)");
                } else if (result==EC_PENDING) {
                    output.error("An inventory review is pending. Do not retry the handoff.");
                } else {
                    output.error("Deposit not confirmed. Check inventory before a new attempt.");
                }
                return;
            }
            if (args.starts_with("claim ")) {
                const auto idText=args.substr(6);
                uint64_t id{};
                const auto parsed=std::from_chars(idText.data(),idText.data()+idText.size(),id);
                if (parsed.ec!=std::errc{} || parsed.ptr!=idText.data()+idText.size() || !id) {
                    output.error("Usage: /ecore custody claim <deliveryId>"); return;
                }
                const auto result=claimInventory(*player,*actor,id);
                if (result==EC_OK) output.success("Delivery already reconciled");
                else if (result==EC_PENDING)
                    output.success("Delivery pending saved-inventory review; do not retry the handoff");
                else if (result==EC_NOT_FOUND) output.error("Delivery not found");
                else if (result==EC_NOT_READY) output.error("Delivery still pending; free an inventory slot before retrying");
                else output.error("Delivery not confirmed; no automatic retry");
                return;
            }
            output.error("Usage: /ecore custody deposit | claim <deliveryId>");
        } catch (...) { output.error("Commerce inventory action not confirmed"); }
    }
    bool showEventPass(Player& player,std::function<bool(Player&)> parentMenu={}) {
        try {
            auto guard=host.guardTrustedDispatch();
            if(!guard||!active||!host.onBoundThread()||player.isSimulated()||!player.isPlayerInitialized()||player.isLoading()||!player.isInWorld())return false;
            const auto session=liveSession(player);const auto* core=session?ingress():nullptr;
            const auto svc=event_pass::service(host);if(!core||!core->instance_epoch||!svc.api)return false;
            auto& cooldown=sessions.at(&player).eventPassAfter;
            const auto now=std::chrono::steady_clock::now();
            if(now<cooldown){player.sendMessage("请稍候一秒再打开活动报名表。");return true;}
            cooldown=now+std::chrono::seconds(1);
            return event_pass::show(player,svc,session->id,[weak=std::weak_ptr<PanelAccess>(panelAccess),s=*session,
                parentMenu=std::move(parentMenu),epoch=core->instance_epoch,provider=svc.generation,until=std::chrono::steady_clock::now()+std::chrono::minutes(2)]
                (Player& who,std::string_view digest){
                auto handle=weak.lock();if(!handle)return;
                const std::lock_guard lock(handle->mutex);auto* self=handle->owner;
                if(!self||!self->active||!self->host.onBoundThread())return;
                auto dispatch=self->host.guardTrustedDispatch();if(!dispatch)return;
                if(!who.isPlayerInitialized()||who.isLoading()||!who.isInWorld()||who.isSimulated())return;
                const auto current=self->liveSession(who);const auto* api=current?self->ingress():nullptr;
                const auto service=event_pass::service(self->host);
                if(!api||api->instance_epoch!=epoch||!service.api||service.generation!=provider||
                   current->generation!=s.generation||current->id.low!=s.id.low||current->id.high!=s.id.high||
                   std::chrono::steady_clock::now()>=until || (parentMenu && !parentMenu(who))){who.sendMessage("活动表单已失效，请重新打开。");return;}
                uint32_t state=EW_TICKET_ERROR;EwTicketRow row{};
                if(service.api->use(current->id,handbook::view(digest),&state,&row)!=EM_OK)state=EW_TICKET_ERROR;
                event_pass::result(who,state,row);
            });
        }catch(...){return false;}
    }
    void openContentEditor(CommandOrigin const& origin,CommandOutput& output) {
        try {
            if(!active || !host.onBoundThread() || origin.getOriginType()!=CommandOriginType::Player) {
                output.error("公告编审台仅可由已认证玩家打开。");return;
            }
            auto* entity=origin.getEntity();
            if(!entity || !entity->isPlayer()) {output.error("公告编审台需要玩家会话。");return;}
            auto& player=*static_cast<Player*>(entity);
            if(!liveActor(player)) {output.error("玩家会话不可用，请重新连接。");return;}
            const auto session=sessions.at(&player);
            const auto* initial=ingress();
            if(!initial || !initial->instance_epoch) {output.error("公告编审台暂不可用。");return;}
            const auto epoch=initial->instance_epoch;
            const auto expires=std::chrono::steady_clock::now()+std::chrono::minutes(2);
            auto invoke=[weak=std::weak_ptr<PanelAccess>{panelAccess},session,epoch,expires](
                Player& sender,const content_editor::wire::Request& input)->std::optional<content_editor::Reply> {
                auto lease=weak.lock();
                if(!lease) return {};
                std::lock_guard lock(lease->mutex);
                auto* self=lease->owner;
                if(!self) return {};
                auto dispatch=self->host.guardTrustedDispatch();
                if(!dispatch || !self->active || std::chrono::steady_clock::now()>=expires) return {};
                const auto current=self->sessions.find(&sender);
                if(current==self->sessions.end() || current->second.generation!=session.generation ||
                   current->second.player.low!=session.player.low || current->second.player.high!=session.player.high ||
                   current->second.xuid!=session.xuid ||
                   std::memcmp(&current->second.client,&session.client,sizeof(EcUuid))) return {};
                auto identity=authenticated(sender);
                const auto* api=self->ingress();
                if(!identity || !api || api->instance_epoch!=epoch ||
                   identity->value.trusted_xuid!=session.xuid ||
                   std::memcmp(&identity->value.client_uuid,&session.client,sizeof(EcUuid))) return {};
                const auto command=content_editor::wire::command(input);
                if(command.empty() || command.size()>EC_NATIVE_MAX_COMMAND_UTF8_BYTES) return {};
                identity->bindName();
                EcNativeCommandRequest request{sizeof(request),EC_NATIVE_INGRESS_STRUCT_VERSION};
                request.origin=EC_NATIVE_ORIGIN_PLAYER;
                request.request_id=self->requestId();
                request.player=identity->value;
                request.command_text=view(command);
                std::array<char,EC_NATIVE_MAX_REPLY_UTF8_BYTES> storage{};
                EcUtf8Buffer text{storage.data(),static_cast<uint32_t>(storage.size()),0};
                EcNativeReply response{sizeof(response),EC_NATIVE_INGRESS_STRUCT_VERSION};
                const auto status=api->native_command(api->bridge_nonce,&request,&response,&text);
                if(status!=response.result || response.struct_size!=sizeof(response) ||
                   response.struct_version!=EC_NATIVE_INGRESS_STRUCT_VERSION ||
                   response.reserved || response.pending_action.low || response.pending_action.high ||
                   (response.flags & ~EC_NATIVE_REPLY_DEVELOPMENT_ONLY) ||
                   text.data!=storage.data() || text.capacity!=storage.size() ||
                   text.required<2 || text.required>storage.size() || storage[text.required-1]!=0 ||
                   std::memchr(storage.data(),0,text.required-1)) return {};
                return content_editor::Reply{status,std::string(storage.data(),text.required-1)};
            };
            if(content_editor::open(player,std::move(invoke))) output.success("已请求打开江湖公告编审台。");
            else output.error("编审台未启用、无内容管理权限或暂不可用。");
        } catch (...) {output.error("公告编审台暂不可用。");}
    }
    static bool clockPlayer(Player& p) {
        return inventoryMode(p)&&p.isPlayerInitialized()&&!p.isLoading()&&p.isInWorld()&&p.isAlive();
    }
    bool openManagementFor(Player& player,bool clock=false,const ItemStack* gesture=nullptr) {
        try {
            auto dispatch=host.guardTrustedDispatch();
            if(!dispatch||!active||!liveActor(player))return false;
            auto found=sessions.find(&player);
            if(found==sessions.end())return false;
            if(clock){
                const auto now=std::chrono::steady_clock::now();
                if(now<found->second.managementClockAfter||!clockPlayer(player)||
                   !native_management_clock::hasSeal(player.getSelectedItem()))return false;
                // Rate-limit successes and failures before private file work.
                found->second.managementClockAfter=now+std::chrono::seconds(2);
            }
            const auto session=found->second;
            const auto* initial=ingress();
            if (!initial || !initial->instance_epoch)return false;
            const auto epoch=initial->instance_epoch;
            const auto expires=std::chrono::steady_clock::now()+std::chrono::minutes(2);
            auto raw=[weak=std::weak_ptr<PanelAccess>{panelAccess},session,epoch,expires](Player& sender,std::string_view command)
                    ->std::optional<std::string> {
                // Do not hold the original engine player or a DLL service
                // pointer across form callbacks. Re-authenticate on every page.
                auto lease=weak.lock();
                if (!lease) return {};
                std::lock_guard lock(lease->mutex);
                auto* self=lease->owner;
                if (!self) return {};
                auto dispatch=self->host.guardTrustedDispatch();
                if (!dispatch || !self->active || std::chrono::steady_clock::now()>=expires) return {};
                const auto current=self->sessions.find(&sender);
                if (current==self->sessions.end() || current->second.generation!=session.generation ||
                    current->second.player.low!=session.player.low || current->second.player.high!=session.player.high ||
                    current->second.xuid!=session.xuid ||
                    std::memcmp(&current->second.client,&session.client,sizeof(EcUuid))) return {};
                auto identity=authenticated(sender);
                const auto* api=self->ingress();
                if (!identity || !api || api->instance_epoch!=epoch ||
                    identity->value.trusted_xuid!=session.xuid ||
                    std::memcmp(&identity->value.client_uuid,&session.client,sizeof(EcUuid))) return {};
                if(command.empty())return {};
                identity->bindName();
                EcNativeCommandRequest request{sizeof(request),EC_NATIVE_INGRESS_STRUCT_VERSION};
                request.origin=EC_NATIVE_ORIGIN_PLAYER;
                request.request_id=self->requestId();
                request.player=identity->value;
                request.command_text=view(command);
                std::array<char,EC_NATIVE_MAX_REPLY_UTF8_BYTES> storage{};
                EcUtf8Buffer text{storage.data(),static_cast<uint32_t>(storage.size()),0};
                EcNativeReply response{sizeof(response),EC_NATIVE_INGRESS_STRUCT_VERSION};
                if (api->native_command(api->bridge_nonce,&request,&response,&text)!=EC_OK ||
                    response.result!=EC_OK || (response.flags & ~EC_NATIVE_REPLY_DEVELOPMENT_ONLY) ||
                    !text.required || text.required>storage.size() || storage[text.required-1]!=0)
                    return {};
                return std::string(storage.data(),text.required-1);
            };
            constexpr std::string_view clockAccess="invoke management cases clock-access";
            std::function<bool(Player&)> clockCheck;
            if(clock){
                const auto role=management_panel::clockAccess(raw(player,clockAccess));
                if(!role)return false;
                const auto item=native_management_clock::read(modDirectory,player,session.player,gesture);
                if(!item)return false;
                clockCheck=[weak=std::weak_ptr<PanelAccess>{panelAccess},raw,saved=*item,role=*role,
                            session,clockAccess](Player& player) noexcept {
                    try {
                        const auto access=weak.lock();
                        if(!access)return false;
                        const std::lock_guard lock(access->mutex);
                        auto* self=access->owner;
                        if(!self||!self->active||!self->host.onBoundThread()||!clockPlayer(player)||
                           !native_management_clock::hasSeal(player.getSelectedItem()))return false;
                        const auto currentRole=management_panel::clockAccess(raw(player,clockAccess));
                        if(!currentRole||*currentRole!=role)return false;
                        const auto item=native_management_clock::read(self->modDirectory,player,session.player);
                        const auto same=[](EcId128 a,EcId128 b){return a.low==b.low&&a.high==b.high;};
                        return item&&same(item->world,saved.world)&&same(item->approval,saved.approval)&&
                            same(item->serial,saved.serial)&&item->evidenceHash==saved.evidenceHash;
                    }catch(...){return false;}
                };
            }
            management_panel::Invoke invoke{
                [raw,clockCheck](Player& player,management_panel::Page page)->std::optional<std::string> {
                    if(clockCheck&&!clockCheck(player))return {};
                    return raw(player,management_panel::nativeCommand(page));
                },
                clockCheck
            };
            return management_panel::open(player,std::move(invoke));
        }catch(...){return false;}
    }
    void openManagement(CommandOrigin const& origin, CommandOutput& output,bool clock=false) {
        try {
            if (!active || !host.onBoundThread() || origin.getOriginType()!=CommandOriginType::Player) {
                output.error("管理台需要已认证的玩家会话。"); return;
            }
            auto* entity=origin.getEntity();
            if (!entity || !entity->isPlayer()) {output.error("管理台需要玩家身份。");return;}
            auto& player=*static_cast<Player*>(entity);
            if(!(origin.getSourceId()==player.getNetworkIdentifier())||
               origin.getSourceSubId()!=player.getClientSubId()){
                output.error("请使用本人当前游戏客户端打开管理台。");return;
            }
            if(openManagementFor(player,clock))output.success("管理台已打开。");
            else output.error(clock?"未核验本人手持管理时钟或当前管理职司。":"管理台未启用或暂不可用。");
        }catch(...){output.error("管理台暂不可用。");}
    }
    void openWorldHomes(CommandOrigin const& origin,CommandOutput& output) {
        try {
            if (!active || !host.onBoundThread() || origin.getOriginType()!=CommandOriginType::Player) {
                output.error("居所表单仅供已认证玩家使用。"); return;
            }
            auto* entity=origin.getEntity();
            if (!entity || !entity->isPlayer()) {output.error("居所表单需要玩家会话。");return;}
            auto& player=*static_cast<Player*>(entity);
            if (!(origin.getSourceId()==player.getNetworkIdentifier()) ||
                origin.getSourceSubId()!=player.getClientSubId()) {
                output.error("居所表单需要本人直接连接。"); return;
            }
            const auto scope=worldValidation.privateHomeLease(player);
            const auto* coreApi=ingress();
            const auto current=sessions.find(&player);
            if (!scope || !coreApi || !coreApi->instance_epoch || current==sessions.end()) {
                output.error("当前存档未开放居所表单，或玩家会话不可核验。"); return;
            }
            const auto opened=current->second;
            const auto epoch=coreApi->instance_epoch;
            const auto expires=std::chrono::steady_clock::now()+std::chrono::minutes(2);
            auto invoke=[weak=std::weak_ptr<PanelAccess>{panelAccess},opened,scope=*scope,epoch,expires](
                Player& sender,const std::optional<home_panel::Mutation>& change)
                    ->std::optional<home_panel::Reply> {
                const auto lease=weak.lock();
                if (!lease) return {};
                const std::lock_guard lock(lease->mutex);
                auto* self=lease->owner;
                if (!self) return {};
                auto dispatch=self->host.guardTrustedDispatch();
                if (!dispatch || !self->active || std::chrono::steady_clock::now()>=expires) return {};
                const auto session=self->sessions.find(&sender);
                if (session==self->sessions.end() || session->second.generation!=opened.generation ||
                    session->second.player.low!=opened.player.low || session->second.player.high!=opened.player.high ||
                    session->second.xuid!=opened.xuid ||
                    std::memcmp(&session->second.client,&opened.client,sizeof(EcUuid))) return {};
                const auto now=self->worldValidation.privateHomeLease(sender);
                if (!now || now->providerGeneration!=scope.providerGeneration ||
                    now->world.low!=scope.world.low || now->world.high!=scope.world.high) return {};
                auto identity=authenticated(sender);
                const auto* api=self->ingress();
                if (!identity || !api || api->instance_epoch!=epoch ||
                    identity->value.trusted_xuid!=opened.xuid ||
                    std::memcmp(&identity->value.client_uuid,&opened.client,sizeof(EcUuid))) return {};
                if (change && change->action==home_panel::Action::Ride) {
                    const auto revision=home_panel::decodeRevision(change->expected.revision);
                    if (!revision || change->expected.flags ||
                        !self->worldValidation.ordinaryHomeAvailable(sender)) return {};
                    identity->bindName();
                    self->worldValidation.visitOrdinaryHome(sender,change->expected.number,*revision,identity->value,*api);
                    return home_panel::Reply{EC_PENDING,{}}; // This form must not use sender again.
                }
                if (change && (change->action==home_panel::Action::Inspect ||
                               change->action==home_panel::Action::Share)) {
                    const auto revision=home_panel::decodeRevision(change->expected.revision);
                    if (!revision || (change->expected.flags&2)) return {};
                    const auto result=change->action==home_panel::Action::Share
                        ?self->worldValidation.publishHomeSlot(sender,change->expected.number,*revision)
                        :self->worldValidation.inspectPrivateHomeSlot(sender,change->expected.number,*revision);
                    return home_panel::Reply{result,{}};
                }
                const auto command=home_panel::command(scope.world,change);
                if (command.empty() || command.size()>EC_NATIVE_MAX_COMMAND_UTF8_BYTES) return {};
                identity->bindName();
                EcNativeCommandRequest request{sizeof(request),EC_NATIVE_INGRESS_STRUCT_VERSION};
                request.origin=EC_NATIVE_ORIGIN_PLAYER;
                request.request_id=self->requestId();
                request.player=identity->value;
                request.command_text=view(command);
                std::array<char,EC_NATIVE_MAX_REPLY_UTF8_BYTES> storage{};
                EcUtf8Buffer text{storage.data(),static_cast<std::uint32_t>(storage.size()),0};
                EcNativeReply response{sizeof(response),EC_NATIVE_INGRESS_STRUCT_VERSION};
                const auto status=api->native_command(api->bridge_nonce,&request,&response,&text);
                if (status!=response.result || response.struct_size!=sizeof(response) ||
                    response.struct_version!=EC_NATIVE_INGRESS_STRUCT_VERSION || response.reserved ||
                    response.pending_action.low || response.pending_action.high ||
                    (response.flags & ~EC_NATIVE_REPLY_DEVELOPMENT_ONLY) ||
                    text.data!=storage.data() || text.capacity!=storage.size() || text.required<2 ||
                    text.required>storage.size() || storage[text.required-1]!=0 ||
                    std::memchr(storage.data(),0,text.required-1)) return {};
                return home_panel::Reply{status,change && change->action!=home_panel::Action::Atlas ? std::string{} : std::string(storage.data(),text.required-1),
                    !change && self->worldValidation.publicHomesAvailable(sender),
                    !change && self->worldValidation.ordinaryHomeAvailable(sender)};
            };
            if (home_panel::open(player,std::move(invoke))) output.success("已请求打开我的居所。");
            else output.error("居所表单暂不可用。");
        } catch (...) {output.error("居所表单暂不可用。");}
    }

    void homeOrderCommand(CommandOrigin const& origin,CommandOutput& output,std::string_view raw) {
        try {
            auto dispatch=host.guardTrustedDispatch();
            auto* entity=origin.getEntity();
            if (!dispatch || !active || origin.getOriginType()!=CommandOriginType::Player ||
                !entity || !entity->isPlayer()) {output.error("原单仅供本人认证会话查询。");return;}
            auto& player=*static_cast<Player*>(entity);
            if (!(origin.getSourceId()==player.getNetworkIdentifier()) ||
                origin.getSourceSubId()!=player.getClientSubId()) {output.error("原单需要本人直接连接。");return;}
            const bool release=raw.starts_with("release ");
            if (release) raw.remove_prefix(8);
            const auto order=home_panel::decodeRevision(raw);
            if ((!raw.empty() || release) && !order) {
                output.error("用法：/ecore home-order [原单号] 或 /ecore home-order release <原单号>。");return;
            }
            auto identity=authenticated(player);
            const auto* api=ingress();
            if (!identity || !api || !liveSession(player)) {output.error("原单暂不可查询。");return;}
            identity->bindName();
            const auto message=worldValidation.ordinaryHomeOrder(player,identity->value,*api,
                                                                 order.value_or(EcId128{}),release);
            if (message.empty()) output.error("原单暂不可核验，未确认退款或结算。");
            else output.success(message);
        } catch (...) {output.error("原单暂不可核验，未确认退款或结算。");}
    }

    void openDeathReturn(CommandOrigin const& origin,CommandOutput& output) {
        try {
            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch || !active || origin.getOriginType()!=CommandOriginType::Player) {
                output.error("仅本人认证会话可请求重返故地。");return;
            }
            auto* entity=origin.getEntity();
            if (!entity || !entity->isPlayer()) {output.error("需要本人直接连接。");return;}
            auto& player=*static_cast<Player*>(entity);
            if (!(origin.getSourceId()==player.getNetworkIdentifier()) ||
                origin.getSourceSubId()!=player.getClientSubId()) {output.error("需要本人直接连接。");return;}
            const auto who=liveSession(player);
            const auto* api=ingress();
            const auto offer=worldValidation.deathFareOffer(player);
            if (!who || !api || !offer) {
                output.error("当前会话没有可核验的原始死亡落点，或路线未启用。没有扣费。");return;
            }
            const auto expiry=std::chrono::steady_clock::now()+std::chrono::seconds(30);
            ll::form::SimpleForm form("重返故地",
                "仅返回本人本次会话最近一次已记录死亡的原位置。费用 150 两；抵达确认后结算并开始 300 秒冷却。"
                "出现断线或结果不明时会留下原单，不会自动重传或退款。可用 /ecore death-order 核验。");
            form.appendButton("确认托管 150 银两并前往");
            form.appendButton("取消");
            const auto used=std::make_shared<std::atomic_bool>(false);
            form.sendTo(player,[weak=std::weak_ptr<PanelAccess>(panelAccess),expiry,used,who=*who,offer=*offer,
                                epoch=api->instance_epoch](Player& sender,int choice,ll::form::FormCancelReason reason) {
                try {
                    if (reason || choice!=0 || used->exchange(true)) return;
                    const auto lease=weak.lock();
                    if (!lease) return;
                    const std::lock_guard lock(lease->mutex);
                    auto* self=lease->owner;
                    if (!self || std::chrono::steady_clock::now()>=expiry) return;
                    auto guard=self->host.guardTrustedDispatch();
                    if (!guard || !self->active) return;
                    const auto online=self->liveSession(sender);
                    auto auth=authenticated(sender);
                    const auto* ingress=self->ingress();
                    if (!online || online->generation!=who.generation || online->id.low!=who.id.low ||
                        online->id.high!=who.id.high || !auth || !ingress || ingress->instance_epoch!=epoch) return;
                    auth->bindName();
                    self->worldValidation.returnToDeath(sender,offer,auth->value,*ingress);
                    // Movement may replace the form's Player&. No use after the call.
                } catch (...) {}
            });
            output.success("已请求打开重返故地确认；没有扣费。");
        } catch (...) {output.error("重返故地确认暂不可用。");}
    }

    void deathOrderCommand(CommandOrigin const& origin,CommandOutput& output,std::string_view raw) {
        try {
            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch || !active || origin.getOriginType()!=CommandOriginType::Player) {
                output.error("重返故地原单仅供本人认证会话查询。");return;
            }
            auto* entity=origin.getEntity();
            if (!entity || !entity->isPlayer()) {output.error("原单需要本人直接连接。");return;}
            auto& player=*static_cast<Player*>(entity);
            if (!(origin.getSourceId()==player.getNetworkIdentifier()) ||
                origin.getSourceSubId()!=player.getClientSubId()) {output.error("原单需要本人直接连接。");return;}
            const bool release=raw.starts_with("release ");
            if (release) raw.remove_prefix(8);
            const auto order=home_panel::decodeRevision(raw);
            if ((!raw.empty() || release) && !order) {
                output.error("用法：/ecore death-order [原单号] 或 /ecore death-order release <原单号>。");return;
            }
            auto auth=authenticated(player);
            const auto* api=ingress();
            if (!auth || !api || !liveSession(player)) {output.error("原单暂不可查询。");return;}
            auth->bindName();
            const auto message=worldValidation.deathFareOrder(player,auth->value,*api,order.value_or(EcId128{}),release);
            if (message.empty()) output.error("原单暂不可核验，未确认退款或结算。");
            else output.success(message);
        } catch (...) {output.error("原单暂不可核验。");}
    }

    void openLandExpand(CommandOrigin const& origin,CommandOutput& output) {
        try {
            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch || !active || origin.getOriginType()!=CommandOriginType::Player) {
                output.error("仅本人认证会话可请求宅地扩建。");return;
            }
            auto* entity=origin.getEntity();
            if (!entity || !entity->isPlayer()) {output.error("需要本人直接连接。");return;}
            auto& player=*static_cast<Player*>(entity);
            if (!(origin.getSourceId()==player.getNetworkIdentifier()) ||
                origin.getSourceSubId()!=player.getClientSubId()) {output.error("需要本人直接连接。");return;}
            const auto who=liveSession(player);
            const auto* api=ingress();
            const auto offer=worldValidation.landExpansionOffer(player);
            if (!who || !api || !offer) {
                output.error("此处无法查到本人宅地的可验证下一阶。未扩建或扣费。");return;
            }
            const auto expiry=std::chrono::steady_clock::now()+std::chrono::seconds(30);
            const auto& g=offer->terms.geometry;
            const auto next=static_cast<int>(g.next_width);
            ll::form::SimpleForm form("我的宅地 · 扩建确认",
                "本人宅地 "+std::to_string(g.land_id)+"："+std::to_string(g.width)+"×"+std::to_string(g.width)+
                " → "+std::to_string(next)+"×"+std::to_string(next)+"。中心不变。新范围角点 ("+
                std::to_string(g.next_x0)+","+std::to_string(g.next_z0)+") 至 ("+
                std::to_string(g.next_x0+next-1)+","+std::to_string(g.next_z0+next-1)+")。\n"
                "需要声望 "+std::to_string(g.reputation_threshold)+"（不会扣声望）及 "+
                std::to_string(g.price_minor/100)+" 银两。确认后只处理这块地和这个范围；结果不明时保留原单。");
            form.appendButton("确认该范围与费用");
            form.appendButton("取消");
            const auto used=std::make_shared<std::atomic_bool>(false);
            form.sendTo(player,[weak=std::weak_ptr<PanelAccess>(panelAccess),expiry,used,who=*who,offer=*offer,
                                epoch=api->instance_epoch](Player& sender,int choice,ll::form::FormCancelReason reason) {
                try {
                    if (reason || choice!=0 || used->exchange(true)) return;
                    const auto lease=weak.lock();
                    if (!lease) return;
                    const std::lock_guard lock(lease->mutex);
                    auto* self=lease->owner;
                    if (!self || std::chrono::steady_clock::now()>=expiry) return;
                    auto guard=self->host.guardTrustedDispatch();
                    if (!guard || !self->active) return;
                    const auto online=self->liveSession(sender);
                    auto auth=authenticated(sender);
                    const auto* ingress=self->ingress();
                    if (!online || online->generation!=who.generation || online->id.low!=who.id.low ||
                        online->id.high!=who.id.high || !auth || !ingress || ingress->instance_epoch!=epoch) return;
                    auth->bindName();
                    self->worldValidation.buyLandExpansion(sender,offer,auth->value,*ingress);
                } catch (...) {}
            });
            output.success("已请求打开宅地扩建确认；没有扣费。");
        } catch (...) {output.error("宅地扩建确认暂不可用。");}
    }

    void openRoam(CommandOrigin const& origin,CommandOutput& output) {
        try {
            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch || !active || origin.getOriginType()!=CommandOriginType::Player) {
                output.error("仅本人认证会话可请求游历江湖。");return;
            }
            auto* entity=origin.getEntity();
            if (!entity || !entity->isPlayer()) {output.error("需要本人直接连接。");return;}
            auto& player=*static_cast<Player*>(entity);
            if (!(origin.getSourceId()==player.getNetworkIdentifier()) ||
                origin.getSourceSubId()!=player.getClientSubId()) {output.error("需要本人直接连接。");return;}
            const auto who=liveSession(player);
            const auto* api=ingress();
            const auto offer=worldValidation.roamFareOffer(player);
            if (!who || !api || !offer) {
                output.error("当前无法开始游历江湖。请在隔离主世界站稳，并确认路线已启用。没有扣费。");return;
            }
            const auto expiry=std::chrono::steady_clock::now()+std::chrono::seconds(30);
            ll::form::SimpleForm form("游历江湖",
                "以此主世界的公共出生点为中心，在 500～6000 格范围内随机寻找已载入的安全落脚点。"
                "未找到合适位置不会扣费。确认抵达后结算 60 银两，开始 300 秒冷却。"
                "出现断线或结果不明时会留下原单，不会自动重传或退款。可用 /ecore roam-order 核验。");
            form.appendButton("确认游历（60 银两）");
            form.appendButton("取消");
            const auto used=std::make_shared<std::atomic_bool>(false);
            form.sendTo(player,[weak=std::weak_ptr<PanelAccess>(panelAccess),expiry,used,who=*who,offer=*offer,
                                epoch=api->instance_epoch](Player& sender,int choice,ll::form::FormCancelReason reason) {
                try {
                    if (reason || choice!=0 || used->exchange(true)) return;
                    const auto lease=weak.lock();
                    if (!lease) return;
                    const std::lock_guard lock(lease->mutex);
                    auto* self=lease->owner;
                    if (!self || std::chrono::steady_clock::now()>=expiry) return;
                    auto guard=self->host.guardTrustedDispatch();
                    if (!guard || !self->active) return;
                    const auto online=self->liveSession(sender);
                    auto auth=authenticated(sender);
                    const auto* ingress=self->ingress();
                    if (!online || online->generation!=who.generation || online->id.low!=who.id.low ||
                        online->id.high!=who.id.high || !auth || !ingress || ingress->instance_epoch!=epoch) return;
                    auth->bindName();
                    self->worldValidation.roam(sender,offer,auth->value,*ingress);
                    // Movement may replace the form's Player&. No use after the call.
                } catch (...) {}
            });
            output.success("已请求打开游历江湖确认；没有扣费。");
        } catch (...) {output.error("游历江湖确认暂不可用。");}
    }

    void roamOrderCommand(CommandOrigin const& origin,CommandOutput& output,std::string_view raw) {
        try {
            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch || !active || origin.getOriginType()!=CommandOriginType::Player) {
                output.error("游历江湖原单仅供本人认证会话查询。");return;
            }
            auto* entity=origin.getEntity();
            if (!entity || !entity->isPlayer()) {output.error("原单需要本人直接连接。");return;}
            auto& player=*static_cast<Player*>(entity);
            if (!(origin.getSourceId()==player.getNetworkIdentifier()) ||
                origin.getSourceSubId()!=player.getClientSubId()) {output.error("原单需要本人直接连接。");return;}
            const bool release=raw.starts_with("release ");
            if (release) raw.remove_prefix(8);
            const auto order=home_panel::decodeRevision(raw);
            if ((!raw.empty() || release) && !order) {
                output.error("用法：/ecore roam-order [原单号] 或 /ecore roam-order release <原单号>。");return;
            }
            auto auth=authenticated(player);
            const auto* api=ingress();
            if (!auth || !api || !liveSession(player)) {output.error("原单暂不可查询。");return;}
            auth->bindName();
            const auto message=worldValidation.roamFareOrder(player,auth->value,*api,order.value_or(EcId128{}),release);
            if (message.empty()) output.error("原单暂不可核验，未确认退款或结算。");
            else output.success(message);
        } catch (...) {output.error("原单暂不可核验。");}
    }
    void landExpansionOrderCommand(CommandOrigin const& origin,CommandOutput& output,std::string_view raw) {
        try {
            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch || !active || origin.getOriginType()!=CommandOriginType::Player) {
                output.error("宅地扩建原单仅供本人认证会话查询。");return;
            }
            auto* entity=origin.getEntity();
            if (!entity || !entity->isPlayer()) {output.error("原单需要本人直接连接。");return;}
            auto& player=*static_cast<Player*>(entity);
            if (!(origin.getSourceId()==player.getNetworkIdentifier()) ||
                origin.getSourceSubId()!=player.getClientSubId()) {output.error("原单需要本人直接连接。");return;}
            uint32_t mode{};
            if (raw.starts_with("resume ")) {mode=1;raw.remove_prefix(7);}
            if (raw.starts_with("cancel ")&&!mode) {mode=2;raw.remove_prefix(7);}
            const auto order=home_panel::decodeRevision(raw);
            if ((!raw.empty() || mode) && !order) {
                output.error("用法：/ecore land-expansion-order [原单号]；可用 resume 或 cancel 加精确原单号。");return;
            }
            auto auth=authenticated(player);
            const auto* api=ingress();
            if (!auth || !api || !liveSession(player)) {output.error("原单暂不可查询。");return;}
            auth->bindName();
            const auto message=worldValidation.landExpansionOrder(player,auth->value,*api,order.value_or(EcId128{}),mode);
            if (message.empty()) output.error("原单暂不可核验，未确认退款或结算。");
            else output.success(message);
        } catch (...) {output.error("原单暂不可核验。");}
    }

    void remoteLandmarkCommand(CommandOrigin const& origin,CommandOutput& output,std::string_view raw) {
        try {
            auto guard=host.guardTrustedDispatch();
            if(!guard||!active||origin.getOriginType()!=CommandOriginType::Player) {
                output.error("远方地标只接受本人直接认证的会话。");return;
            }
            auto* entity=origin.getEntity();
            if(!entity||!entity->isPlayer()){output.error("需要本人直接认证的会话。");return;}
            auto& player=*static_cast<Player*>(entity);
            if(!(origin.getSourceId()==player.getNetworkIdentifier())||origin.getSourceSubId()!=player.getClientSubId()){
                output.error("需要本人直接连接。");return;
            }
            auto identity=authenticated(player);
            const auto* api=ingress();
            if(!identity||!api||!liveSession(player)){output.error("本人会话未核验。");return;}
            identity->bindName();
            const auto result=worldValidation.remoteFare(player,raw,identity->value,*api);
            if(result.first)output.success(result.second);
            else output.error(result.second);
        }catch(...){output.error("远方地标结果未确认，请核验本人原单。");}
    }

    void pairOrderCommand(CommandOrigin const& origin,CommandOutput& output,std::string_view raw) {
        try {
            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch || !active || origin.getOriginType()!=CommandOriginType::Player) {
                output.error("邀约同行原单仅供本人认证会话查询。");return;
            }
            auto* entity=origin.getEntity();
            if (!entity || !entity->isPlayer()) {output.error("原单需要本人直接连接。");return;}
            auto& player=*static_cast<Player*>(entity);
            if (!(origin.getSourceId()==player.getNetworkIdentifier()) ||
                origin.getSourceSubId()!=player.getClientSubId()) {output.error("原单需要本人直接连接。");return;}
            const bool release=raw.starts_with("release ");
            if (release) raw.remove_prefix(8);
            const auto order=home_panel::decodeRevision(raw);
            if ((!raw.empty() || release) && !order) {
                output.error("用法：/ecore pair-order [原单号] 或 /ecore pair-order release <原单号>。");return;
            }
            auto auth=authenticated(player);
            const auto* api=ingress();
            if (!auth || !api || !liveSession(player)) {output.error("原单暂不可查询。");return;}
            auth->bindName();
            const auto message=worldValidation.pairFareOrder(player,auth->value,*api,order.value_or(EcId128{}),release);
            if (message.empty()) output.error("原单暂不可核验，未确认退款或结算。");
            else output.success(message);
        } catch (...) {output.error("原单暂不可核验。");}
    }

    void starterItemsCommand(CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
        try {
            const std::string_view text=params.request.mText;
            if(!text.starts_with("confirm ")||text.size()<9||text[8]<'1'||text[8]>'4') {
                output.error("隔离测试：/ecore starter-items confirm <编号> [已核实未送达的尝试号]。1 面包×8，2 火把×16，3 木剑，4 皮靴。");
                return;
            }
            const auto line=static_cast<std::uint32_t>(text[8]-'0');
            std::int64_t attempt{};
            if(text.size()>9) {
                if(text[9]!=' '||text.size()<11||text[10]<'1'||text[10]>'9') {
                    output.error("重领需本人原单已核实未送达的尝试号。");return;
                }
                const auto parsed=std::from_chars(text.data()+10,text.data()+text.size(),attempt);
                if(parsed.ec!=std::errc{}||parsed.ptr!=text.data()+text.size()||attempt<=0) {
                    output.error("尝试号无效。");return;
                }
            }
            if(!active||!host.onBoundThread()||origin.getOriginType()!=CommandOriginType::Player) {
                output.error("仅限本人已认证的游戏会话。");return;
            }
            auto* actor=origin.getEntity();
            if(!actor||!actor->isPlayer()){output.error("需要真人玩家会话。");return;}
            auto& player=*static_cast<Player*>(actor);
            auto dispatch=host.guardTrustedDispatch();
            const auto* api=dispatch?ingress():nullptr;
            if(!api||!api->instance_epoch||!liveSession(player)||!inventoryMode(player)||
               !player.isPlayerInitialized()||player.isLoading()||!inventoryService(true)) {
                output.error("隔离物品领取未启用或当前会话不可用。");return;
            }
            const auto opened=sessions.at(&player);
            const auto epoch=api->instance_epoch;
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
            // Core authorizes the same private status read as the Life panel. Do not log a receipt in chat.
            const auto lookup=life_panel::starterStatus(player,[&](Player& sender,life_panel::Request page)
                    ->std::optional<life_panel::Reply> {
                if(page.action!=life_panel::Action::StarterView)return {};
                const auto response=readCommerceInbox(sender,opened,epoch,deadline,life_panel::command(page));
                if(!response)return {};
                return life_panel::Reply{EC_OK,*response};
            });
            const auto live=liveSession(player);
            const auto* current=ingress();
            if(!lookup||lookup->state!=life_panel::StarterState::AwaitingSettlement||
               !live||live->generation!=opened.generation||live->id.high!=opened.player.high||
               live->id.low!=opened.player.low||!current||current->instance_epoch!=epoch||
               std::chrono::steady_clock::now()>=deadline||!inventoryMode(player)) {
                output.error("未核实本人行囊申请，请先在 /ecore life 阅读引导并登记。");return;
            }
            InventoryWork work{&player,-1,false,{},line};
            const auto status=life_ledger::pickupStarterItem(host,modDirectory,player.getLevel(),live->id,
                lookup->receipt,line,attempt,prepareClaimStack,applyStack,&work);
            if(status==EC_OK)output.success("此项原单已核验送达，不会重复发放。银两及手册另计。");
            else if(status==EC_PENDING)output.error("存在待核验的背包操作或队列繁忙。请先核对存档，勿重复领取。");
            else if(status==EC_NOT_READY)output.error("本次未交接，请预留一个空背包格。");
            else if(status==EC_DENIED)output.error("隔离物品领取未启用或存档不匹配。");
            else output.error("无法确认本人原单或尝试号。请核对原单，勿重复登记。");
        } catch (...) {output.error("物品结果未确认，请先核对原单。");}
    }
    void starterSilverCommand(CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
        try {
            const std::string_view action=params.request.mText;
            if(action!="confirm"&&action!="recover"){
                output.error("用 /ecore starter-silver confirm 确认，或 /ecore starter-silver recover 核对原单。");return;
            }
            if(!active||!host.onBoundThread()||origin.getOriginType()!=CommandOriginType::Player) {
                output.error("隔离银两仅限本人已认证的游戏会话。");return;
            }
            auto* actor=origin.getEntity();
            if(!actor||!actor->isPlayer()){output.error("需要真人玩家会话。");return;}
            auto& player=*static_cast<Player*>(actor);
            auto dispatch=host.guardTrustedDispatch();
            const auto* api=dispatch?ingress():nullptr;
            if(!api||!api->instance_epoch||!liveSession(player)||!inventoryMode(player)||
               !player.isPlayerInitialized()||player.isLoading()) {
                output.error("当前会话不符合隔离验证要求。");return;
            }
            const auto opened=sessions.at(&player);
            const auto epoch=api->instance_epoch;
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
            // Resolve the private claim server-side via Core's self route, not command arguments.
            const auto lookup=life_panel::starterStatus(player,[&](Player& sender,life_panel::Request page)
                    ->std::optional<life_panel::Reply> {
                if(page.action!=life_panel::Action::StarterView)return {};
                const auto response=readCommerceInbox(sender,opened,epoch,deadline,life_panel::command(page));
                if(!response)return {};
                return life_panel::Reply{EC_OK,*response};
            });
            auto identity=authenticated(player);
            const auto live=liveSession(player);
            const auto* current=ingress();
            if(!lookup||lookup->state!=life_panel::StarterState::AwaitingSettlement||!identity||
               !live||live->generation!=opened.generation||live->id.high!=opened.player.high||
               live->id.low!=opened.player.low||!current||current->instance_epoch!=epoch||
               std::chrono::steady_clock::now()>=deadline||!inventoryMode(player)||
               !player.isPlayerInitialized()||player.isLoading()) {
                output.error("未核实本人行囊申请，请先在 /ecore life 阅读引导并登记。");return;
            }
            identity->bindName();
            using Outcome=life_ledger::Outcome;
            const auto outcome=life_ledger::applyStarterSilver(host,modDirectory,player.getLevel(),*current,
                identity->value,live->id,live->generation,lookup->receipt,action=="confirm");
            switch(outcome){
            case Outcome::Linked:output.success("新手银两 300 两的隔离账本原单已核验。未结算整包，不发放物品或手册。");break;
            case Outcome::OriginalNeedsLink:
                output.error("找到原始银两单，本地关联未确认。请只用 recover 核对原单。");break;
            case Outcome::NoMatch:output.error("找不到符合当前存档和申请的原单。未确认任何新入账。");break;
            case Outcome::Disabled:output.error("隔离新手银两未启用，或当前存档未通过核验。");break;
            default:output.error("银两结果未确认。请只用 recover 核对原单。");break;
            }
        }catch(...){output.error("银两结果未确认。请只用 recover 核对原单。");}
    }
    void claimCommissionXpCommand(CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
        try {
            const std::string_view action=params.request.mText;
            if(!action.starts_with("confirm ")||action.size()!=40) {
                output.error("用 /ecore bounty-xp confirm <本人悬赏奖励私密回执>。");return;
            }
            if(!active||!host.onBoundThread()||origin.getOriginType()!=CommandOriginType::Player) {
                output.error("悬赏经验仅限本人已认证的隔离游戏会话。");return;
            }
            auto* actor=origin.getEntity();
            if(!actor||!actor->isPlayer()){output.error("需要真人玩家会话。");return;}
            auto& player=*static_cast<Player*>(actor);
            auto dispatch=host.guardTrustedDispatch();
            const auto* api=dispatch?ingress():nullptr;
            const auto session=liveSession(player);
            auto identity=authenticated(player);
            if(!api||!session||!identity||!inventoryMode(player)||!player.isPlayerInitialized()||
               player.isLoading()||!player.isAlive()) {
                output.error("当前会话不符合隔离验证要求。");return;
            }
            const auto observed=commissionHooks.rewardWorld(player.getLevel());
            if(!observed){output.error("悬赏观察未绑定当前隔离存档。");return;}
            const auto before=native_player_xp::total(player);
            if(!before){output.error("无法核对当前经验，未发放。");return;}
            identity->bindName();
            XpWork work{&player,&player.getLevel()};
            EcId128 attempt{};
            const auto status=life_ledger::claimCommissionXp(host,modDirectory,player.getLevel(),*api,
                identity->value,session->id,session->generation,*observed,action.substr(8),*before,applyCommissionXp,&work,attempt);
            const auto ref=commissionXpAttemptText(attempt);
            if(status==EC_OK)output.success("悬赏原版经验已核验，不重复发放。仅核验经验。"+ref);
            else if(status==EC_PENDING)output.error("原账或独立存盘复核尚未确认，勿重复领取。"+ref);
            else if(status==EC_UNSUPPORTED)output.error("该冻单无可由本入口交接的悬赏经验。原计划未改动。");
            else if(status==EC_DENIED)output.error("悬赏经验未启用，或当前隔离存档不匹配。");
            else output.error("悬赏经验原单未确认；请核对本人回执与存档。"+ref);
        }catch(...){output.error("悬赏经验结果未确认，请核对原单。");}
    }
    // Shared player-side business handlers. Commands verify the direct client
    // origin; form calls acquire their own authenticated generation, epoch,
    // expiration and hub lease before reaching these same handlers.
    struct MenuRewardOutput {
        life_panel::Reply reply{EC_PENDING,"原单结果未确认。"};
        static std::string clean(std::string text) {
            // This is display-only; offers and status are transmitted as typed fields.
            const auto command=text.find(" /ecore");
            if(command!=text.npos)text.resize(command);
            return text;
        }
        void success(std::string text){reply.result=EC_OK;reply.text=clean(std::move(text));}
        void error(std::string text){reply.result=EC_PENDING;reply.text=clean(std::move(text));}
    };
    static void rewardOffer(CommandOutput&,std::string={}) {}
    static void rewardOffer(MenuRewardOutput& out,std::string ticket={}) {
        out.reply.ready=true;out.reply.ticket=std::move(ticket);
    }
    template<class Action>
    void verifiedRewardCommand(CommandOrigin const& origin,CommandOutput& output,Action action) {
        try{
            if(!active||!host.onBoundThread()||origin.getOriginType()!=CommandOriginType::Player||
               !origin.getEntity()||!origin.getEntity()->isPlayer()){
                output.error("仅本人真实认证游戏会话可办理。");return;
            }
            auto& player=*static_cast<Player*>(origin.getEntity());
            if(!(origin.getSourceId()==player.getNetworkIdentifier())||origin.getSourceSubId()!=player.getClientSubId()){
                output.error("请从本人的客户端操作。");return;
            }
            action(player);
        }catch(...){output.error("原单结果未确认，请核对本人原单。");}
    }
    template<class Output>
    void streak15Player(Player& player,Output& output,std::string_view text) {
        try {
            using Action=life_ledger::Streak15Action;
            const bool status=text.starts_with("status ")&&text.size()==14;
            const bool preflight=text.starts_with("preflight ")&&text.size()==17;
            const bool start=text.starts_with("start ")&&text.size()==57&&text[13]==' '&&text.substr(46)==" confirm-15";
            const bool close=text.starts_with("close ")&&text.size()==21&&text.substr(13)==" confirm";
            if(!status&&!preflight&&!start&&!close){
                output.error("用 /ecore streak15 status 或 preflight YYYY-MM；"
                             "完成独立存档审核后用 close YYYY-MM confirm。");return;
            }
            const auto label=text.substr(status?7:preflight?10:6,7);
            constexpr std::string_view digits="0123456789";
            if(label[4]!='-'||label.substr(0,4).find_first_not_of(digits)!=label.npos||
               label.substr(5,2).find_first_not_of(digits)!=label.npos){
                output.error("请输入北京时间自然月 YYYY-MM。");return;
            }
            int year{},part{};
            const auto y=std::from_chars(label.data(),label.data()+4,year);
            const auto m=std::from_chars(label.data()+5,label.data()+7,part);
            if(y.ec!=std::errc{}||m.ec!=std::errc{}||year<1970||year>9999||part<1||part>12){
                output.error("北京时间自然月无效。");return;
            }
            const auto month=year*100+part;
            if(!active||!host.onBoundThread()){output.error("仅本人真实认证游戏会话可办理。");return;}
            auto dispatch=host.guardTrustedDispatch();
            const auto* core=dispatch?ingress():nullptr;
            const auto session=liveSession(player);
            auto identity=authenticated(player);
            const auto stored=sessions.find(&player);
            if(!core||!core->instance_epoch||!session||!identity||stored==sessions.end()||
               !inventoryMode(player)||!player.isPlayerInitialized()||player.isLoading()||!player.isInWorld()||!player.isAlive()){
                output.error("本人会话未通过隔离验证。");return;
            }
            const auto now=std::chrono::steady_clock::now();
            EcId128 ticket{};
            std::optional<life_ledger::Streak15Offer> expected;
            if(start){
                const auto opaque=text.substr(14,32);
                if(opaque.find_first_not_of("0123456789abcdef")!=opaque.npos){
                    output.error("确认码无效；请用预检生成的原确认码。");return;
                }
                const auto high=std::from_chars(opaque.data(),opaque.data()+16,ticket.high,16);
                const auto low=std::from_chars(opaque.data()+16,opaque.data()+32,ticket.low,16);
                const auto& offer=stored->second.streak15Ticket;
                if(high.ec!=std::errc{}||low.ec!=std::errc{}||(!ticket.low&&!ticket.high)||!offer||
                   offer->expires<=now||offer->epoch!=core->instance_epoch||offer->source.original.calendar_month!=month||
                   offer->id.low!=ticket.low||offer->id.high!=ticket.high){
                    output.error("原确认码不匹配、已过期或换了会话。未开始发放。");return;
                }
                expected=offer->source;
                stored->second.streak15Ticket.reset(); // Consume once, in this exact native session.
            } else if(preflight) stored->second.streak15Ticket.reset();
            identity->bindName();
            struct Scope {
                Impl& adapter;
                Player& player;
                Level& level;
                WorldTravelSession session;
                std::uint64_t epoch;
                std::chrono::steady_clock::time_point deadline;
            } scope{*this,player,player.getLevel(),*session,core->instance_epoch,now+std::chrono::seconds(3)};
            const auto alive=+[](void* callback) noexcept {
                try{
                    auto& s=*static_cast<Scope*>(callback);
                    if(std::chrono::steady_clock::now()>=s.deadline||&s.player.getLevel()!=&s.level||
                       !inventoryMode(s.player)||!s.player.isPlayerInitialized()||s.player.isLoading()||
                       !s.player.isInWorld()||!s.player.isAlive())return false;
                    const auto active=s.adapter.liveSession(s.player);
                    const auto* api=s.adapter.ingress();
                    return api&&api->instance_epoch==s.epoch&&active&&active->generation==s.session.generation&&
                        active->id.low==s.session.id.low&&active->id.high==s.session.id.high;
                }catch(...){return false;}
            };
            life_ledger::Streak15Progress result{};
            const auto action=status?Action::Status:preflight?Action::Preflight:start?Action::Start:Action::Close;
            const auto code=life_ledger::streak15Lifecycle(host,modDirectory,player,*core,identity->value,
                session->id,session->generation,month,action,ticket,expected?&*expected:nullptr,alive,&scope,result);
            const auto span="北京时间 "+std::string(label)+" · 连签 15 日：";
            if(preflight&&code==EC_OK&&result.ready&&alive(&scope)){
                std::random_device rng;
                const auto word=[&](){return (static_cast<std::uint64_t>(rng())<<32)|rng();};
                const EcId128 opaque{word(),word()};
                const auto encoded=commissionIdText(opaque);
                const auto activeSession=sessions.find(&player);
                if(encoded.empty()||activeSession==sessions.end()||!alive(&scope)){
                    output.error(span+"未保存本人会话的确认码；没有发放。");return;
                }
                activeSession->second.streak15Ticket=Session::Streak15Ticket{
                    result.scope,opaque,scope.epoch,std::chrono::steady_clock::now()+std::chrono::seconds(60)};
                const auto makeup=result.scope.original.origin_kind==EL_STREAK15_MAKEUP;
                rewardOffer(output,encoded);
                output.success(span+(makeup?"补签触发，0 两":"普通签到触发，600 两")+
                    "、50 声望、500 原版经验。预检通过，还没有发放。经验须独立存档确认。60 秒内只确认一次："
                    " /ecore streak15 start "+std::string(label)+" "+encoded+" confirm-15");
                return;
            }
            if(code==EC_OK&&result.closed) {
                output.success(span+"已核验钱包和实际重载后的原版经验；整单回执 "+commissionIdText(result.completion)+
                    (result.newClose?"。本次只登记结单，未发放。":"。原结单未改动，未发放。"));return;
            }
            if(code==EC_OK&&result.canClose) {
                output.success(span+"银两／声望及独立重载的经验凭证都已核验。"
                    " /ecore streak15 close "+std::string(label)+" confirm 只登记结单，不再发任何奖励。");return;
            }
            if(result.wallet) {
                if(result.xp)
                    output.error(span+"两条发放凭证已读取，但整单状态尚不能确认。只用 status 查验，不重复领取。");
                else
                    output.success(span+"本人原钱包回执已核验。整单仍未结算；500 XP 必须以独立退出并重载的证据确认。"
                        "只用 status 查验，不重复领取。");
                return;
            }
            if(result.started) {
                output.error(span+"原确认已记录或结果待核，不能重新申请。只用 status 查原单。");return;
            }
            if(preflight||start) {
                output.error(span+"本次没有开始新的发放。原资格、隔离策略、本月额度或当前经验预检未通过；"
                    "如果已有原单，请只用 status 查看。");return;
            }
            output.error(span+(result.qualified?"本人资格可核验，尚无完整原发放凭证。"
                                            :"当前未查到可核验的本人原资格或隔离入口未启用。")+
                "此次没有发放。");
        }catch(...){output.error("结果未核验，请只用 status 查看原记录，不要再次确认。");}
    }
    void streak15Command(CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
        verifiedRewardCommand(origin,output,[&](Player& player){streak15Player(player,output,params.request.mText);});
    }
    struct StreakPackageWork {
        Impl* owner;
        Player* player;
        Level* level;
        EcPlayerId id;
        std::uint64_t generation;
        std::int64_t month;
        std::uint32_t count{};
        std::array<int,EC_STREAK_MATERIAL_MAX_STACKS> slots{};
        std::array<std::optional<ItemStack>,EC_STREAK_MATERIAL_MAX_STACKS> items{};
        std::array<std::string,EC_STREAK_MATERIAL_MAX_STACKS> encoded{};
    };
    static bool streakPackageSession(void* context,Player& actor,EcPlayerId id) noexcept {
        try {
            if(!context)return false;
            const auto& work=*static_cast<StreakPackageWork*>(context);
            if(!work.owner||work.player!=&actor||!eternal::sdk::streakMaterialSame(work.id,id)||
               !actor.isPlayerInitialized()||actor.isLoading()||!actor.isAlive()||!actor.isInWorld()||
               &actor.getLevel()!=work.level||!inventoryMode(actor))return false;
            const auto live=work.owner->liveSession(actor);
            return live&&live->generation==work.generation&&eternal::sdk::streakMaterialSame(live->id,id);
        }catch(...){return false;}
    }
    static bool prepareStreakPackage(void* context,const EcStreakMaterialPolicyProof& p,
                                     EcStreakPackageLine* out) noexcept {
        try {
            if(!context||!out)return false;
            auto& w=*static_cast<StreakPackageWork*>(context);
            if(!w.player||!streakPackageSession(context,*w.player,w.id)||!p.stack_count||
               p.stack_count>EC_STREAK_MATERIAL_MAX_STACKS||p.page_count||p.original.calendar_month!=w.month)return false;
            auto& inv=w.player->getInventory();
            int slot=0;
            for(std::uint32_t i=0;i<p.stack_count;++i) {
                while(slot<36&&slot<inv.getContainerSize()&&!inv.getItem(slot).isNull())++slot;
                if(slot>=36||slot>=inv.getContainerSize())return false;
                const auto& approved=p.stacks[i];
                const auto end=std::find(std::begin(approved.item),std::end(approved.item),'\0');
                if(end==std::end(approved.item)||approved.quantity<1||approved.quantity>64)return false;
                const auto item=std::string_view(approved.item,static_cast<std::size_t>(end-std::begin(approved.item)));
                auto& candidate=w.items[i].emplace();
                candidate.reinit(item,static_cast<int>(approved.quantity),0);
                const auto samePlain=[&](const ItemStack& stack){
                    return !stack.isNull()&&stack.getTypeName()==item&&stack.mCount==approved.quantity&&
                        stack.getAuxValue()==0&&(!stack.mUserData||stack.mUserData->size()==0);
                };
                if(!samePlain(candidate)||candidate.mCount>candidate.getMaxStackSize())return false;
                w.encoded[i]=encodeStack(candidate);
                const auto reloaded=decodeStack(w.encoded[i]);
                if(w.encoded[i].empty()||w.encoded[i].size()>8192||!reloaded||
                   !samePlain(*reloaded)||encodeStack(*reloaded)!=w.encoded[i])return false;
                w.slots[i]=slot;
                out[i]={static_cast<std::uint32_t>(slot),0,view(w.encoded[i])};++slot;
            }
            w.count=p.stack_count;
            return true;
        }catch(...){return false;}
    }
    static bool applyStreakPackage(void* context,const EcStreakMaterialPolicyProof& p) noexcept {
        try {
            if(!context)return false;
            auto& w=*static_cast<StreakPackageWork*>(context);
            if(!w.player||!streakPackageSession(context,*w.player,w.id)||!w.count||w.count!=p.stack_count||
               w.count>EC_STREAK_MATERIAL_MAX_STACKS||p.page_count||p.original.calendar_month!=w.month)return false;
            auto& inv=w.player->getInventory();
            // Check every destination before touching any slot. A mid-write
            // failure leaves the prewritten plans unresolved, never retried.
            for(std::uint32_t i=0;i<w.count;++i){
                const auto slot=w.slots[i];
                if(slot<0||slot>=36||slot>=inv.getContainerSize()||!inv.getItem(slot).isNull()||!w.items[i]||
                   w.items[i]->getTypeName()!=std::string_view(p.stacks[i].item)||
                   w.items[i]->mCount!=p.stacks[i].quantity||encodeStack(*w.items[i])!=w.encoded[i])return false;
            }
            for(std::uint32_t i=0;i<w.count;++i){
                const auto slot=w.slots[i];
                if(!streakPackageSession(context,*w.player,w.id)||!inv.getItem(slot).isNull())return false;
                inv.setItem(slot,*w.items[i]);
                if(encodeStack(inv.getItem(slot))!=w.encoded[i])return false;
            }
            w.player->sendInventory(false);
            return true;
        }catch(...){return false;}
    }
    template<class Output>
    void streakPackagePlayer(Player& player,Output& output,std::string_view command) {
        try {
            using Action=life_ledger::StreakBundleAction;
            const auto split=command.find(' ');
            const auto verb=command.substr(0,split);
            const auto text=split==command.npos?std::string_view{}:command.substr(split+1);
            const auto tier=text.empty()?0u:text[0]=='3'?3u:text[0]=='7'?7u:0u;
            const bool status=verb=="status"&&text.size()==1;
            const bool check=verb=="preflight"&&text.size()==1;
            const bool start=verb=="start"&&text.size()==42&&text[1]==' '&&text.substr(34)==" confirm";
            const bool close=verb=="close"&&text.size()==9&&text.substr(1)==" confirm";
            if(!tier||(!status&&!check&&!start&&!close)){
                output.error("用法：/ecore streak-pack status 或 preflight 3|7；终结须用 close 3|7 confirm。");return;
            }
            auto guard=host.guardTrustedDispatch();
            if(!guard||!active){output.error("仅本人真实认证游戏会话可办理。");return;}
            const auto live=liveSession(player);
            const auto* core=ingress();
            auto identity=authenticated(player);
            const auto stored=sessions.find(&player);
            if(!live||!core||!core->instance_epoch||!identity||stored==sessions.end()){
                output.error("未验证本人会话。");return;
            }
            identity->bindName();
            const auto time=std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
            const auto month=eternal::sdk::streakMaterialMonth(time);
            const auto now=std::chrono::steady_clock::now();
            EcId128 ticket{};
            std::optional<life_ledger::StreakBundleOffer> expected;
            if(start){
                const auto code=text.substr(2,32);
                constexpr std::string_view digits="0123456789abcdef";
                if(code.find_first_not_of(digits)!=code.npos){output.error("确认码无效。");return;}
                const auto hi=std::from_chars(code.data(),code.data()+16,ticket.high,16);
                const auto lo=std::from_chars(code.data()+16,code.data()+32,ticket.low,16);
                const auto& cached=stored->second.streakBundleTicket;
                if(hi.ec!=std::errc{}||lo.ec!=std::errc{}||!cached||cached->expires<=now||
                   cached->epoch!=core->instance_epoch||cached->source.original.calendar_month!=month||
                   cached->source.original.tier!=tier||!eternal::sdk::streakMaterialSame(ticket,cached->id)){
                    output.error("原确认码无效、过期、换会话或换月。没有开始发放。");return;
                }
                expected=cached->source;stored->second.streakBundleTicket.reset();
            }else if(check)stored->second.streakBundleTicket.reset();
            StreakPackageWork work{this,&player,&player.getLevel(),live->id,live->generation,month};
            struct Scope {
                StreakPackageWork& work;
                std::uint64_t epoch;
                std::chrono::steady_clock::time_point deadline;
            } scope{work,core->instance_epoch,now+std::chrono::seconds(4)};
            const auto current=+[](void* context) noexcept {
                try{
                    auto& s=*static_cast<Scope*>(context);
                    if(std::chrono::steady_clock::now()>=s.deadline||
                       !streakPackageSession(&s.work,*s.work.player,s.work.id))return false;
                    const auto* core=s.work.owner->ingress();
                    return core&&core->instance_epoch==s.epoch;
                }catch(...){return false;}
            };
            life_ledger::StreakBundleProgress result{};
            const auto outcome=life_ledger::streakBundleLifecycle(host,modDirectory,player,*core,identity->value,
                live->id,live->generation,month,tier,status?Action::Status:check?Action::Preflight:start?Action::Start:Action::Close,
                ticket,expected?&*expected:nullptr,current,&scope,streakPackageSession,prepareStreakPackage,
                applyStreakPackage,&work,result);
            const auto label=std::string("本月连签 ")+std::to_string(tier)+" 日：";
            if(check&&outcome==EC_OK&&result.ready&&current(&scope)){
                std::random_device rng;
                const auto word=[&](){return (static_cast<std::uint64_t>(rng())<<32)|rng();};
                const EcId128 id{word(),word()};
                const auto code=commissionIdText(id);
                const auto activeSession=sessions.find(&player);
                if(code.empty()||activeSession==sessions.end()||!current(&scope)){
                    output.error("会话确认码未建立，没有发放。");return;
                }
                activeSession->second.streakBundleTicket=Session::StreakBundleTicket{
                    result.offer,id,scope.epoch,std::chrono::steady_clock::now()+std::chrono::seconds(60)};
                const auto& o=result.offer.original;
                rewardOffer(output,code);
                output.success(label+std::to_string(ec_streak_package_coin(tier,o.origin_kind)/100)+" 两、"+
                    std::to_string(ec_streak_package_reputation(tier))+" 声望、"+
                    std::to_string(ec_streak_package_xp(tier))+" 原版经验、"+
                    std::to_string(result.offer.stacks)+" 格经审核补给物资。预检不发奖。60 秒内仅确认一次："
                    " /ecore streak-pack start "+std::to_string(tier)+" "+code+" confirm");
                return;
            }
            if(outcome==EC_OK&&result.closed){output.success(label+"钱包、独立保存经验与全部物资已核验结案，未重复发放。");return;}
            if(result.started){
                const auto mark=[](bool value){return value?"已核验":"待核";};
                output.success(label+"原单已登记，银两/声望"+mark(result.wallet)+"，经验"+mark(result.xp)+
                    "，物资"+mark(result.material)+"。不要重复确认；全部证据齐全后可用 close 结案。");return;
            }
            output.error(label+"没有可完成的隔离预检或已发原单。没有开始新奖励。");
        }catch(...){output.error("原补给包结果未确认，请只用 status 核对，不要重复确认。");}
    }
    void streakPackageCommand(CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
        verifiedRewardCommand(origin,output,[&](Player& player){streakPackagePlayer(player,output,params.request.mText);});
    }
    template<class Output>
    void historicalMakeupPlayer(Player& player,Output& output,std::string_view action) {
        try{
            const bool reserve=action.starts_with("reserve ")&&action.size()==18;
            const bool statusOnly=action.starts_with("status ")&&action.size()==17;
            const bool close=action.starts_with("close ")&&action.size()==16;
            const bool preflight=action.starts_with("preflight ")&&action.size()==20;
            const bool start=action.starts_with("start ")&&action.size()==28&&action.substr(16)==" confirm-150";
            const bool resume=action.starts_with("continue ")&&action.size()==19;
            if(!reserve&&!statusOnly&&!close&&!preflight&&!start&&!resume) {
                output.error("用 /ecore life-makeup reserve|preflight|status|continue|close YYYY-MM-DD。"
                    "仅 /ecore life-makeup start YYYY-MM-DD confirm-150 明确确认一次 150 两费用。");return;
            }
            const auto label=action.substr(reserve?8:statusOnly?7:preflight?10:resume?9:6,10);
            const auto missed=eternal::sdk::makeupDate(label);
            if(!missed){output.error("日期无效；请输入真实原日，格式 YYYY-MM-DD。");return;}
            if(!active||!host.onBoundThread()){output.error("仅本人真实认证游戏会话可办理。");return;}
            auto dispatch=host.guardTrustedDispatch();
            const auto* api=dispatch?ingress():nullptr;
            const auto session=liveSession(player);
            auto identity=authenticated(player);
            if(!api||!api->instance_epoch||!session||!identity||!inventoryMode(player)||!player.isPlayerInitialized()||
               player.isLoading()||!player.isAlive()) {
                output.error("当前会话未通过隔离服验证。");return;
            }
            const auto epoch=api->instance_epoch;
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
            if(reserve){
                const auto open=sessions.at(&player);
                // A real Core self query ties this reservation to the accepted current session,
                // never to a player ID, fee, relative day or authority supplied in client text.
                const auto queried=readCommerceInbox(player,open,epoch,deadline,"invoke life makeup-original "+std::string(label));
                const auto current=liveSession(player);
                if(!queried||!current||current->generation!=session->generation||current->id.low!=session->id.low||
                   current->id.high!=session->id.high||std::chrono::steady_clock::now()>=deadline) {
                    output.error("未核验当前本人会话。");return;
                }
                EcId128 reservation{};
                const auto status=life_ledger::reserveHistoricalMakeup(host,modDirectory,player.getLevel(),current->id,
                    *missed,reservation);
                if(status==EC_OK)output.success("已核对该原日的补签预留。此次没有扣费、开奖或登记连签。"
                    "可用 /ecore life-makeup status "+std::string(label)+" 查验本人原单。");
                else if(status==EC_DENIED||status==EC_NOT_FOUND)
                    output.error("当前隔离存档没有可用的精确补签经济批准；未建立预留，此次没有扣费。");
                else output.error("原日不在此前 7 个服务日、已有签到，或批准/原单发生冲突。此次没有扣费。");
                return;
            }
            identity->bindName();
            struct Lease {
                Impl& owner;
                Player& player;
                Level& level;
                WorldTravelSession session;
                std::uint64_t epoch;
                std::chrono::steady_clock::time_point deadline;
            } lease{*this,player,player.getLevel(),*session,epoch,deadline};
            const auto alive=+[](void* context) noexcept -> bool {
                try {
                    const auto& retained=*static_cast<const Lease*>(context);
                    if(std::chrono::steady_clock::now()>=retained.deadline||
                       &retained.player.getLevel()!=&retained.level||!retained.player.isPlayerInitialized()||
                       retained.player.isLoading()||!retained.player.isAlive()||!inventoryMode(retained.player))return false;
                    const auto live=retained.owner.liveSession(retained.player);
                    const auto* ingress=retained.owner.ingress();
                    return ingress&&ingress->instance_epoch==retained.epoch&&live&&
                        live->generation==retained.session.generation&&live->id.low==retained.session.id.low&&
                        live->id.high==retained.session.id.high;
                }catch(...){return false;}
            };
            if(preflight||start||resume) {
                const auto day="原日 "+std::string(label)+"：";
                if(!inventoryService(true)){
                    output.error(day+"当前隔离存档没有经核验的原生物资服务。此次未扣费。");return;
                }
                InventoryWork inventory{&player,-1,false};
                inventory.makeupLevel=&player.getLevel();
                const auto request=preflight?life_ledger::MakeupPaidAction::Check:
                    start?life_ledger::MakeupPaidAction::Start:life_ledger::MakeupPaidAction::Continue;
                life_ledger::MakeupPaidProgress progress{};
                const auto status=life_ledger::historicalMakeupPaid(host,modDirectory,player,*api,identity->value,
                    session->id,session->generation,*missed,request,preflight?EcId128{}:requestId(),prepareClaimStack,applyStack,
                    &inventory,alive,&lease,progress);
                if(progress.fee) {
                    if(preflight||(!progress.wallet&&start&&status==EC_OK)){
                        output.success(day+"已找到本人原始 150 两账单，不会再扣。"
                            "用 /ecore life-makeup continue "+std::string(label)+" 继续原单。");return;
                    }
                    if(status==EC_OK&&progress.wallet&&progress.material&&progress.xp){
                        output.success(day+"各项奖励已有保存凭证，尚未登记。用 /ecore life-makeup close "+
                            std::string(label)+" 核验并登记；登记不扣费、不发奖。");return;
                    }
                    output.success(day+"已核验原始 150 两扣费。尚未确认整笔补签；未核验的经验或物资需要独立存档复核。"
                        "请用 status "+std::string(label)+" 查看本人原单，不要重复付款。");return;
                }
                if(preflight&&status==EC_OK&&progress.ready){
                    rewardOffer(output);
                    output.success(day+"当前通过隔离、资金、经验和全部物资检查，尚未扣费。"
                        "可补此前 1–7 个北京时间 04:00 服务日。确认一次扣 150 两请用 /ecore life-makeup start "+
                        std::string(label)+" confirm-150。");return;
                }
                if(progress.startPinned){
                    output.error(day+"该原日已有历史记录，暂未核验收费结果。只核查原账，不会重扣。");return;
                }
                if(status==EC_INSUFFICIENT_COIN){
                    output.error(day+"银两不足 150 两。此次未扣费。");return;
                }
                if(resume&&status==EC_NOT_FOUND){
                    output.error(day+"没有可核验的原收费记录。此次未扣费。");return;
                }
                output.error(day+"当前隔离、批准、资金或原生物资/经验就绪检查未通过。此次未扣费。");return;
            }
            life_ledger::MakeupCloseProgress state{};
            const auto status=life_ledger::historicalMakeupClose(host,modDirectory,player,*api,identity->value,session->id,
                session->generation,*missed,close,alive,&lease,state);
            const auto day="原日 "+std::string(label)+"：";
            if(status==EC_OK&&state.closed){
                output.success(day+(state.created?"已核验并登记补签，连签按原服务日计算。":"补签已登记，未重复登记。")+
                    "此次没有扣费或发奖。");
                return;
            }
            if(status==EC_OK&&state.ready&&!close){
                output.success(day+"原账、银两与声望、经验及物资凭证齐全，尚未登记。用 /ecore life-makeup close "+
                    std::string(label)+" 确认；确认不扣费、不发奖。");return;
            }
            if(status==EC_NOT_FOUND&&!state.reserved){
                output.error(day+"没有可核验的本人补签预留；此次没有扣费。");return;
            }
            if(status==EC_STORAGE_FAILURE||status==EC_CONFLICT||status==EC_DENIED||status==EC_REVOKED){
                output.error(day+"原单证据或当前隔离会话未通过核验，未确认补签登记；此次没有扣费或发奖。");return;
            }
            std::string message=day;
            if(!state.reserved)message+="暂不可核验原单。";
            else if(!state.paid)message+="有预留，尚未核实 150 两原账。";
            else if(!state.frozen)message+="已核实 150 两原账，尚未核实原奖励方案。";
            else {
                message+="原账与方案已核实。银两与声望："+std::string(state.wallet?"已核实":"未核实")+
                    "；经验："+std::string(state.xp?"已核实存盘":"未核实存盘")+
                    "；物资："+std::string(state.material?(state.empty?"原单无物资":"已核实存盘"):"未核实存盘")+"。";
            }
            message+="此次没有扣费或发奖。";
            if(close)output.error(message+"未确认登记。");
            else output.success(message);
        }catch(...){output.error("补签原单未核验；此次没有扣费或发奖。");}
    }
    void historicalMakeupCommand(CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
        verifiedRewardCommand(origin,output,[&](Player& player){historicalMakeupPlayer(player,output,params.request.mText);});
    }
    void finalizeCheckinCommand(CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
        try {
            const std::string_view action=params.request.mText;
            if(!action.starts_with("confirm ")||action.size()!=40) {
                output.error("用 /ecore life-finalize confirm <本人签到私密回执> 核对所有奖励并登记结算。");return;
            }
            if(!active||!host.onBoundThread()||origin.getOriginType()!=CommandOriginType::Player) {
                output.error("签到结算仅限本人已认证的游戏会话。");return;
            }
            auto* entity=origin.getEntity();
            if(!entity||!entity->isPlayer()){output.error("需要真人玩家会话。");return;}
            auto& player=*static_cast<Player*>(entity);
            if(!(origin.getSourceId()==player.getNetworkIdentifier())||origin.getSourceSubId()!=player.getClientSubId()) {
                output.error("请从本人客户端核验签到原单。");return;
            }
            auto dispatch=host.guardTrustedDispatch();
            const auto* api=dispatch?ingress():nullptr;
            const auto session=liveSession(player);
            auto identity=authenticated(player);
            if(!api||!session||!identity||!inventoryMode(player)||!player.isPlayerInitialized()||player.isLoading()) {
                output.error("当前会话不符合隔离验证要求。");return;
            }
            identity->bindName();
            std::int64_t day{-1};
            const auto status=life_ledger::finalizeCheckin(host,modDirectory,player.getLevel(),*api,
                identity->value,session->id,session->generation,action.substr(8),day);
            if(status==EC_OK)output.success("原服务日的各项奖励凭证已核验并结算。连签按相邻的已结算日期计算，没有补发。");
            else if(status==EC_PENDING)output.error("仍缺一项确切的原单或独立存盘复核；未计入签到，未重新发奖。");
            else if(status==EC_UNSUPPORTED)output.error("原冻单物资暂无获准的精确映射；原计划未改，签到未结算。");
            else if(status==EC_DENIED)output.error("隔离签到未启用，或当前存档身份不匹配。");
            else output.error("无法核对本人同一原签到回执；没有补发或变更结算。");
        }catch(...){output.error("签到结算未确认；请核对原回执。");}
    }
    void checkinItemsCommand(CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
        try {
            const std::string_view action=params.request.mText;
            if(!action.starts_with("confirm ")||action.size()<40) {
                output.error("隔离服用 /ecore life-items confirm <本人今日签到回执> [已核实未送达的尝试号]。");return;
            }
            std::int64_t attempt{};
            if(action.size()>40) {
                if(action.size()<42||action[40]!=' '||action[41]<'1'||action[41]>'9') {
                    output.error("尝试号无效。");return;
                }
                const auto r=std::from_chars(action.data()+41,action.data()+action.size(),attempt);
                if(r.ec!=std::errc{}||r.ptr!=action.data()+action.size()||attempt<=0) {
                    output.error("尝试号无效。");return;
                }
            }
            if(!active||!host.onBoundThread()||origin.getOriginType()!=CommandOriginType::Player) {
                output.error("隔离签到物资仅限本人已认证的游戏会话。");return;
            }
            auto* actor=origin.getEntity();
            if(!actor||!actor->isPlayer()){output.error("需要真人玩家会话。");return;}
            auto& player=*static_cast<Player*>(actor);
            if(!(origin.getSourceId()==player.getNetworkIdentifier())||origin.getSourceSubId()!=player.getClientSubId()) {
                output.error("请从本人客户端确认领取签到物资。");return;
            }
            auto dispatch=host.guardTrustedDispatch();
            const auto* api=dispatch?ingress():nullptr;
            const auto session=liveSession(player);
            auto identity=authenticated(player);
            if(!api||!session||!identity||!inventoryMode(player)||!player.isPlayerInitialized()||
               player.isLoading()||!player.isAlive()) {
                output.error("当前会话不符合隔离验证要求。");return;
            }
            identity->bindName();
            InventoryWork work{&player,-1,false};
            work.checkinLevel=&player.getLevel();
            std::int64_t original{};
            const auto status=life_ledger::claimCheckinMaterial(host,modDirectory,player.getLevel(),*api,
                identity->value,session->id,session->generation,action.substr(8,32),attempt,
                prepareClaimStack,applyStack,&work,work.checkinDay,original);
            const auto ref=original>0?" 原包裹 #"+std::to_string(original)+"。":std::string{};
            if(status==EC_OK)output.success("签到物资原包裹已核验送达，不重复发放。未结算整笔签到。"+ref);
            else if(status==EC_PENDING)output.error("存在待核验背包操作或队列繁忙，请查实际存档，不要重复领取。"+ref);
            else if(status==EC_NOT_READY)output.error("本次未交接，请预留一个空背包格。"+ref);
            else if(status==EC_UNSUPPORTED)output.error("这份冻结申请没有物资腿，或物资尚无获准的原版映射；未改动原计划。");
            else if(status==EC_DENIED)output.error("隔离签到物资未启用或存档未通过核验。");
            else output.error("没有符合条件的本人今日原单，或尝试号不匹配。请先核对。"+ref);
        }catch(...){output.error("物资结果未确认，请核对原包裹。");}
    }
    void checkinXpCommand(CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
        try {
            const std::string_view action=params.request.mText;
            if(!action.starts_with("confirm ")||action.size()!=40) {
                output.error("用 /ecore life-xp confirm <本人今日签到私密回执>。仅用于已启用的隔离服。");return;
            }
            if(!active||!host.onBoundThread()||origin.getOriginType()!=CommandOriginType::Player) {
                output.error("隔离签到经验仅限本人已认证的游戏会话。");return;
            }
            auto* actor=origin.getEntity();
            if(!actor||!actor->isPlayer()){output.error("需要真人玩家会话。");return;}
            auto& player=*static_cast<Player*>(actor);
            if(!(origin.getSourceId()==player.getNetworkIdentifier())||origin.getSourceSubId()!=player.getClientSubId()) {
                output.error("请从本人客户端确认领取签到经验。");return;
            }
            auto dispatch=host.guardTrustedDispatch();
            const auto* api=dispatch?ingress():nullptr;
            const auto session=liveSession(player);
            auto identity=authenticated(player);
            if(!api||!session||!identity||!inventoryMode(player)||!player.isPlayerInitialized()||
               player.isLoading()||!player.isAlive()) {
                output.error("当前会话不符合隔离验证要求。");return;
            }
            const auto before=native_player_xp::total(player);
            if(!before) {output.error("无法核对当前经验，未发放。");return;}
            identity->bindName();
            XpWork work{&player,&player.getLevel()};
            const auto status=life_ledger::claimCheckinXp(host,modDirectory,player.getLevel(),*api,
                identity->value,session->id,session->generation,action.substr(8),*before,applyCheckinXp,&work);
            if(status==EC_OK)output.success("隔离签到原版经验已核验，不重复发放。未结算整笔签到。");
            else if(status==EC_PENDING)
                output.error("经验原单待独立存盘复核，请勿重复领取。可查询 life check-in-xp-status <本人回执>。");
            else if(status==EC_DENIED)output.error("隔离签到经验未启用或存档未通过核验。");
            else output.error("经验原单未确认。须核对本人今日账本原单；如已尝试，请勿重新申请。");
        }catch(...){output.error("经验结果未确认，请先核对原单。");}
    }
    void commissionRewardCommand(CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
        try {
            if (!active || !host.onBoundThread() || origin.getOriginType()!=CommandOriginType::Player) {
                output.error("悬赏原单仅限本人游戏会话。");return;
            }
            auto* entity=origin.getEntity();
            if (!entity || !entity->isPlayer()) {output.error("需要真人玩家会话。");return;}
            auto& player=*static_cast<Player*>(entity);
            if (!(origin.getSourceId()==player.getNetworkIdentifier()) || origin.getSourceSubId()!=player.getClientSubId()) {
                output.error("请用本人直接游戏连接操作。");return;
            }
            auto dispatch=host.guardTrustedDispatch();
            const auto* api=dispatch?ingress():nullptr;
            const auto session=liveSession(player);
            auto identity=authenticated(player);
            if (!api || !session || !identity || !player.isPlayerInitialized() || player.isLoading() ||
                !player.isAlive() || !inventoryMode(player)) {output.error("当前会话不可用。");return;}
            const auto world=commissionHooks.rewardWorld(player.getLevel());
            if (!world) {output.error("此存档未核实悬赏奖励权限。");return;}
            identity->bindName();
            const std::string_view action=params.request.mText;
            if (action.starts_with("finalize ")) {
                EcId128 completion{};
                const auto status=life_ledger::finalizeCommission(host,modDirectory,player.getLevel(),*api,
                    identity->value,session->id,session->generation,*world,action.substr(9),completion);
                if (status==EC_OK)
                    output.success("本人这笔悬赏原单列明的奖励均已核验，整单已登记。结算回执："+commissionIdText(completion)+"。");
                else if (status==EC_PENDING) output.error("还有原账或实际存档证据待核验，整单未结算。");
                else if (status==EC_NOT_FOUND) output.error("未找到符合条件的本人原单。");
                else output.error("未确认结算。请核对同一原单，不要重领或补发。");
                return;
            }
            std::string claim;
            using Reward=life_ledger::CommissionOutcome;
            const auto result=life_ledger::commissionLedger(host,modDirectory,player.getLevel(),*api,
                identity->value,session->id,session->generation,*world,params.request.mText,&claim);
            const auto ref=claim.empty()?std::string{}:" 私密原单："+claim+"。";
            switch (result) {
            case Reward::Linked:
                output.success("已核验本人原单的银两／声望入账。未发放经验，也不表示整笔奖励已结算。"+ref);break;
            case Reward::XpOnly:
                output.success("已冻结仅含经验的本人原单，无银两或声望可入账。此步没有发奖。"+ref);break;
            case Reward::OriginalNeedsLink:
                output.error("Core 原账已核验，但本地尚未关联。只用 recover 核对原单。"+ref);break;
            case Reward::Invalid:
                output.error("用 /ecore commission-reward confirm <悬赏ID> <本人锁定版本>，或 recover / finalize <本人原单>。");break;
            case Reward::NoMatch:
                output.error("未找到符合条件的本人已完成记录或原账。未确认任何新入账。"+ref);break;
            case Reward::Disabled:
                output.error("悬赏奖励隔离开关或原账服务不可用。"+ref);break;
            default:
                output.error("结果未确认。已有原单时只用 recover 核对，勿重复申请。"+ref);break;
            }
        } catch (...) {output.error("悬赏账本结果未确认，请核对本人原单。");}
    }
    void lifeLedgerCommand(CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
        try {
            if (!active||!host.onBoundThread()||origin.getOriginType()!=CommandOriginType::Player) {
                output.error("隔离签到账本仅供当前认证玩家操作。"); return;
            }
            auto* actor=origin.getEntity();
            if (!actor||!actor->isPlayer()) {output.error("需要真人玩家会话。");return;}
            auto& player=*static_cast<Player*>(actor);
            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch||!player.isPlayerInitialized()||player.isLoading()||!inventoryMode(player)) {
                output.error("当前游戏会话不可用。");return;
            }
            const auto session=liveSession(player);
            auto identity=authenticated(player);
            const auto* api=ingress();
            if (!session||!identity||!api) {output.error("当前游戏会话未验证。");return;}
            identity->bindName();
            using Outcome=life_ledger::Outcome;
            const auto outcome=life_ledger::apply(host,modDirectory,player.getLevel(),*api,identity->value,
                session->id,session->generation,params.request.mText);
            switch (outcome) {
            case Outcome::Linked:
                output.success("已核对隔离账本的原始银两与声望单。经验及物品未处理，签到未标记结算。");break;
            case Outcome::OriginalNeedsLink:
                output.error("找到原始账本单，但本地关联未确认；仅用 recover 核对，不要重复申请。");break;
            case Outcome::Invalid:
                output.error("用 /ecore life-ledger confirm <本人今日回执> 或 /ecore life-ledger recover <本人回执>。");break;
            case Outcome::NoMatch:
                output.error("没有符合条件的本人回执或原单；未确认任何新入账。");break;
            case Outcome::Unconfirmed:
                output.error("账本结果未确认；仅用 recover 核对原单。");break;
            case Outcome::Disabled:
                output.error("隔离签到账本未启用或当前存档未通过核验。");break;
            }
        } catch (...) {output.error("账本结果未确认；仅用 recover 核对原单。");}
    }
    life_panel::Invoke makeLifeInvoke(Player& player,std::function<bool(Player&)> inn={},
                                      std::function<bool(Player&)> parentMenu={}) {
        if (!liveActor(player)) return {};
        const auto session=sessions.at(&player);
        const auto* initial=ingress();
        if (!initial || !initial->instance_epoch) return {};
        const auto epoch=initial->instance_epoch;
        const auto expires=std::chrono::steady_clock::now()+std::chrono::minutes(2);
        return [weak=std::weak_ptr<PanelAccess>{panelAccess},session,epoch,expires,inn=std::move(inn),parentMenu=std::move(parentMenu)](Player& sender,life_panel::Request page)
                ->std::optional<life_panel::Reply> {
            auto lease=weak.lock();
            if (!lease) return {};
            std::lock_guard lock(lease->mutex);
            auto* self=lease->owner;
            if (!self) return {};
            auto dispatch=self->host.guardTrustedDispatch();
            if (!dispatch || !self->active || std::chrono::steady_clock::now()>=expires) return {};
            const auto current=self->sessions.find(&sender);
            if (current==self->sessions.end() || current->second.generation!=session.generation ||
                current->second.player.low!=session.player.low || current->second.player.high!=session.player.high ||
                current->second.xuid!=session.xuid ||
                std::memcmp(&current->second.client,&session.client,sizeof(EcUuid))) return {};
            auto identity=authenticated(sender);
            const auto* api=self->ingress();
            if (!identity || !api || api->instance_epoch!=epoch ||
                identity->value.trusted_xuid!=session.xuid ||
                std::memcmp(&identity->value.client_uuid,&session.client,sizeof(EcUuid))) return {};
            // A hub child carries a navigation lease, not an NPC restriction.
            if (parentMenu && !parentMenu(sender)) return {};
            // An Inn form can only check or register today's check-in. At
            // confirmation it must still point to the same verified NPC.
            if (inn && ((page.action!=life_panel::Action::Status &&
                        page.action!=life_panel::Action::RegisterCheckin) || !inn(sender))) return {};
            // A local UI lease verifies the current connection without
            // submitting a Core command. Actions still use fresh protected
            // Core invocations; this never confers action authority.
            if (life_panel::leaseOnly(page)) return life_panel::Reply{EC_OK,{}};
            if (page.action==life_panel::Action::FinalizeCheckin) {
                if (inn || page.parameter<=0 || !life_panel::exactReceipt(page.receipt) ||
                    !sender.isPlayerInitialized() || sender.isLoading() || !sender.isAlive() ||
                    !sender.isInWorld() || !inventoryMode(sender)) return {};
                identity->bindName();
                std::int64_t originalDay{};
                const auto result=life_ledger::finalizeCheckin(self->host,self->modDirectory,sender.getLevel(),*api,
                    identity->value,current->second.player,current->second.generation,page.receipt,originalDay,page.parameter);
                // A displayed day is never an authority or a selector for new rewards.
                if (result==EC_OK && originalDay!=page.parameter) return life_panel::Reply{EC_CONFLICT,{}};
                return life_panel::Reply{result,result==EC_OK?std::to_string(originalDay):std::string{}};
            }
            using LifeAction=life_panel::Action;
            if(page.action==LifeAction::AdvanceStarter||page.action==LifeAction::AdvanceCheckin||
               page.action==LifeAction::MakeupState||page.action==LifeAction::MakeupPrepare||
               page.action==LifeAction::MakeupStart||page.action==LifeAction::MakeupContinue||
               page.action==LifeAction::MakeupClose||page.action==LifeAction::StreakState||
               page.action==LifeAction::StreakPrepare||page.action==LifeAction::StreakStart||
               page.action==LifeAction::StreakClose) {
                if(inn||sender.isSimulated()||!sender.isPlayerInitialized()||sender.isLoading()||
                   !sender.isAlive()||!sender.isInWorld()||!inventoryMode(sender))return {};
                const auto who=self->liveSession(sender);
                if(!who||who->generation!=session.generation||who->id.low!=session.player.low||who->id.high!=session.player.high)return {};
                auto* level=&sender.getLevel();
                const auto deadline=std::min(expires,std::chrono::steady_clock::now()+std::chrono::seconds(4));
                const auto alive=[&]{
                    const auto fresh=self->liveSession(sender);
                    return std::chrono::steady_clock::now()<deadline&&fresh&&fresh->generation==who->generation&&
                        fresh->id.low==who->id.low&&fresh->id.high==who->id.high&&self->ingress()==api&&
                        api->instance_epoch==epoch&&sender.isPlayerInitialized()&&!sender.isLoading()&&
                        sender.isAlive()&&sender.isInWorld()&&inventoryMode(sender)&& &sender.getLevel()==level&&
                        (!parentMenu||parentMenu(sender));
                };
                const auto read=[&](life_panel::Request r)->std::optional<life_panel::Reply>{
                    if(!alive())return {};
                    const auto command=life_panel::command(r);
                    if(command.empty())return {};
                    const auto result=self->dispatchCommerceCommand(sender,session,epoch,deadline,command);
                    return result?std::optional<life_panel::Reply>{{result->status,result->body}}:std::nullopt;
                };
                identity->bindName();
                const auto asStatus=[](life_ledger::Outcome o)->EcStatus {
                    using O=life_ledger::Outcome;
                    switch(o){case O::Linked:return EC_OK;case O::OriginalNeedsLink:return EC_PENDING;
                    case O::Disabled:return EC_DENIED;case O::NoMatch:return EC_NOT_FOUND;default:return EC_CONFLICT;}
                };
                const auto leg=[](core_reward::Leg state){return std::string(core_reward::label(state));};
                if(page.action==LifeAction::AdvanceStarter) {
                    if(page.parameter||!life_panel::exactReceipt(page.receipt)||!self->inventoryService(true))
                        return life_panel::Reply{EC_DENIED,"本存档的隔离行囊物资服务未启用，未办理。"};
                    const auto original=life_panel::starterStatus(sender,[&](Player&,life_panel::Request r){
                        return r.action==LifeAction::StarterView?read(r):std::optional<life_panel::Reply>{};
                    });
                    if(!original||original->state!=life_panel::StarterState::AwaitingSettlement||original->receipt!=page.receipt)return {};
                    const auto result=core_reward::starter(alive,[&]()->EcStatus{
                        auto book=read({LifeAction::HandbookState});
                        if(!book||book->result!=EC_OK)return EC_CONFLICT;
                        if(book->text=="attach:v1"){
                            if(!read({LifeAction::AttachHandbook}))return EC_CONFLICT;
                            book=read({LifeAction::HandbookState});
                        }
                        return book&&book->result==EC_OK&&book->text=="owned:v1"?EC_OK:EC_CONFLICT;
                    },[&]()->EcStatus{
                        return asStatus(life_ledger::applyStarterSilver(self->host,self->modDirectory,*level,*api,
                            identity->value,who->id,who->generation,original->receipt,true));
                    },[&]{
                        StarterBatchWork work{&sender,alive};
                        EcStarterBatchResult state{sizeof(state),EC_STARTER_BATCH_VERSION};
                        const auto code=life_ledger::pickupStarterBatch(self->host,self->modDirectory,*level,who->id,
                            original->receipt,prepareStarterBatch,applyStarterBatch,&work,state);
                        using L=core_reward::Leg;
                        std::array<L,4> legs{L::Unknown,L::Unknown,L::Unknown,L::Unknown};
                        const auto saved=state.saved_mask,unknown=state.unknown_mask,ready=state.ready_mask,missing=state.reviewed_missing_mask;
                        if(state.struct_size!=sizeof(state)||state.struct_version!=EC_STARTER_BATCH_VERSION||
                           (saved|unknown|ready|missing)!=EC_STARTER_BATCH_ALL||(saved&unknown)||(saved&ready)||(saved&missing)||
                           (unknown&ready)||(unknown&missing)||(ready&missing)||
                           (code!=EC_OK&&code!=EC_PENDING&&code!=EC_NOT_READY)||
                           (code==EC_OK&&saved!=EC_STARTER_BATCH_ALL))return legs;
                        for(std::size_t i=0;i<legs.size();++i){
                            const auto bit=1u<<i;
                            legs[i]=(saved&bit)?L::Proven:(unknown&bit)?L::Pending:(missing&bit)?L::ReviewedMissing:L::Blocked;
                        }
                        return legs;
                    });
                    std::string text="电子手册："+leg(result.handbook)+"\n300 两："+leg(result.wallet);
                    constexpr std::array<std::string_view,4> names{"面包×8","火把×16","木剑×1","皮靴×1"};
                    for(std::size_t i=0;i<names.size();++i)text+="\n"+std::string(names[i])+"："+leg(result.items[i]);
                    text+=result.complete?"\n整套原行囊已核验完成，无需再次领取。":
                        "\n整套行囊尚未全部核验。待核验项请保留物品、等待独立存档审核。背包不足时请清出未交付物资所需的空格再继续原单；未知结果不会自动重发。";
                    return life_panel::Reply{static_cast<EcStatus>(result.complete?EC_OK:EC_PENDING),std::move(text)};
                }
                if(page.action==LifeAction::AdvanceCheckin) {
                    if(page.parameter<=0||!life_panel::exactReceipt(page.receipt))return {};
                    const auto original=life_panel::checkinView(sender,[&](Player&,life_panel::Request r){
                        return r.action==LifeAction::CheckinPanel?read(r):std::optional<life_panel::Reply>{};
                    });
                    if(!original||original->day!=page.parameter||original->state!=life_panel::CheckinDisplay::Pending||
                       original->receipt!=page.receipt)return {};
                    const auto plan=read({LifeAction::CheckinPlan,0,{},original->receipt});
                    if(!plan||plan->result!=EC_OK||!life_panel::displayable(plan->text))return {};
                    const auto result=core_reward::checkin(true,alive,[&]()->EcStatus{
                        std::int64_t day{};
                        const auto code=life_ledger::finalizeCheckin(self->host,self->modDirectory,*level,*api,
                            identity->value,who->id,who->generation,original->receipt,day,original->day);
                        return code==EC_OK&&day!=original->day?EC_CONFLICT:code;
                    },[&]()->EcStatus{
                        return asStatus(life_ledger::apply(self->host,self->modDirectory,*level,*api,identity->value,
                            who->id,who->generation,"confirm "+original->receipt));
                    },[&]()->EcStatus{
                        const auto before=native_player_xp::total(sender);
                        if(!before)return EC_NOT_READY;
                        XpWork work{&sender,level};
                        return life_ledger::claimCheckinXp(self->host,self->modDirectory,*level,*api,identity->value,
                            who->id,who->generation,original->receipt,*before,applyCheckinXp,&work);
                    },[&]()->EcStatus{
                        if(!self->inventoryService(true))return EC_DENIED;
                        InventoryWork work{&sender,-1,false};
                        work.checkinLevel=level;
                        std::int64_t delivery{};
                        return life_ledger::claimCheckinMaterial(self->host,self->modDirectory,*level,*api,identity->value,
                            who->id,who->generation,original->receipt,0,prepareClaimStack,applyStack,&work,work.checkinDay,delivery);
                    });
                    std::string text=life_panel::formatted(plan->text);
                    if(result.complete){
                        text+="\n\n已核验上述完整原奖励并按原服务日结算，不重复发放。";
                        const auto after=life_panel::checkinView(sender,[&](Player&,life_panel::Request r){
                            return r.action==LifeAction::CheckinPanel?read(r):std::optional<life_panel::Reply>{};
                        });
                        if(after)text+="\n"+life_panel::settledStreak(after->streak);
                    }else text+="\n\n银两／声望："+leg(result.wallet)+"\n经验："+leg(result.xp)+"\n物资："+leg(result.material)+
                        "\n整笔未结算；不计连签。已到账分项不重发、独立存档证据齐备后可从今日签到继续核验原单。";
                    return life_panel::Reply{static_cast<EcStatus>(result.complete?EC_OK:EC_PENDING),std::move(text)};
                }
                MenuRewardOutput output;
                if(page.action==LifeAction::MakeupState||page.action==LifeAction::MakeupPrepare||
                   page.action==LifeAction::MakeupStart||page.action==LifeAction::MakeupContinue||page.action==LifeAction::MakeupClose) {
                    if(!page.receipt.empty()||page.parameter<=0)return {};
                    const auto date=life_panel::serviceDate(page.parameter);
                    if(date.empty())return {};
                    if(page.action==LifeAction::MakeupPrepare){
                        self->historicalMakeupPlayer(sender,output,"reserve "+date);
                        if(output.reply.result==EC_OK&&alive()){
                            output=MenuRewardOutput{};
                            self->historicalMakeupPlayer(sender,output,"preflight "+date);
                        }
                    }else {
                        const std::string verb=page.action==LifeAction::MakeupState?"status ":
                            page.action==LifeAction::MakeupStart?"start ":page.action==LifeAction::MakeupContinue?"continue ":"close ";
                        self->historicalMakeupPlayer(sender,output,verb+date+(page.action==LifeAction::MakeupStart?" confirm-150":""));
                    }
                    return output.reply;
                }
                const auto tier=page.parameter%100,month=page.parameter/100;
                if(month!=life_panel::currentMonth()||(tier!=3&&tier!=7&&tier!=15))return {};
                const bool start=page.action==LifeAction::StreakStart;
                if(start?!life_panel::exactReceipt(page.receipt):!page.receipt.empty())return {};
                const std::string verb=page.action==LifeAction::StreakState?"status ":
                    page.action==LifeAction::StreakPrepare?"preflight ":start?"start ":"close ";
                if(tier==15){
                    const auto m=std::to_string(month);
                    if(m.size()!=6)return {};
                    const auto label=m.substr(0,4)+"-"+m.substr(4,2);
                    self->streak15Player(sender,output,verb+label+(start?" "+page.receipt+" confirm-15":
                        page.action==LifeAction::StreakClose?" confirm":""));
                }else self->streakPackagePlayer(sender,output,verb+std::to_string(tier)+
                    (start?" "+page.receipt+" confirm":page.action==LifeAction::StreakClose?" confirm":""));
                return output.reply;
            }
            if(page.action==LifeAction::PaidShop || page.action==LifeAction::PaidView ||
               page.action==LifeAction::PaidBuy || page.action==LifeAction::PaidEquip) {
                if(inn||!page.receipt.empty()||!sender.isPlayerInitialized()||sender.isLoading()||
                   !sender.isAlive()||!sender.isInWorld()||!presentation::readApi(self->host))return {};
                if(page.action==LifeAction::PaidShop) {
                    if(page.parameter||!life_ledger::paidTitleAvailable(self->host,self->modDirectory,sender.getLevel()))
                        return {};
                    return life_panel::Reply{EC_OK,{}};
                }
                if(page.parameter<1||page.parameter>static_cast<std::int64_t>(life::paid_titles::catalog.size()))return {};
                const auto id=static_cast<std::uint32_t>(page.parameter);
                using Kind=life_ledger::PaidTitleAction;
                const auto action=page.action==LifeAction::PaidBuy?Kind::Buy:
                    page.action==LifeAction::PaidEquip?Kind::Equip:Kind::Read;
                identity->bindName();
                EcPaidTitleOriginal original{};
                const auto status=life_ledger::paidTitle(self->host,self->modDirectory,sender.getLevel(),*api,
                    identity->value,current->second.player,current->second.generation,id,action,original);
                if(action==Kind::Read) {
                    if(status==EC_OK||status==EC_NOT_FOUND)return life_panel::Reply{status,{}};
                    return {};
                }
                if(status==EC_OK) {
                    if(action==Kind::Equip)return life_panel::Reply{EC_OK,"已佩戴。未扣除银两或声望。"};
                    return life_panel::Reply{EC_OK,original.flags==EC_PAID_TITLE_POSTED?
                        "购买已记账，称号永久持有。未扣声望；尚未佩戴。":
                        "已核对该称号的原购买单，仍永久持有。没有重复扣费或换装。"};
                }
                if(status==EC_INSUFFICIENT_COIN)return life_panel::Reply{status,"银两不足，未完成购买。"};
                if(status==EC_DENIED || status==EC_NOT_FOUND)
                    return life_panel::Reply{status,"声望、真实拥有或当前隔离存档未通过核验，未确认这次操作。"};
                return life_panel::Reply{status,"未确认结果。返回该称号查看原购买单，不要重复购买。"};
            }
            if ((page.action==life_panel::Action::ActiveTitle || page.action==life_panel::Action::TitleWardrobe ||
                 page.action==life_panel::Action::TitleEquip) &&
                (!sender.isPlayerInitialized() || sender.isLoading())) return {};
            // Re-run the range check before dispatch. Candidate IDs stay inside
            // server-side callbacks and are never included in the client form.
            using ContactAction=contacts_panel::Action;
            const auto inReach=[&](Player& other){
                if(!sender.isAlive()||!other.isAlive()||other.isInvisible()||sender.isInvisible()||
                   !inventoryMode(sender)||!inventoryMode(other)||static_cast<int>(sender.getDimensionId())!=static_cast<int>(other.getDimensionId()))
                    return false;
                const auto eye=sender.getEyePos(),goal=other.getHeadPos();
                const double x=eye.x-goal.x,y=eye.y-goal.y,z=eye.z-goal.z;
                return x*x+y*y+z*z<=144.0 && sender.canSee(goal,ShapeType::Collision);
            };
            if(page.action==life_panel::Action::Contacts&&page.contacts.action==ContactAction::Nearby) {
                if(page.parameter||!page.receipt.empty()||page.contacts.number||!page.contacts.code.empty()||
                   !page.contacts.target.empty()||!sender.isPlayerInitialized()||sender.isLoading()||
                   !sender.isInWorld()||self->sessions.size()>256)return {};
                std::vector<std::pair<std::string,std::string>> candidates;
                sender.getLevel().forEachPlayer([&](Player& other){
                    if(&other==&sender||other.isSimulated()||!other.isPlayerInitialized()||other.isLoading()||
                       !other.isInWorld()||!contacts_panel::validName(other.getRealName())||!inReach(other))return true;
                    const auto peer=self->liveSession(other);
                    if(peer)candidates.emplace_back(other.getRealName(),commissionIdText(peer->id));
                    return candidates.size()<12;
                });
                auto rows=nlohmann::json::array();
                for(const auto& [name,id]:candidates){
                    const auto check=self->dispatchCommerceCommand(sender,session,epoch,expires,
                        "invoke life friends discover player:"+id);
                    if(check&&check->status==EC_OK)rows.push_back({{"name",name},{"id",id}});
                    if(rows.size()>=6)break;
                }
                return life_panel::Reply{EC_OK,rows.dump()};
            }
            std::string command;
            if(page.action==life_panel::Action::Contacts &&
                (page.contacts.action==ContactAction::FindName||page.contacts.action==ContactAction::InviteName||
                 page.contacts.action==ContactAction::InviteNearby)){
                const auto& contact=page.contacts;
                const bool lookup=contact.action==contacts_panel::Action::FindName;
                if(page.parameter||!page.receipt.empty()||contact.number||!contacts_panel::validName(contact.code)||
                   (lookup?!contact.target.empty():!contacts_panel::validCode(contact.target))||
                   !sender.isPlayerInitialized()||sender.isLoading()||!sender.isInWorld()||
                   self->sessions.size()>256)return {};
                std::optional<EcPlayerId> found;
                bool ambiguous=false;
                sender.getLevel().forEachPlayer([&](Player& candidate){
                    if(&candidate==&sender||candidate.isSimulated()||!candidate.isPlayerInitialized()||
                       candidate.isLoading()||!candidate.isInWorld()||candidate.getRealName()!=contact.code||
                       (contact.action==ContactAction::InviteNearby&&!inReach(candidate)))return true;
                    const auto resolved=self->liveSession(candidate);
                    if(!resolved)return true;
                    if(found){ambiguous=true;return false;}
                    found=resolved->id;return true;
                });
                if(!found||ambiguous)return life_panel::Reply{EC_DENIED,"该知己操作当前不可用。"};
                const auto pinned=commissionIdText(*found);
                if(!lookup&&pinned!=contact.target)return life_panel::Reply{EC_CONFLICT,"目标已变更，请重新查找。"};
                if(lookup){
                    const auto reply=self->dispatchCommerceCommand(sender,session,epoch,expires,
                        "invoke life friends discover player:"+pinned);
                    if(!reply||reply->status!=EC_OK)return life_panel::Reply{EC_DENIED,"该知己操作当前不可用。"};
                    return life_panel::Reply{EC_OK,pinned};
                }
                command="invoke life friends request player:"+pinned;
            }else command=life_panel::command(page);
            if (command.empty()) return {};
            identity->bindName();
            EcNativeCommandRequest request{sizeof(request),EC_NATIVE_INGRESS_STRUCT_VERSION};
            request.origin=EC_NATIVE_ORIGIN_PLAYER;
            request.request_id=self->requestId();
            request.player=identity->value;
            request.command_text=view(command);
            std::array<char,EC_NATIVE_MAX_REPLY_UTF8_BYTES> storage{};
            EcUtf8Buffer text{storage.data(),static_cast<uint32_t>(storage.size()),0};
            EcNativeReply response{sizeof(response),EC_NATIVE_INGRESS_STRUCT_VERSION};
            const auto status=api->native_command(api->bridge_nonce,&request,&response,&text);
            const bool displayableConflict=status==EC_CONFLICT &&
                ((!inn && page.action==life_panel::Action::TitleEquip) ||
                 (inn && page.action==life_panel::Action::RegisterCheckin));
            const bool contactReply=page.action==life_panel::Action::Contacts&&
                (status==EC_DENIED||status==EC_INVALID_ARGUMENT||status==EC_CONFLICT||status==EC_LIMIT_EXCEEDED);
            if (status!=response.result || (status!=EC_OK && !displayableConflict && !contactReply) ||
                response.struct_size!=sizeof(response) || response.struct_version!=EC_NATIVE_INGRESS_STRUCT_VERSION ||
                response.reserved || response.pending_action.low || response.pending_action.high ||
                (response.flags & ~EC_NATIVE_REPLY_DEVELOPMENT_ONLY) ||
                text.data!=storage.data() || text.capacity!=storage.size() ||
                text.required<2 || text.required>storage.size() || storage[text.required-1]!=0 ||
                std::memchr(storage.data(),0,text.required-1))
                return {};
            if (page.action==life_panel::Action::ActiveTitle) {
                if(text.required==36 && storage[0]=='p' && storage[2]==':') {
                    if(!sender.isAlive()||!sender.isInWorld())return {};
                    const auto id=static_cast<std::uint32_t>(storage[1]-'0');
                    const auto* rank=life::paid_titles::find(id);
                    const std::string_view paidOriginal(storage.data()+3,32);
                    if(!rank||!life_panel::exactReceipt(paidOriginal))return {};
                    EcPaidTitleOriginal proven{};
                    const auto read=life_ledger::paidTitle(self->host,self->modDirectory,sender.getLevel(),*api,
                        identity->value,current->second.player,current->second.generation,id,
                        life_ledger::PaidTitleAction::Read,proven);
                    if(read!=EC_OK||commissionIdText(proven.receipt_id)!=paidOriginal)return {};
                    auto line=presentation::titleLine(self->host,identity->name,rank->name);
                    if(!line)return {};
                    return life_panel::Reply{EC_OK,std::move(*line)};
                }
                if (text.required!=2 || !life::honorary::validWire(storage[0]-'0')) return {};
                const auto title=static_cast<life::honorary::Title>(storage[0]-'0');
                auto line=title==life::honorary::Title::Default?
                    presentation::defaultTitleLine(self->host,current->second.player,identity->name):
                    presentation::titleLine(self->host,identity->name,life::honorary::name(title));
                if (!line) return {};
                return life_panel::Reply{EC_OK,std::move(*line)};
            }
            return life_panel::Reply{response.result,std::string(storage.data(),text.required-1)};
        };
    }
    bool openServiceNpcInn(Player& player,std::function<bool(Player&)> lease) {
        if (!lease) return false;
        auto invoke=makeLifeInvoke(player,std::move(lease));
        return invoke && life_panel::checkin(player,std::move(invoke),true);
    }
    bool openServiceNpcCommissions(Player& player,std::function<bool(Player&)> npc,std::function<bool(Player&)> back={},bool first=false) {
        const auto session=liveSession(player);
        const auto* core=ingress();
        if (!npc || !session || !core || !core->instance_epoch) return false;
        const auto epoch=core->instance_epoch;
        const auto expires=std::chrono::steady_clock::now()+std::chrono::minutes(2);
        auto invoke=[weak=std::weak_ptr<PanelAccess>{panelAccess},npc=std::move(npc),opened=*session,
                     epoch,expires,permitRewards=static_cast<bool>(back),progress=makeLifeInvoke(player)](
                     Player& sender,const commission_hall::Request& request)->std::optional<commission_hall::Reply> {
            auto handle=weak.lock();
            if (!handle) return {};
            std::lock_guard lock(handle->mutex);
            auto* self=handle->owner;
            if (!self || std::chrono::steady_clock::now()>=expires) return {};
            auto dispatch=self->host.guardTrustedDispatch();
            if (!dispatch || !self->active) return {};
            const auto current=self->liveSession(sender);
            const auto* currentCore=self->ingress();
            if (!current || current->generation!=opened.generation || current->id.low!=opened.id.low ||
                current->id.high!=opened.id.high || !currentCore || currentCore->instance_epoch!=epoch ||
                !npc(sender)) return {};
            using CommissionQuery=commission_hall::Query;
            const auto rewardQuery=request.query==CommissionQuery::RewardHistory||request.query==CommissionQuery::RewardClaim||
                request.query==CommissionQuery::RewardResume;
            if(rewardQuery) {
                // NPC scope remains read-only; the clock hub supplies a live child lease.
                if(!permitRewards||sender.isSimulated()||!sender.isPlayerInitialized()||sender.isLoading()||
                   !sender.isAlive()||!sender.isInWorld()||!inventoryMode(sender))return {};
                const auto opened=self->sessions.find(&sender);
                const auto world=self->commissionHooks.rewardWorld(sender.getLevel());
                if(opened==self->sessions.end()||!world)return commission_hall::Reply{{},"当前存档未通过悬赏发奖隔离验证。没有办理。"};
                const auto owner=opened->second;
                const auto deadline=std::min(expires,std::chrono::steady_clock::now()+std::chrono::seconds(4));
                auto identity=authenticated(sender);
                if(!identity)return {};
                identity->bindName();
                auto* level=&sender.getLevel();
                const auto alive=[&]{
                    const auto online=self->liveSession(sender);
                    const auto save=self->commissionHooks.rewardWorld(sender.getLevel());
                    return std::chrono::steady_clock::now()<deadline&&online&&online->generation==current->generation&&
                       online->id.low==current->id.low&&online->id.high==current->id.high&&save&&
                       save->low==world->low&&save->high==world->high&&self->ingress()==currentCore&&
                       currentCore->instance_epoch==epoch&&sender.isPlayerInitialized()&&!sender.isLoading()&&
                       sender.isAlive()&&sender.isInWorld()&&inventoryMode(sender)&& &sender.getLevel()==level&&npc(sender);
                };
                const auto history=[&]()->std::optional<std::string>{
                    if(!alive())return {};
                    const auto reply=self->dispatchCommerceCommand(sender,owner,epoch,deadline,"invoke life commission-reward-status panel");
                    if(!reply||reply->status!=EC_OK||!commission_hall::originals(reply->body))return {};
                    return reply->body;
                };
                if(request.query==CommissionQuery::RewardHistory){
                    if(request.period||request.version||!request.key.empty()||!request.receipt.empty())return {};
                    const auto data=history();
                    return data?std::optional<commission_hall::Reply>{{{},*data}}:std::nullopt;
                }
                const bool begin=request.query==CommissionQuery::RewardClaim;
                if(!commission_hall::validKey(request.key)||!request.version||!alive())return {};
                std::string command,terms;
                if(begin){
                    if(!request.receipt.empty())return {};
                    const auto detail=commission_hall::read(self->host,{CommissionQuery::Definition,request.period,request.key,request.version});
                    if(!detail||!detail->verifiedDefinition||!alive())return commission_hall::Reply{{},"该公开任务版本已经变化或不在开放期。未办理。"};
                    command="confirm "+request.key+" "+std::to_string(request.version);
                }else{
                    if(request.period||!life_panel::exactReceipt(request.receipt))return {};
                    const auto data=history();
                    const auto rows=data?commission_hall::originals(*data):std::nullopt;
                    const auto* row=rows?commission_hall::findOriginal(*rows,request.receipt):nullptr;
                    if(!row||row->key!=request.key||row->version!=request.version)return {};
                    terms=commission_hall::frozenTerms(*row)+"\n";
                    if(row->settled)return commission_hall::Reply{{},terms+"这份本人原单已结算。没有再次发放。"};
                    command="recover "+request.receipt;
                }
                std::string receipt;
                using O=life_ledger::CommissionOutcome;
                const auto posted=life_ledger::commissionLedger(self->host,self->modDirectory,*level,*currentCore,
                    identity->value,current->id,current->generation,*world,command,&receipt);
                if(posted!=O::Linked&&posted!=O::XpOnly) {
                    return commission_hall::Reply{{},terms+(posted==O::NoMatch?
                        "没有可核验的本人已完成任务或原账，未确认新入账。":
                        posted==O::Disabled?"隔离悬赏发奖策略未启用，或已失去批准。未确认入账。":
                        "存在待核验原单或账本结果不明。请在本人原单列表核对，不要重复申请。")};
                }
                if(!life_panel::exactReceipt(receipt)||(!begin&&receipt!=request.receipt)||!alive())return {};
                const auto result=core_reward::commission(EC_OK,alive,[&]()->EcStatus{
                    EcId128 completion{};
                    return life_ledger::finalizeCommission(self->host,self->modDirectory,*level,*currentCore,
                        identity->value,current->id,current->generation,*world,receipt,completion);
                },[&]()->EcStatus{
                    const auto before=native_player_xp::total(sender);
                    if(!before)return EC_NOT_READY;
                    XpWork work{&sender,level};EcId128 attempt{};
                    return life_ledger::claimCommissionXp(self->host,self->modDirectory,*level,*currentCore,identity->value,
                        current->id,current->generation,*world,receipt,*before,applyCommissionXp,&work,attempt);
                });
                // Read the exact newly prepared order again for the real frozen values.
                if(begin){
                    const auto data=history();
                    const auto rows=data?commission_hall::originals(*data):std::nullopt;
                    const auto* row=rows?commission_hall::findOriginal(*rows,receipt):nullptr;
                    if(row)terms=commission_hall::frozenTerms(*row)+"\n";
                }
                std::string text=terms+(posted==O::XpOnly?"原单不含钱包奖励。":"银两／声望原账已核验。");
                text+=result.complete?"\n完整原奖励已核验结算，不再发放。":
                    "\n经验："+std::string(core_reward::label(result.xp))+"\n整单尚未结算。已核验的原账不会重发；需要独立保存证据时请等待复核，从本人悬赏原单继续。";
                return commission_hall::Reply{{},std::move(text)};
            }
            if(!request.receipt.empty())return {};
            if(request.query==CommissionQuery::CommissionRewards || request.query==CommissionQuery::BossRewards) {
                if(request.period||request.version||!request.key.empty())return {};
                if(request.query==CommissionQuery::CommissionRewards && !self->commissionHooks.rewardWorld(sender.getLevel()))
                    return commission_hall::Reply{{},"当前存档未通过悬赏奖励验证。此页不改变任何原单。"};
                const auto cmd=request.query==CommissionQuery::CommissionRewards ?
                    "invoke life commission-reward-status":"invoke encounters pending-rewards";
                const auto it=self->sessions.find(&sender);
                if(it==self->sessions.end())return {};
                // Both routes bind the current Core identity; no supplied player, amount or receipt can change rewards.
                const auto reply=self->dispatchCommerceCommand(sender,it->second,epoch,expires,cmd);
                if(!reply||reply->status!=EC_OK||!life_panel::displayable(reply->body))
                    return commission_hall::Reply{{},"当前无法核验本人奖励状态。可能未启用此模块或隔离存档；未改变原单。"};
                return commission_hall::Reply{{},life_panel::formatted(reply->body)};
            }
            if (request.query!=CommissionQuery::Progress)
                return commission_hall::read(self->host,request);
            // No player's ID or computed eligibility can be supplied by a form.
            if (!progress || request.period || request.version || !request.key.empty()) return {};
            const auto reply=progress(sender,{life_panel::Action::Progress});
            if (!reply || reply->result!=EC_OK || !life_panel::displayable(reply->text))
                return commission_hall::Reply{{},"当前无法核验本人进度；不表示进度为零。"};
            return commission_hall::Reply{{},life_panel::formatted(reply->text)};
        };
        commission_hall::Invoke route=std::move(invoke);
        route.back=std::move(back);
        if(first){route.backToGuide=true;return commission_hall::firstPublished(player,std::move(route));}
        return commission_hall::open(player,std::move(route));
    }
    static eternal::host::ModuleState hubModule(const eternal::host::Snapshot& snapshot,std::string_view id) {
        const auto found=std::find_if(snapshot.modules.begin(),snapshot.modules.end(),
            [id](const auto& mod){return mod.id==id;});
        return found==snapshot.modules.end()?eternal::host::ModuleState::Disabled:found->state;
    }
    static std::string_view disabledHubModule(eternal::host::ModuleState state) {
        using M=eternal::host::ModuleState;
        if (state==M::Enabled) return {};
        if (state==M::Disabled || state==M::Unloaded) return "模块未开启";
        return "模块未就绪";
    }
    enum class HubOpen { Requested, NoSession, PresentationOff, PresentationUnavailable, ClockOff, AlreadyOpen, Cooldown, Unavailable };
    HubOpen showPlayerHub(Player& player,bool fromClock,std::uint64_t parentTicket=0,bool guide=false) {
        try {
            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch || !active || !host.onBoundThread() || player.isSimulated() ||
                !player.isPlayerInitialized() || player.isLoading() || !player.isInWorld()) return HubOpen::NoSession;
            const auto opened=liveSession(player);
            const auto* core=opened?ingress():nullptr;
            std::uint64_t provider{};
            if (!core || !core->instance_epoch) return HubOpen::NoSession;
            const auto modules=host.snapshot();
            if (!presentation::readApi(host,&provider) || !provider)
                return hubModule(modules,"presentation")==eternal::host::ModuleState::Disabled
                    ?HubOpen::PresentationOff:HubOpen::PresentationUnavailable;
            auto& state=sessions.at(&player).playerMenu;
            const auto now=std::chrono::steady_clock::now();
            if (state.state(now)==player_menu::Gate::State::Open) return HubOpen::AlreadyOpen;
            if (!parentTicket && !state.ready(now)) return HubOpen::Cooldown;
            const auto theme=presentation::formTheme(host);
            if (fromClock && !theme.playerClockMenu) return HubOpen::ClockOff;
            const auto stamp=parentTicket ? state.fromChild(parentTicket,now) : state.open(now);
            if (!stamp) return HubOpen::Cooldown;
            try {
                const std::weak_ptr<PanelAccess> weak=panelAccess;
                const auto epoch=core->instance_epoch;
                const auto expires=now+std::chrono::minutes(2);
                const auto mine=[weak,opened=*opened,epoch,expires,stamp,provider](Player& sender) noexcept {
                    try {
                        const auto lease=weak.lock();
                        if (!lease) return false;
                        const std::lock_guard lock(lease->mutex);
                        auto* self=lease->owner;
                        if (!self || !self->active || !self->host.onBoundThread() ||
                            std::chrono::steady_clock::now()>=expires ||
                            !sender.isPlayerInitialized() || sender.isLoading() || !sender.isInWorld()) return false;
                        const auto current=self->liveSession(sender);
                        const auto* ingress=current?self->ingress():nullptr;
                        std::uint64_t currentProvider{};
                        return ingress && ingress->instance_epoch==epoch &&
                            current->id.low==opened.id.low && current->id.high==opened.id.high &&
                            current->generation==opened.generation &&
                            self->sessions.at(&sender).playerMenu.accepts(stamp,std::chrono::steady_clock::now()) &&
                            presentation::readApi(self->host,&currentProvider) && currentProvider==provider;
                    } catch (...) {return false;}
                };
                auto back=[weak,mine,stamp,guide](Player& sender){
                    const auto lease=weak.lock();
                    if(!lease)return false;
                    const std::lock_guard lock(lease->mutex);
                    auto* self=lease->owner;
                    if(!self || !mine(sender))return false;
                    // Only navigate on an explicit Back. Cancel/busy never queues a form.
                    return self->showPlayerHub(sender,false,stamp,guide)==HubOpen::Requested;
                };
                const auto notes=sessions.at(&player).newcomerRoute;
                std::string body="选择入口不会签到、付款或传送。可用普通钟或 /eternalmenu 返回。";
                if(guide) {
                    body="读规矩 → 办理新手行囊 → 签到 → 选免费地标 → 完成一条在期委托。可跳步或重看；打开不算完成，发奖须另行确认并核验原单。";
                    const auto next=notes.next();
                    body+=next<newcomer::steps.size()?std::string("\n下一站建议：")+newcomer::titles[next]:
                        "\n五个入口均已请求过；请到本人档案或悬赏堂核对真实进度。";
                    body+="\n访问标记仅本次登录有效；驿站前先松开潜行。退出后可从钟表重新进入。";
                }
                ll::form::SimpleForm form(presentation::styled(guide?"初入永恒 · 五站路线":"江湖快捷菜单",theme.heading),
                    presentation::styled(body,theme.body));
                const auto hud=personalHud.setting({opened->id,opened->generation},epoch);
                std::array<bool,player_menu::entries.size()> listed{};
                const auto layout=newcomer::layout(guide,theme.playerMenuOrder);
                for (std::size_t i=0;i<layout.count;++i) {
                    const auto slot=layout.slots[i];
                    if(slot.kind!=newcomer::Slot::Business){
                        handbook::button(form,slot.kind==newcomer::Slot::Guide?"新手路线 · 初入永恒":
                            slot.kind==newcomer::Slot::Home?"返回快捷菜单":"关闭",
                            slot.kind==newcomer::Slot::Guide?theme.button:theme.back);
                        continue;
                    }
                    const auto index=slot.index;
                    const auto& entry=player_menu::entries[index];
                    auto label=std::string(guide?newcomer::titles[i]:entry.title);
                    if(guide && notes.opened[i])label+=" · 本次已请求入口";
                    if(guide && entry.route==player_menu::Route::Station && notes.atLandmark)label+=" · 本次已核对到站";
                    const auto unavailable=disabledHubModule(hubModule(modules,entry.module));
                    listed[index]=unavailable.empty();
                    if (!listed[index]) {
                        label+=" · ";
                        label+=unavailable;
                    } else if (entry.route==player_menu::Route::Checkin) {
                        const auto status=life_panel::checkinView(player,makeLifeInvoke(player,{},mine));
                        if (!status) label+=" · 暂无法核对";
                        else switch(status->state) {
                        case life_panel::CheckinDisplay::Unregistered: label+=" · 未登记";break;
                        case life_panel::CheckinDisplay::Pending: label+=" · 奖励待结算";break;
                        case life_panel::CheckinDisplay::Settled: label+=" · 已结算";break;
                        }
                    } else if (entry.route==player_menu::Route::Compact) {
                        using M=personal_hud::Mode;
                        label=hud==M::Compact?"关闭个人轻量浮条":
                            (hud==M::Off?"开启个人轻量浮条":"切换到轻量浮条 · 替换当前模式");
                    }
                    handbook::button(form,label,listed[index]?theme.button:theme.back,
                        entry.route==player_menu::Route::Handbook?theme.noticeIcon:std::string{});
                }
                form.sendTo(player,[weak,mine,back,stamp,listed,layout,guide,hud,epoch,opened=*opened](Player& sender,int choice,ll::form::FormCancelReason reason) {
                    try {
                        const auto lease=weak.lock();
                        if (!lease) return;
                        const std::lock_guard lock(lease->mutex);
                        auto* self=lease->owner;
                        if (!self || !self->active) return;
                        auto guard=self->host.guardTrustedDispatch();
                        if (!guard || !mine(sender) || !self->sessions.at(&sender).playerMenu.close(stamp)) return;
                        if (reason==ModalFormCancelReason::UserBusy) {
                            sender.sendMessage("客户端正显示其他界面。关闭后再用时钟或 /eternalmenu；未执行任何操作。");
                            return;
                        }
                        if (reason) return;
                        const auto slot=layout.at(choice);
                        if(!slot || slot->kind==newcomer::Slot::Close)return;
                        if(slot->kind!=newcomer::Slot::Business){
                            if(self->showPlayerHub(sender,false,stamp,slot->kind==newcomer::Slot::Guide)!=HubOpen::Requested)
                                sender.sendMessage("路线暂不可用；请重开总菜单。");
                            return;
                        }
                        using R=player_menu::Route;
                        const auto selected=slot->index;
                        const auto& entry=player_menu::entries[selected];
                        const auto route=entry.route;
                        const auto unavailable=disabledHubModule(hubModule(self->host.snapshot(),entry.module));
                        if (!listed[selected] || !unavailable.empty()) {
                            sender.sendMessage(unavailable.empty()?"此功能刚恢复，请重开总菜单；本次没有执行。":
                                std::string(entry.title)+"："+std::string(unavailable)+"。请重开总菜单查看其他服务。");
                            return;
                        }
                        bool shown=false;
                        switch (route) {
                        case R::Checkin: case R::Archive: {
                            auto invoke=self->makeLifeInvoke(sender,{},mine);
                            invoke.back=back;invoke.backToGuide=guide;
                            shown=invoke && (route==R::Checkin ? life_panel::checkin(sender,std::move(invoke))
                                           : guide ? life_panel::starter(sender,std::move(invoke))
                                                   : life_panel::open(sender,std::move(invoke)));
                            break;
                        }
                        case R::Handbook: {
                            handbook::Access route=mine; route.back=back;route.backToGuide=guide;
                            shown=handbook::home(self->host,sender,std::move(route));break;
                        }
                        case R::Bank: shown=self->openCommerceBankFor(sender,mine);break;
                        case R::Bounties: shown=self->openServiceNpcCommissions(sender,mine,back,guide);break;
                        case R::Market: case R::Shop: shown=self->openCommerceMarketFor(sender,route==R::Shop,mine);break;
                        case R::Orders: shown=self->openCommerceInboxFor(sender,mine);break;
                        case R::EventPass: shown=self->showEventPass(sender,mine);break;
                        case R::Reputation: shown=self->openReputationFor(sender,mine);break;
                        case R::Fenghua: shown=self->openFenghuaFor(sender,mine);break;
                        case R::Station: {
                            std::function<void(Player&)> arrived;
                            if(guide) arrived=[weak,mine](Player& who){
                                const auto lease=weak.lock();
                                if(!lease)return;
                                const std::lock_guard lock(lease->mutex);
                                if(lease->owner && mine(who))lease->owner->sessions.at(&who).newcomerRoute.atLandmark=true;
                            };
                            shown=self->worldValidation.openPublicStation(sender,mine,std::move(arrived),guide?std::function<bool(Player&)>(back):std::function<bool(Player&)>{});break;
                        }
                        case R::Compact: {
                            using M=personal_hud::Mode;
                            using E=personal_hud::Enable;
                            const personal_hud::Session key{opened.id,opened.generation};
                            if (self->personalHud.setting(key,epoch)!=hud) {
                                sender.sendMessage("浮条设置已变化，请重开总菜单；本次没有覆盖设置。");
                                return;
                            }
                            if (hud==M::Compact) {
                                self->personalHud.remove(key);
                                sender.sendMessage("轻量浮条已关闭。");
                                return;
                            }
                            const auto result=self->personalHud.add(key,epoch,M::Compact);
                            sender.sendMessage(result==E::Ok?"已开启仅本人可见的轻量浮条；重新打开总菜单可关闭。":
                                result==E::Full?"浮条名额已满，稍后可再试。":"浮条服务暂不可用，未更改设置。");
                            return;
                        }
                        }
                        if(guide && shown && mine(sender)) {
                            const auto step=newcomer::stepIndex(route);
                            if(step<newcomer::steps.size())self->sessions.at(&sender).newcomerRoute.opened[step]=true;
                        }
                        if (!shown && guide && route==R::Bounties) {
                            sender.sendMessage("没有可核验的在期委托；未接取或发奖。可稍后重开路线。");return;
                        }
                        if (!shown) sender.sendMessage(route==R::Station
                            ?"请先站直并松开潜行；只有本服已开放的免费地标可通过驿站进入。"
                            :"此入口所需模块或隔离配置未就绪。你可以重新打开总菜单选择其他服务。");
                    } catch (...) {}
                });
                return HubOpen::Requested;
            } catch (...) {
                if(auto it=sessions.find(&player);it!=sessions.end() &&
                   it->second.generation==opened->generation)it->second.playerMenu.close(stamp);
                throw;
            }
        } catch (...) {return HubOpen::Unavailable;}
    }

    static bool ordinaryClock(const ItemStack& item) {
        return !item.isNull() && player_menu::plainClock(item.getTypeName(),item.mCount,item.getAuxValue(),
                                                       item.mUserData && item.mUserData->size()!=0);
    }
    bool openPlayerClock(Player& player,const ItemStack& gesture) {
        return host.onBoundThread() && active && clockPlayer(player) && ordinaryClock(gesture) &&
               ordinaryClock(player.getSelectedItem()) && showPlayerHub(player,true)==HubOpen::Requested;
    }

    void openMobileMenu(CommandOrigin const& origin,CommandOutput& output) {
        try {
            auto dispatch=host.guardTrustedDispatch();
            if (!dispatch || !active || origin.getOriginType()!=CommandOriginType::Player) {
                output.error("快捷菜单仅供本人客户端打开。");return;
            }
            auto* entity=origin.getEntity();
            if (!entity || !entity->isPlayer()) {output.error("快捷菜单需要玩家会话。");return;}
            auto& player=*static_cast<Player*>(entity);
            if (!(origin.getSourceId()==player.getNetworkIdentifier()) ||
                origin.getSourceSubId()!=player.getClientSubId() ||
                !player.isPlayerInitialized() || player.isLoading() || !player.isInWorld()) {
                output.error("请在本人客户端加载完成后打开菜单。");return;
            }
            switch (showPlayerHub(player,false)) {
            case HubOpen::Requested: output.success("已请求打开个人总菜单。");break;
            case HubOpen::NoSession: output.error("当前玩家会话无法核验，请在加载完成后重试。");break;
            case HubOpen::PresentationOff: output.error("呈现模块未开启。仍可通过已开放的原命令进入各功能。");break;
            case HubOpen::PresentationUnavailable: output.error("呈现模块服务未就绪，暂时无法打开总菜单。");break;
            case HubOpen::AlreadyOpen: output.error("你的总菜单仍在打开状态：请先关闭；若客户端没有显示，稍后重试。");break;
            case HubOpen::Cooldown: output.error("菜单操作过快，请稍等一秒再试。");break;
            default: output.error("菜单暂不可用，未执行任何功能。");break;
            }
        } catch (...) {output.error("暂无法打开个人总菜单。");}
    }
    bool openProtectedHandbook(Player& player,const ItemStack* gesture=nullptr) {
        try{
            auto dispatch=host.guardTrustedDispatch();
            if(!dispatch||!inventoryMode(player)||!player.isPlayerInitialized()||player.isLoading()||
               !player.isInWorld()||!player.isAlive()||!native_handbook::hasSeal(player.getSelectedItem()))return false;
            const auto online=liveSession(player);
            const auto* core=online?ingress():nullptr;
            if(!core||!core->instance_epoch)return false;
            const auto epoch=core->instance_epoch;
            const auto expires=std::chrono::steady_clock::now()+std::chrono::minutes(2);
            if(const auto i=sessions.find(&player);i==sessions.end()||std::chrono::steady_clock::now()<i->second.handbookAfter)
                return false;
            const auto original=life_ledger::verifiedHandbookOriginal(host,modDirectory,player,online->id,gesture);
            if(!original)return false;
            const auto guard=[weak=std::weak_ptr<PanelAccess>{panelAccess},opened=*online,epoch,expires,saved=*original](
                    Player& sender) noexcept {
                try{
                    const auto access=weak.lock();
                    if(!access)return false;
                    const std::lock_guard lock(access->mutex);
                    auto* self=access->owner;
                    if(!self||std::chrono::steady_clock::now()>=expires||!inventoryMode(sender)||
                       !sender.isPlayerInitialized()||sender.isLoading()||!sender.isInWorld()||!sender.isAlive())return false;
                    const auto who=self->liveSession(sender);
                    const auto* core=who?self->ingress():nullptr;
                    if(!core||core->instance_epoch!=epoch||who->generation!=opened.generation||
                       who->id.low!=opened.id.low||who->id.high!=opened.id.high)return false;
                    const auto item=life_ledger::verifiedHandbookOriginal(self->host,self->modDirectory,sender,who->id);
                    return item&&item->world.low==saved.world.low&&item->world.high==saved.world.high&&
                        item->claim.low==saved.claim.low&&item->claim.high==saved.claim.high&&
                        item->serial.low==saved.serial.low&&item->serial.high==saved.serial.high;
                }catch(...){return false;}
            };
            if(!handbook::home(host,player,guard))return false;
            if(const auto i=sessions.find(&player);i!=sessions.end()&&i->second.generation==online->generation)
                i->second.handbookAfter=std::chrono::steady_clock::now()+std::chrono::seconds(2);
            return true;
        }catch(...){return false;}
    }
    void protectedHandbookCommand(CommandOrigin const& origin,CommandOutput& output) {
        try{
            if(!active||!host.onBoundThread()||origin.getOriginType()!=CommandOriginType::Player){
                output.error("物理手册仅限原件持有人的当前认证会话。");return;
            }
            auto* entity=origin.getEntity();
            if(!entity||!entity->isPlayer()){
                output.error("请从自己的游戏客户端打开江湖手册。");return;
            }
            auto& player=*static_cast<Player*>(entity);
            if(!(origin.getSourceId()==player.getNetworkIdentifier())||origin.getSourceSubId()!=player.getClientSubId()){
                output.error("请从自己的游戏客户端打开江湖手册。");return;
            }
            if(openProtectedHandbook(player)){output.success("已核对本人手持的江湖手册原件。");return;}
            output.error("未核验手持原件，或手册正打开。仍可用 /ecore life 查看电子手册，或 /eternal handbook 阅读公开内容。");
        }catch(...){output.error("未核验手持原件；没有修改物品。");}
    }

    void scanMobileMenu() noexcept {
        if (mobileMenuScanned || !active || !host.onBoundThread() ||
            ll::getGamingStatus()!=ll::GamingStatus::Running) return;
        mobileMenuScanned=true;
        try {
            auto guard=host.guardTrustedDispatch();
            if (!guard) return;
            const std::weak_ptr<PanelAccess> weak=panelAccess;
            const auto installed=mobile_menu::registerAvailable([weak](CommandOrigin const& origin,CommandOutput& output) {
                const auto lease=weak.lock();
                if (!lease) {output.error("快捷菜单暂不可用。");return;}
                const std::lock_guard lock(lease->mutex);
                if (lease->owner) lease->owner->openMobileMenu(origin,output);
                else output.error("快捷菜单暂不可用。");
            },presentation::readApi(host)!=nullptr);
            if (!installed.entry || !installed.alias[0] || !installed.alias[1])
                log(EM_LOG_INFO,"Mobile menu skipped unavailable/reserved command names; original menu routes are unchanged");
        } catch (...) {
            try {log(EM_LOG_WARNING,"Mobile menu registration could not complete; original menu routes are unchanged");}
            catch (...) {}
        }
    }

    void driveFenghua(Level& level,std::uint64_t epoch) noexcept {
        try {
            if(!active || !host.onBoundThread() || !epoch || sessions.empty() || sessions.size()>64) {
                fenghuaCadence.reset();return;
            }
            const auto live=ll::service::getLevel();
            if(!live||&*live!=&level){fenghuaCadence.reset();return;}
            if(fenghuaTickLevel!=&level||fenghuaTickEpoch!=epoch){
                fenghuaTickLevel=&level;fenghuaTickEpoch=epoch;fenghuaCadence.reset();fenghuaCursor=0;
            }
            const auto when=fenghua::Clock::now();
            if(!fenghuaCadence.observe(when))return;
            const auto world=worldValidation.fenghuaWorld(level);
            if(!world||!fenghua::mandatoryKit(level))return;
            auto guard=host.guardTrustedDispatch();
            const auto* ingressApi=guard?ingress():nullptr;
            if(!ingressApi||ingressApi->instance_epoch!=epoch||!presentation::readApi(host))return;
            std::size_t eligible{};
            bool serviced{};
            level.forEachPlayer([&](Player& p) {
                auto found=sessions.find(&p);
                if(found==sessions.end()||!fenghua::same(found->second.fenghuaPackWorld,*world)||
                   !p.isPlayerInitialized()||p.isLoading()||!p.isAlive()||!p.isInWorld()||
                   &p.getLevel()!=&level||!inventoryMode(p))return true;
                if(eligible++!=fenghuaCursor)return true;
                serviced=true;
                auto& state=found->second;
                auto identity=authenticated(p);
                const auto session=liveSession(p);
                if(!identity||!session||session->generation!=state.generation||
                   !fenghua::same(session->id,state.player))return false;
                const auto pos=p.getPosition();
                if(!fenghua::finite(pos))return false;
                const auto distance=state.fenghuaLastPosition?fenghua::distance2(pos,*state.fenghuaLastPosition):0.0f;
                const bool moving=state.fenghuaLastPosition&&when>=state.fenghuaLastSample&&
                    when-state.fenghuaLastSample<std::chrono::seconds(8)&&distance>=0.0016f&&distance<=16.0f;
                state.fenghuaLastPosition=pos;state.fenghuaLastSample=when;
                identity->bindName();
                EcFenghuaOriginal proof{};
                const auto status=fenghua::apply(host,*ingressApi,identity->value,state.player,state.generation,
                    *world,EC_FENGHUA_ACTIVE,0,0,proof);
                const auto* style=fenghua::catalog::style(proof.style);
                if(status!=EC_OK||proof.flags!=EC_FENGHUA_ORIGINAL||!style)return false;
                if(state.fenghuaAsset!=style->id||state.fenghuaAssetUntil<=when) {
                    state.fenghuaAsset=0;
                    if(!fenghua::loadedStyle(level,*style))return false;
                    state.fenghuaAsset=style->id;state.fenghuaAssetUntil=when+std::chrono::seconds(3);
                }
                if(fenghua::Clock::now()-when<=std::chrono::milliseconds(125))
                    fenghua::emit(p,proof,pos,moving,fenghuaCadence.budget());
                return false; // One authenticated viewer and at most five packets per admitted sample.
            });
            fenghuaCursor=serviced?fenghuaCursor+1:0;
        } catch (...) {fenghuaCadence.reset();}
    }
    bool openReputationFor(Player& player,std::function<bool(Player&)> npc={}) {
        try {
            auto guard=host.guardTrustedDispatch();
            const auto* api=guard?ingress():nullptr;
            if(!active||!api||!api->instance_epoch||!liveSession(player)||
               !player.isPlayerInitialized()||player.isLoading()||!player.isInWorld()||
               (npc&&!npc(player)))return false;
            const auto opened=sessions.at(&player);
            const auto reply=dispatchCommerceCommand(player,opened,api->instance_epoch,
                std::chrono::steady_clock::now()+std::chrono::minutes(2),"reputation-board");
            if(!reply||reply->status!=EC_OK)return false;
            const auto theme=presentation::formTheme(host);
            ll::form::SimpleForm form(presentation::styled("江湖名望堂",theme.heading),
                handbook::colored(reply->body,theme.body));
            handbook::button(form,"关闭",theme.back);
            form.sendTo(player,[](Player&,int,ll::form::FormCancelReason){});
            return true;
        }catch(...){return false;}
    }
    bool openFenghuaFor(Player& player,std::function<bool(Player&)> npc={}) {
        try {
            if(!active||!host.onBoundThread()||!player.isPlayerInitialized()||player.isLoading()||!player.isInWorld())return false;
            const auto session=liveSession(player);
            const auto* api=ingress();
            const auto world=worldValidation.fenghuaWorld(player.getLevel());
            if(!session||!api||!api->instance_epoch||!world||(npc&&!npc(player)))return false;
            const auto epoch=api->instance_epoch;
            const auto expires=fenghua::Clock::now()+std::chrono::minutes(2);
            const auto opened=sessions.at(&player);
            const std::weak_ptr<PanelAccess> weak=panelAccess;
            auto invoke=[weak,opened,epoch,world=*world,expires,npc](Player& sender,fenghua_panel::Request request)
                ->std::optional<fenghua_panel::Reply>{
                const auto lease=weak.lock();
                if(!lease)return {};
                std::lock_guard lock(lease->mutex);
                auto* self=lease->owner;
                if(!self||!self->active||fenghua::Clock::now()>=expires||(npc&&!npc(sender)))return {};
                auto guard=self->host.guardTrustedDispatch();
                auto identity=authenticated(sender);
                const auto session=self->liveSession(sender);
                const auto found=self->sessions.find(&sender);
                const auto* api=guard?self->ingress():nullptr;
                const auto current=self->worldValidation.fenghuaWorld(sender.getLevel());
                if(!api||api->instance_epoch!=epoch||!identity||!session||found==self->sessions.end()||
                   !current||!fenghua::same(*current,world)||!fenghua::same(session->id,opened.player)||
                   session->generation!=opened.generation||opened.xuid!=identity->value.trusted_xuid||
                   std::memcmp(&identity->value.client_uuid,&opened.client,sizeof(EcUuid))||
                   !sender.isPlayerInitialized()||sender.isLoading()||!sender.isInWorld()||!sender.isAlive())return {};
                if(request.action==EC_FENGHUA_BUY||request.action==EC_FENGHUA_EQUIP) {
                    const auto* style=fenghua::catalog::style(request.style);
                    if(!style||!inventoryMode(sender)||self->sessions.size()>64||
                       !fenghua::same(found->second.fenghuaPackWorld,world)||!presentation::readApi(self->host)||
                       !fenghua::loadedStyle(sender.getLevel(),*style))
                        return fenghua_panel::Reply{EC_DENIED,{}};
                    const auto bound=self->worldValidation.fenghuaWorld(sender.getLevel());
                    if(!bound||!fenghua::same(*bound,world))return {};
                }
                identity->bindName();
                EcFenghuaOriginal result{};
                const auto status=fenghua::apply(self->host,*api,identity->value,session->id,session->generation,world,
                    request.action,request.style,request.tier,result);
                return fenghua_panel::Reply{status,result};
            };
            return fenghua_panel::open(player,std::move(invoke));
        }catch(...){return false;}
    }
    void openFenghua(CommandOrigin const& origin,CommandOutput& output) {
        try {
            if(!active||!host.onBoundThread()||origin.getOriginType()!=CommandOriginType::Player){
                output.error("风华阁仅对本人认证客户端开放。");return;
            }
            auto* entity=origin.getEntity();
            if(!entity||!entity->isPlayer()){output.error("需要真实玩家身份。");return;}
            auto& player=*static_cast<Player*>(entity);
            if(!(origin.getSourceId()==player.getNetworkIdentifier())||origin.getSourceSubId()!=player.getClientSubId()){
                output.error("请从本人客户端打开风华阁。");return;
            }
            if(openFenghuaFor(player))output.success("已请求打开风华阁。");
            else output.error("风华阁未启用或暂不可用。");
        }catch(...){output.error("风华阁暂不可用。");}
    }
    void openLife(CommandOrigin const& origin,CommandOutput& output) {
        try {
            if (!active || !host.onBoundThread() || origin.getOriginType()!=CommandOriginType::Player) {
                output.error("江湖档案仅可由已认证玩家打开。"); return;
            }
            auto* actor=origin.getEntity();
            if (!actor || !actor->isPlayer()) {
                output.error("江湖档案需要玩家身份。"); return;
            }
            auto& player=*static_cast<Player*>(actor);
            auto invoke=makeLifeInvoke(player);
            if (invoke && life_panel::open(player,std::move(invoke))) output.success("已请求打开江湖档案。");
            else output.error("江湖档案未启用或暂不可用。");
        } catch (...) {output.error("江湖档案暂不可用。");}
    }
    std::optional<commerce_market::Reply> dispatchCommerceCommand(Player& player,const Session& opened,
        std::uint64_t coreEpoch,std::chrono::steady_clock::time_point deadline,
        std::string_view command) {
        auto dispatch=host.guardTrustedDispatch();
        if(!dispatch||!active||std::chrono::steady_clock::now()>=deadline)return {};
        const auto session=sessions.find(&player);
        auto identity=authenticated(player);
        const auto* api=ingress();
        if(session==sessions.end()||!identity||!api||api->instance_epoch!=coreEpoch||
           opened.xuid!=identity->value.trusted_xuid||opened.xuid!=session->second.xuid||
           opened.generation!=session->second.generation||
           opened.player.low!=session->second.player.low||opened.player.high!=session->second.player.high||
           std::memcmp(&opened.client,&session->second.client,sizeof(EcUuid))||
           std::memcmp(&opened.client,&identity->value.client_uuid,sizeof(EcUuid)))return {};
        if(command.empty())return {};
        identity->bindName();
        EcNativeCommandRequest request{sizeof(request),EC_NATIVE_INGRESS_STRUCT_VERSION};
        request.origin=EC_NATIVE_ORIGIN_PLAYER;
        request.request_id=requestId();
        request.player=identity->value;
        request.command_text=view(command);
        std::array<char,EC_NATIVE_MAX_REPLY_UTF8_BYTES> storage{};
        EcUtf8Buffer text{storage.data(),static_cast<uint32_t>(storage.size()),0};
        EcNativeReply response{sizeof(response),EC_NATIVE_INGRESS_STRUCT_VERSION};
        const auto status=api->native_command(api->bridge_nonce,&request,&response,&text);
        if(status!=response.result||response.struct_size!=sizeof(response)||
           response.struct_version!=EC_NATIVE_INGRESS_STRUCT_VERSION||response.reserved||
           response.pending_action.low||response.pending_action.high||
           (response.flags&~EC_NATIVE_REPLY_DEVELOPMENT_ONLY)||
           text.data!=storage.data()||text.capacity!=storage.size()||!text.required||
           text.required>storage.size()||storage[text.required-1]!=0||
           std::memchr(storage.data(),0,text.required-1)){
            if(command.starts_with("invoke commerce transfer confirm ")||command.starts_with("invoke commerce gift "))
                return commerce_market::Reply{EC_PENDING,
                    "原支付回执暂不可用，请勿重付。先查本人钱庄账簿。单号 "+commissionIdText(request.request_id)};
            return {};
        }
        return commerce_market::Reply{status,std::string(storage.data(),text.required-1)};
    }
    std::optional<std::string> readCommerceInbox(Player& player,const Session& opened,
        std::uint64_t coreEpoch,std::chrono::steady_clock::time_point deadline,
        std::string_view command) {
        auto result=dispatchCommerceCommand(player,opened,coreEpoch,deadline,command);
        if(!result||result->status!=EC_OK)return {};
        return std::move(result->body);
    }
    commerce_inbox::PickupOutcome confirmCommercePickup(Player& player,const Session& opened,std::uint64_t coreEpoch,
        std::chrono::steady_clock::time_point deadline,const commerce_inbox::PickupTarget& expected) {
        auto dispatch=host.guardTrustedDispatch();
        if(!dispatch||!active||std::chrono::steady_clock::now()>=deadline)return EC_EXPIRED;
        if(!inventoryMode(player)||!inventoryService(true))return EC_NOT_READY;
        // Re-authorize the exact self-owned pending parcel on a fresh Core invocation,
        // then ask the same custody allocator to compare its durable attempt number.
        const auto bytes=readCommerceInbox(player,opened,coreEpoch,deadline,
                                             commerce_inbox::nativePickupRead(expected.id));
        const auto current=bytes?commerce_inbox::pickupTarget(*bytes,expected.id):std::nullopt;
        if(!current||*current!=expected)return EC_CONFLICT;
        // The native allocator uses the first 36 slots. Only report a full
        // inventory when we observed all 36, before submitting the claim.
        auto& inventory=player.getInventory();
        if(inventory.getContainerSize()>=36){
            bool hasSpace=false;
            for(int slot=0;slot<36&&!hasSpace;++slot)hasSpace=inventory.getItem(slot).isNull();
            if(!hasSpace)return {EC_NOT_READY,true};
        }
        return claimInventory(player,opened.player,static_cast<std::uint64_t>(expected.id),expected.attempt);
    }
    bool openCommerceInboxFor(Player& player,std::function<bool(Player&)> parentLease={}) {
        try {
            auto guard=host.guardTrustedDispatch();
            if(!guard||!active||!host.onBoundThread()||player.isSimulated()||!player.isPlayerInitialized()||
               player.isLoading()||!player.isInWorld()||(parentLease&&!parentLease(player)))return false;
            const auto* api=ingress();
            if(!liveActor(player)||!api||!api->instance_epoch)return false;
            const auto opened=sessions.at(&player);
            const auto epoch=api->instance_epoch;
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::minutes(2);
            std::weak_ptr<PanelAccess> weak=panelAccess;
            auto read=[weak,opened,epoch,deadline,parentLease](Player& sender,commerce_inbox::Section section,
                                                  std::int64_t before)
                      ->std::optional<std::string> {
                // A form may remain in the client after Host disable/destruction.
                // No original Player*, ingress table, or unguarded Impl* is captured.
                auto lease=weak.lock();
                if(!lease)return {};
                std::lock_guard lock(lease->mutex);
                if(!lease->owner||(parentLease&&!parentLease(sender)))return {};
                return lease->owner->readCommerceInbox(sender,opened,epoch,deadline,
                    commerce_inbox::nativeReadCommand(section,before));
            };
            commerce_inbox::PickupActions pickup;
            pickup.inspectOrder=[weak,opened,epoch,deadline,parentLease](Player& sender,std::int64_t id)
                                ->std::optional<std::string> {
                if(id<=0)return {};
                auto lease=weak.lock();
                if(!lease)return {};
                const std::lock_guard lock(lease->mutex);
                if(!lease->owner||(parentLease&&!parentLease(sender)))return {};
                // Keep this read route disjoint from recover/close-rejected: those can
                // write settlement records and must not run from a simple lookup.
                const auto reply=lease->owner->dispatchCommerceCommand(sender,opened,epoch,deadline,
                    "invoke commerce market receipt "+std::to_string(id));
                if(!reply || reply->body.empty() || reply->body.size()>1024)return {};
                if(reply->status==EC_OK || reply->status==EC_NOT_FOUND || reply->status==EC_CONFLICT)
                    return reply->body;
                return {};
            };
            if(inventoryMode(player)&&inventoryService(true)){
                pickup.inspect=[weak,opened,epoch,deadline,parentLease](Player& sender,std::int64_t id)
                               ->std::optional<std::string> {
                    auto lease=weak.lock();
                    if(!lease)return {};
                    std::lock_guard lock(lease->mutex);
                    if(!lease->owner||(parentLease&&!parentLease(sender))||!inventoryMode(sender)||!lease->owner->inventoryService(true))return {};
                    return lease->owner->readCommerceInbox(sender,opened,epoch,deadline,
                                                             commerce_inbox::nativePickupRead(id));
                };
                pickup.submit=[weak,opened,epoch,deadline,parentLease](
                    Player& sender,const commerce_inbox::PickupTarget& expected)->commerce_inbox::PickupOutcome {
                    auto lease=weak.lock();
                    if(!lease)return EC_REVOKED;
                    std::lock_guard lock(lease->mutex);
                    if(!lease->owner||(parentLease&&!parentLease(sender)))return EC_REVOKED;
                    return lease->owner->confirmCommercePickup(sender,opened,epoch,deadline,expected);
                };
            }
            return commerce_inbox::open(player,std::move(read),{},std::move(pickup));
        }catch(...) {return false;}
    }
    void openCommerceInbox(CommandOrigin const& origin,CommandOutput& output) {
        try {
            if(!active||!host.onBoundThread()||origin.getOriginType()!=CommandOriginType::Player) {
                output.error("个人商贸记录需要已认证的在线玩家。");return;
            }
            auto* entity=origin.getEntity();
            if(!entity||!entity->isPlayer()){output.error("请在游戏内打开个人商贸记录。");return;}
            auto& player=*static_cast<Player*>(entity);
            if(!(origin.getSourceId()==player.getNetworkIdentifier())||
               origin.getSourceSubId()!=player.getClientSubId()||!openCommerceInboxFor(player))
                output.error("个人商贸记录暂不可用。请在本人客户端完成登录后重试。");
            else output.success("个人商贸记录已打开。");
        } catch(...) { output.error("个人商贸记录暂不可用。"); }
    }
    bool openCommerceBankFor(Player& player,std::function<bool(Player&)> npcValid={}) {
        try {
            auto dispatch=host.guardTrustedDispatch();
            const auto* api=dispatch?ingress():nullptr;
            if(!api||!api->instance_epoch||!liveActor(player)||!player.isPlayerInitialized()||
               player.isLoading()||(npcValid&&!npcValid(player)))return false;
            const auto opened=sessions.at(&player);
            const auto epoch=api->instance_epoch;
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::minutes(2);
            const std::weak_ptr<PanelAccess> weak=panelAccess;
            auto invoke=[weak,opened,epoch,deadline,npcValid](Player& sender,std::string_view cmd)
                ->std::optional<commerce_bank::Reply> {
                if(cmd!="invoke commerce balance"&&cmd!="invoke commerce rich-list"&&cmd!="invoke commerce ledger"&&
                   !cmd.starts_with("invoke commerce transfer-quote ui ")&&
                   !cmd.starts_with("invoke commerce transfer confirm ")&&
                   !cmd.starts_with("invoke commerce gift ")&&
                   !cmd.starts_with("invoke commerce gift-claim "))return {};
                const auto lease=weak.lock();if(!lease)return {};
                const std::lock_guard lock(lease->mutex);auto* self=lease->owner;
                if(!self||!self->active||!self->host.onBoundThread()||
                   !sender.isPlayerInitialized()||sender.isLoading()||(npcValid&&!npcValid(sender)))return {};
                return self->dispatchCommerceCommand(sender,opened,epoch,deadline,cmd);
            };
            auto find=[weak,opened,epoch,deadline,npcValid](Player& sender,std::string_view name)
               ->std::optional<commerce_bank::Payee> {
                if(name.empty()||name.size()>128||std::any_of(name.begin(),name.end(),
                   [](unsigned char c){return c<32||c==127;}))return {};
                const auto lease=weak.lock();if(!lease)return {};
                const std::lock_guard lock(lease->mutex);auto* self=lease->owner;
                if(!self||!self->active||!self->host.onBoundThread()||
                   std::chrono::steady_clock::now()>=deadline||(npcValid&&!npcValid(sender)))return {};
                const auto* core=self->ingress();const auto current=self->liveSession(sender);
                if(!core||core->instance_epoch!=epoch||!current||
                   current->generation!=opened.generation||
                   current->id.low!=opened.player.low||current->id.high!=opened.player.high)return {};
                std::optional<commerce_bank::Payee> target;
                bool ambiguous=false;
                sender.getLevel().forEachPlayer([&](Player& candidate){
                    if(!candidate.isPlayerInitialized()||candidate.isLoading()||
                       candidate.getRealName()!=name)return true;
                    const auto actor=self->liveActor(candidate);
                    if(!actor)return true;
                    if(&candidate==&sender||target){ambiguous=true;return false;}
                    auto label=std::string(name);
                    for(std::size_t pos=0;(pos=label.find("§",pos))!=std::string::npos;pos+=2)
                        label.replace(pos,2,"·");
                    target=commerce_bank::Payee{commissionIdText(*actor),std::move(label)};
                    return true;
                });
                return ambiguous?std::nullopt:target;
            };
            return commerce_bank::open(player,std::move(invoke),std::move(find));
        } catch(...) {return false;}
    }
    void openCommerceBank(CommandOrigin const& origin,CommandOutput& output) {
        auto* entity=origin.getOriginType()==CommandOriginType::Player?origin.getEntity():nullptr;
        if(!entity||!entity->isPlayer()){output.error("钱庄需要本人在游戏内认证。");return;}
        auto& player=*static_cast<Player*>(entity);
        if(!(origin.getSourceId()==player.getNetworkIdentifier())||
           origin.getSourceSubId()!=player.getClientSubId()){
            output.error("无法确认本人连接，未打开钱庄。");return;
        }
        if(openCommerceBankFor(player))output.success("江湖钱庄已打开。");
        else output.error("钱庄暂不可用。");
    }
    bool openCommerceMarketFor(Player& player,bool stalls,std::function<bool(Player&)> npcValid={}) {
        try {
            auto dispatch=host.guardTrustedDispatch();
            const auto* api=dispatch?ingress():nullptr;
            if(!active||!api||!api->instance_epoch||!liveActor(player)||!inventoryMode(player)||
               !player.isPlayerInitialized()||player.isLoading()||!player.isInWorld()||
               !inventoryService(true)||(npcValid&&!npcValid(player)))return false;
            const auto opened=sessions.at(&player);
            const auto epoch=api->instance_epoch;
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::minutes(2);
            std::weak_ptr<PanelAccess> weak=panelAccess;
            auto invoke=[weak,opened,epoch,deadline,stalls,npcValid](Player& sender,std::string_view command)
                    ->std::optional<commerce_market::Reply> {
                if(stalls){
                    if(command!="invoke commerce stalls ui catalog"&&
                       !command.starts_with("invoke commerce buy confirm "))return {};
                }else if(command!="invoke commerce market ui catalog"&&
                         !command.starts_with("invoke commerce market ui quote ")&&
                         !command.starts_with("invoke commerce market-buy "))return {};
                auto lease=weak.lock();
                if(!lease)return {};
                const std::lock_guard lock(lease->mutex);
                auto* self=lease->owner;
                if(!self||!self->active||!self->host.onBoundThread()||!inventoryMode(sender)||
                   !sender.isPlayerInitialized()||sender.isLoading()||!sender.isInWorld()||
                   !self->inventoryService(true)||(npcValid&&!npcValid(sender)))return {};
                // Re-authenticate on every dispatch, including NPC proximity
                // and the exact original isolated save when supplied.
                return self->dispatchCommerceCommand(sender,opened,epoch,deadline,command);
            };
            return stalls?commerce_consignments::open(player,std::move(invoke)):
                          commerce_market::open(player,std::move(invoke));
        } catch(...) {return false;}
    }
    void openCommerceMarket(CommandOrigin const& origin,CommandOutput& output,bool stalls=false) {
        try {
            if(!active||!host.onBoundThread()||origin.getOriginType()!=CommandOriginType::Player) {
                output.error("江湖集市需要已认证的在线玩家。");return;
            }
            auto* entity=origin.getEntity();
            if(!entity||!entity->isPlayer()){output.error("请在游戏内打开江湖集市。");return;}
            auto& player=*static_cast<Player*>(entity);
            if(!(origin.getSourceId()==player.getNetworkIdentifier())||
               origin.getSourceSubId()!=player.getClientSubId()){
                output.error("请由本人客户端打开江湖集市。");return;
            }
            if(openCommerceMarketFor(player,stalls))output.success(stalls?"大侠商铺已打开。":"江湖集市已打开。");
            else output.error(stalls?"大侠商铺暂不可用。":"江湖集市暂不可用；请确认隔离交割服务。");
        } catch(...) {output.error("江湖集市暂不可用。");}
    }
    void openCommerceAudit(CommandOrigin const& origin,CommandOutput& output) {
        try {
            if(!active||!host.onBoundThread()||origin.getOriginType()!=CommandOriginType::Player){
                output.error("审核台仅向已认证的服主开放。");return;
            }
            auto* entity=origin.getEntity();
            if(!entity||!entity->isPlayer()){output.error("请在游戏内打开审核台。");return;}
            auto& player=*static_cast<Player*>(entity);
            const auto* api=ingress();
            if(!api||!api->instance_epoch||!liveActor(player)){
                output.error("玩家会话不可用，请重新连接。");return;
            }
            const auto opened=sessions.at(&player);
            const auto epoch=api->instance_epoch;
            const auto deadline=std::chrono::steady_clock::now()+std::chrono::minutes(2);
            const std::weak_ptr<PanelAccess> weak=panelAccess;
            auto read=[weak,opened,epoch,deadline](Player& sender,const commerce_audit::Request& request)
                        ->std::optional<std::string> {
                auto lease=weak.lock();
                if(!lease)return {};
                std::lock_guard lock(lease->mutex);
                if(!lease->owner)return {};
                // Native dispatch re-authenticates this player; Commerce separately
                // verifies the current Owner role for both list and detail.
                return lease->owner->readCommerceInbox(sender,opened,epoch,deadline,
                                                        commerce_audit::nativeReadCommand(request));
            };
            if(commerce_audit::open(player,std::move(read)))output.success("只读交割审核台已打开。");
            else output.error("审核台不可用，或当前会话不是已认证服主。");
        } catch(...) {output.error("交割审核台暂不可用。");}
    }
    void hudCommand(CommandOrigin const& origin,CommandOutput& output,personal_hud::Mode mode) {
        try {
            if(!active || !host.onBoundThread() || origin.getOriginType()!=CommandOriginType::Player) {
                output.error("个人浮条仅可由已认证的玩家操作。");return;
            }
            auto* entity=origin.getEntity();
            if(!entity || !entity->isPlayer()) {output.error("此命令需要玩家会话。");return;}
            auto& player=*static_cast<Player*>(entity);
            if (player.isSimulated() || !(origin.getSourceId()==player.getNetworkIdentifier()) ||
                origin.getSourceSubId()!=player.getClientSubId()) {
                output.error("浮条需要本人当前客户端连接。");return;
            }
            auto dispatch=host.guardTrustedDispatch();
            const auto session=dispatch?liveSession(player):std::nullopt;
            const auto* api=session?ingress():nullptr;
            if(!session || !api || !api->instance_epoch) {output.error("玩家会话暂不可用。");return;}
            const personal_hud::Session key{session->id,session->generation};
            if(mode==personal_hud::Mode::Off) {
                personalHud.remove(key);
                output.success("个人浮条已关闭。");
            } else if(mode==personal_hud::Mode::Status) {
                const auto current=personalHud.setting(key,api->instance_epoch);
                if(current==personal_hud::Mode::Compact) output.success("个人浮条：轻量模式，仅本人可见。");
                else if(current==personal_hud::Mode::Checkin) output.success("个人浮条：坐标、生命及本人签到轮播。");
                else if(current==personal_hud::Mode::On) output.success("个人浮条：仅坐标与生命。");
                else output.success("个人浮条未开启。");
            } else {
                const auto outcome=personalHud.add(key,api->instance_epoch,mode);
                if(outcome==personal_hud::Enable::Ok) {
                    if(mode==personal_hud::Mode::Checkin)
                        output.success("个人浮条已加入本人签到轮播。输入 /ecore hud on 恢复普通模式。");
                    else if(mode==personal_hud::Mode::Compact)
                        output.success("轻量浮条已开启。输入 /ecore hud off 关闭。");
                    else output.success("个人浮条仅自己可见。/ecore hud compact 切换轻量模式，/ecore hud off 关闭。");
                } else if(outcome==personal_hud::Enable::Full)
                    output.error("当前浮条名额已满，请稍后尝试。");
                else if(mode==personal_hud::Mode::Checkin)
                    output.error("签到轮播暂不可用。请确认已启用江湖档案和浮条服务。");
                else output.error("浮条暂不可用。");
            }
        } catch (...) {output.error("个人浮条暂不可用。");}
    }

    void selfLedgerHudCommand(CommandOrigin const& origin,CommandOutput& output) {
        try {
            if (!active || !host.onBoundThread() || origin.getOriginType()!=CommandOriginType::Player) {
                output.error("随身账本仅限已认证的本人。");return;
            }
            auto* entity=origin.getEntity();
            if (!entity || !entity->isPlayer()) {output.error("此命令需要玩家会话。");return;}
            auto& player=*static_cast<Player*>(entity);
            const auto visible=[&] {
                return player.isPlayerInitialized() && !player.isLoading() &&
                       player.isInWorld() && player.isAlive();
            };
            auto dispatch=host.guardTrustedDispatch();
            const auto session=dispatch && visible()?liveSession(player):std::nullopt;
            const auto* core=session?ingress():nullptr;
            const auto* renderer=core?presentation::readApi(host):nullptr;
            auto identity=renderer?authenticated(player):std::nullopt;
            if (!session || !core || !core->instance_epoch || !identity) {
                output.error("随身账本暂不可用。");return;
            }
            const personal_hud::Session key{session->id,session->generation};
            const auto epoch=core->instance_epoch;
            if (!personalHud.permitWallet(key)) {
                output.error("随身账本查询限流，请稍后再试。");return;
            }
            identity->bindName();
            using self_ledger_hud::Asset;
            const auto balance=self_ledger_hud::read(*core,identity->value,key.id,requestId(),Asset::Money);
            const auto reputation=self_ledger_hud::read(*core,identity->value,key.id,requestId(),Asset::Reputation);
            const auto frame=presentation::now();
            const auto pulse=self_ledger_hud::render(*renderer,frame,identity->name,balance,reputation);
            if (pulse.empty()) {output.error("本次没有可核验的本人账本项目。");return;}
            const auto current=visible()?liveSession(player):std::nullopt;
            const auto* currentCore=current?ingress():nullptr;
            if (!active || !current || !currentCore || currentCore->instance_epoch!=epoch ||
                personal_hud::Session{current->id,current->generation}!=key) {
                output.error("随身账本会话已失效。");return;
            }
            if (!presentation::sendNotice(player,*renderer,frame,EP_NOTICE_ACTIONBAR,pulse)) {
                output.error("随身账本暂不可用。");return;
            }
            personalHud.holdForWallet(key,epoch);
            // Do not echo private values into command output or server logs.
            output.success("已向本人屏幕发送本次可读取的账本项目。");
        } catch (...) {output.error("随身账本暂不可用。");}
    }

    void poemDeliveryCommand(CommandOrigin const& origin,CommandOutput& output,
                             std::optional<uint32_t> setting) {
        try {
            if (!active || !host.onBoundThread() || origin.getOriginType()!=CommandOriginType::Player) {
                output.error("诗笺偏好仅可由已认证的本人在游戏内操作。");return;
            }
            auto* entity=origin.getEntity();
            if (!entity || !entity->isPlayer()) {output.error("此命令需要玩家会话。");return;}
            auto& player=*static_cast<Player*>(entity);
            auto dispatch=host.guardTrustedDispatch();
            const auto session=dispatch && player.isPlayerInitialized() && !player.isLoading() ?
                liveSession(player) : std::nullopt;
            const auto* core=session?ingress():nullptr;
            if (!session || !core || !core->instance_epoch) {
                output.error("玩家会话暂不可用。");return;
            }
            const auto mode=loginPoem.preference({session->id,session->generation},setting);
            if (!mode) {output.error("诗笺偏好暂不可用，或操作过快，请稍后重试。");return;}
            switch (*mode) {
            case EP_LOGIN_POEM_CHAT: output.success("首登诗笺：仅本人聊天。");return;
            case EP_LOGIN_POEM_CENTER: output.success("首登诗笺：仅本人屏幕中央，长句仍走聊天。");return;
            case EP_LOGIN_POEM_QUIET: output.success("首登诗笺：静默，不推送；仍可主动查看今日诗笺。");return;
            default: output.error("无法核实诗笺偏好。");return;
            }
        } catch (...) {output.error("诗笺偏好暂不可用。");}
    }

    std::optional<personal_hud::Session> resolveHudPlayer(Player& player,bool authenticate) {
        if(authenticate) {
            const auto live=liveSession(player);
            if(live) return personal_hud::Session{live->id,live->generation};
            return {};
        }
        const auto found=sessions.find(&player);
        if(found==sessions.end()) return {};
        return personal_hud::Session{found->second.player,found->second.generation};
    }

    bool enable() {
        mobileMenuScanned=false;
        nextConsignmentExpiry={};
        active = true;
        if (!registered) {
            auto& bus = ll::event::EventBus::getInstance();
            joins = bus.emplaceListener<ll::event::PlayerJoinEvent>([this](ll::event::PlayerJoinEvent& e) { if (active && !e.isCancelled()) join(e.self(),true); });
            disconnects = bus.emplaceListener<ll::event::PlayerDisconnectEvent>([this](ll::event::PlayerDisconnectEvent& e) { if (active) leave(e.self()); });
            ticks = bus.emplaceListener<ll::event::ServerLevelTickEvent>([this](ll::event::ServerLevelTickEvent& event) {
                if (const auto* api = ingress()) {
                    const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
                    const auto epoch=api->instance_epoch;
                    api->tick(api->bridge_nonce, static_cast<uint64_t>(millis));
                    commissionHooks.onTick(event.level());
                    orbXp.onTick(event.level());
                    friendPresence.tick(event.level(),epoch);
                    loginPoem.tick(event.level(),epoch,[this,epoch](Player& player)
                            ->std::optional<presentation::LoginPoemSession> {
                        const auto* current=ingress();
                        if (!current || current->instance_epoch!=epoch) return {};
                        const auto session=liveSession(player);
                        if (!session) return {};
                        return presentation::LoginPoemSession{session->id,session->generation};
                    });
                    driveFenghua(event.level(),epoch);
                    personalHud.tick(event.level(),epoch,[this,epoch](Player& player,bool authenticate)
                            ->std::optional<personal_hud::Session> {
                        if(authenticate) {
                            const auto* current=ingress();
                            if(!current || current->instance_epoch!=epoch) return {};
                        }
                        return resolveHudPlayer(player,authenticate);
                    });
                }
                scanMobileMenu();
                worldValidation.onTravelTick(event.level());
                sweepConsignmentExpiry(event.level());
                if(active) {
                    encountersValidation.pollConsoleSpawn();
                    encountersValidation.pollConsoleRecovery();
                }
            });
            if (!joins || !disconnects || !ticks) {
                active = false;
                if (joins) bus.removeListener<ll::event::PlayerJoinEvent>(joins);
                if (disconnects) bus.removeListener<ll::event::PlayerDisconnectEvent>(disconnects);
                if (ticks) bus.removeListener<ll::event::ServerLevelTickEvent>(ticks);
                joins.reset(); disconnects.reset(); ticks.reset();
                return false;
            }
            const std::weak_ptr<PanelAccess> handbookAccess=panelAccess;
            // Some client/gesture combinations never reach baseUseItem for
            // clocks/compasses. Each explicit fallback rechecks the same item.
            handbookGestures=bus.emplaceListener<ll::event::PlayerUseItemEvent>(
                [handbookAccess](ll::event::PlayerUseItemEvent& e) {
                    try {
                        if(e.isCancelled())return;
                        const auto clock=native_management_clock::hasSeal(e.item());
                        const bool handbook=native_handbook::hasSeal(e.item());
                        const bool plain=!clock&&!handbook&&!e.self().isSneaking()&&ordinaryClock(e.item());
                        if(!clock&&!handbook&&!plain)return;
                        const auto access=handbookAccess.lock();
                        if(!access)return;
                        const std::lock_guard lock(access->mutex);
                        if(!access->owner)return;
                        const bool opened=clock?access->owner->openManagementFor(e.self(),true,&e.item()):
                            handbook?access->owner->openProtectedHandbook(e.self(),&e.item()):
                                     access->owner->openPlayerClock(e.self(),e.item());
                        if(opened)e.cancel();
                    }catch(...){}
                });
            // Bedrock may not send a use-in-air for passive items. This separate
            // explicit gesture never takes over ordinary container/door interactions.
            playerClockSurface=bus.emplaceListener<ll::event::PlayerInteractBlockEvent>(
                [handbookAccess](ll::event::PlayerInteractBlockEvent& e) {
                    try {
                        if(e.isCancelled())return;
                        const auto access=handbookAccess.lock();
                        if(!access)return;
                        const std::lock_guard lock(access->mutex);
                        auto* owner=access->owner;
                        if(!owner || !owner->active || !owner->host.onBoundThread() ||
                           !e.self().isSneaking() || !ordinaryClock(e.item()))return;
                        const auto& where=e.blockPos();
                        const auto& source=e.self().getDimensionBlockSourceConst();
                        if(where.y<source.getMinHeight() || where.y>=source.getMaxHeight() ||
                           !source.getChunkAt(where))return;
                        const auto& block=source.getBlock(where);
                        if(!player_menu::surface(e.self().isSneaking(),block.getTypeName()))return;
                        if(const auto hit=e.block(); hit && hit->getTypeName()!=block.getTypeName())return;
                        if(owner->openPlayerClock(e.self(),e.item()))e.cancel();
                    }catch(...){}
                });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore", "永恒世界核心：身份与权限诊断", CommandPermissionLevel::Any)
                .overload().text("handbook-compass")
                .execute([handbookAccess](CommandOrigin const& origin,CommandOutput& output){
                    const auto access=handbookAccess.lock();
                    if(!access){output.error("暂无法查验物理手册。");return;}
                    const std::lock_guard lock(access->mutex);
                    if(access->owner)access->owner->protectedHandbookCommand(origin,output);
                    else output.error("暂无法查验物理手册。");
                });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore", "永恒世界核心：身份与权限诊断", CommandPermissionLevel::Any)
                .overload<NativeParams>().text("native").required("request")
                .execute([this](CommandOrigin const& origin, CommandOutput& output, NativeParams const& params) { commandText(origin, output, params.request.mText); });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore", "永恒世界核心：身份与权限诊断", CommandPermissionLevel::Any)
                .overload().text("reputation-board")
                .execute([this](CommandOrigin const& origin, CommandOutput& output) {
                    if(origin.getOriginType()!=CommandOriginType::Player) {
                        output.error("江湖榜仅供已认证玩家查看。"); return;
                    }
                    commandText(origin,output,"reputation-board");
                });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore", "永恒世界核心：身份与权限诊断", CommandPermissionLevel::Any)
                .overload<NativeParams>().text("custody").required("request")
                .execute([this](CommandOrigin const& origin, CommandOutput& output, NativeParams const& params) {
                    inventoryCommand(origin, output, params);
                });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore", "永恒世界核心：身份与权限诊断", CommandPermissionLevel::Any)
                .overload().text("management")
                .execute([this](CommandOrigin const& origin, CommandOutput& output) {
                    openManagement(origin,output);
                });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore", "永恒世界核心：身份与权限诊断", CommandPermissionLevel::Any)
                .overload().text("management-clock")
                .execute([handbookAccess](CommandOrigin const& origin,CommandOutput& output) {
                    const auto access=handbookAccess.lock();
                    if(!access){output.error("暂不可查验管理时钟。");return;}
                    const std::lock_guard lock(access->mutex);
                    if(access->owner)access->owner->openManagement(origin,output,true);
                    else output.error("暂不可查验管理时钟。");
                });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore", "永恒世界核心：身份与权限诊断", CommandPermissionLevel::Any)
                .overload().text("life")
                .execute([this](CommandOrigin const& origin,CommandOutput& output) {
                    openLife(origin,output);
                });
            const std::weak_ptr<PanelAccess> weakFenghua=panelAccess;
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload().text("fenghua")
                .execute([weakFenghua](CommandOrigin const& origin,CommandOutput& output) {
                    const auto lease=weakFenghua.lock();
                    if(!lease){output.error("风华阁暂不可用。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if(lease->owner)lease->owner->openFenghua(origin,output);
                    else output.error("风华阁暂不可用。");
                });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload().text("bank")
                .execute([this](CommandOrigin const& origin,CommandOutput& output) {
                    openCommerceBank(origin,output);
                });
            const std::weak_ptr<PanelAccess> weakLifeLedger=panelAccess;
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload<NativeParams>().text("streak-pack").required("request")
                .execute([weakLifeLedger](CommandOrigin const& origin,CommandOutput& output,NativeParams const& params) {
                    const auto lease=weakLifeLedger.lock();
                    if(!lease){output.error("连签补给包暂不可用。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if(lease->owner)lease->owner->streakPackageCommand(origin,output,params);
                    else output.error("连签补给包暂不可用。");
                });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload<NativeParams>().text("life-makeup").required("request")
                .execute([weakLifeLedger](CommandOrigin const& origin,CommandOutput& output,NativeParams const& params) {
                    const auto lease=weakLifeLedger.lock();
                    if(!lease){output.error("补签预留暂不可用。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if(lease->owner)lease->owner->historicalMakeupCommand(origin,output,params);
                    else output.error("补签预留暂不可用。");
                });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload<NativeParams>().text("streak15").required("request")
                .execute([weakLifeLedger](CommandOrigin const& origin,CommandOutput& output,NativeParams const& params) {
                    const auto lease=weakLifeLedger.lock();
                    if(!lease){output.error("15 日里程碑暂不可用。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if(lease->owner)lease->owner->streak15Command(origin,output,params);
                    else output.error("15 日里程碑暂不可用。");
                });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload<NativeParams>().text("commission-reward").required("request")
                .execute([weakLifeLedger](CommandOrigin const& origin,CommandOutput& output,NativeParams const& params) {
                    const auto lease=weakLifeLedger.lock();
                    if (!lease) return;
                    std::lock_guard lock(lease->mutex);
                    if (lease->owner) lease->owner->commissionRewardCommand(origin,output,params);
                });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload<NativeParams>().text("bounty-xp").required("request")
                .execute([weakLifeLedger](CommandOrigin const& origin,CommandOutput& output,NativeParams const& params) {
                    const auto lease=weakLifeLedger.lock();
                    if(!lease){output.error("悬赏经验暂不可用。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if(lease->owner)lease->owner->claimCommissionXpCommand(origin,output,params);
                    else output.error("悬赏经验暂不可用。");
                });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload<NativeParams>().text("life-finalize").required("request")
                .execute([weakLifeLedger](CommandOrigin const& origin,CommandOutput& output,NativeParams const& params) {
                    const auto lease=weakLifeLedger.lock();
                    if(!lease){output.error("签到结算暂不可用。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if(lease->owner)lease->owner->finalizeCheckinCommand(origin,output,params);
                    else output.error("签到结算暂不可用。");
                });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload<NativeParams>().text("life-items").required("request")
                .execute([weakLifeLedger](CommandOrigin const& origin,CommandOutput& output,NativeParams const& params) {
                    const auto lease=weakLifeLedger.lock();
                    if(!lease){output.error("隔离签到物资暂不可用。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if(lease->owner)lease->owner->checkinItemsCommand(origin,output,params);
                    else output.error("隔离签到物资暂不可用。");
                });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload<NativeParams>().text("life-xp").required("request")
                .execute([weakLifeLedger](CommandOrigin const& origin,CommandOutput& output,NativeParams const& params) {
                    const auto lease=weakLifeLedger.lock();
                    if(!lease){output.error("隔离签到经验暂不可用。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if(lease->owner)lease->owner->checkinXpCommand(origin,output,params);
                    else output.error("隔离签到经验暂不可用。");
                });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload<NativeParams>().text("starter-silver").required("request")
                .execute([weakLifeLedger](CommandOrigin const& origin,CommandOutput& output,NativeParams const& params) {
                    const auto lease=weakLifeLedger.lock();
                    if(!lease){output.error("隔离新手银两暂不可用。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if(lease->owner)lease->owner->starterSilverCommand(origin,output,params);
                    else output.error("隔离新手银两暂不可用。");
                });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload<NativeParams>().text("starter-items").required("request")
                .execute([weakLifeLedger](CommandOrigin const& origin,CommandOutput& output,NativeParams const& params) {
                    const auto lease=weakLifeLedger.lock();
                    if(!lease){output.error("行囊领取暂不可用。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if(lease->owner)lease->owner->starterItemsCommand(origin,output,params);
                    else output.error("行囊领取暂不可用。");
                });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload<NativeParams>().text("life-ledger").required("request")
                .execute([weakLifeLedger](CommandOrigin const& origin,CommandOutput& output,NativeParams const& params) {
                    const auto lease=weakLifeLedger.lock();
                    if (!lease) {output.error("隔离签到账本暂不可用。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if (lease->owner) lease->owner->lifeLedgerCommand(origin,output,params);
                    else output.error("隔离签到账本暂不可用。");
                });
            const std::weak_ptr<PanelAccess> weakHud=panelAccess;
            auto& hud=ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any);
            const auto bindHud=[&](const char* text,personal_hud::Mode mode) {
                hud.overload().text("hud").text(text).execute(
                    [weakHud,mode](CommandOrigin const& origin,CommandOutput& output) {
                        const auto lease=weakHud.lock();
                        if(!lease){output.error("个人浮条暂不可用。");return;}
                        std::lock_guard lock(lease->mutex);
                        if(lease->owner) lease->owner->hudCommand(origin,output,mode);
                        else output.error("个人浮条暂不可用。");
                    });
            };
            bindHud("on",personal_hud::Mode::On);
            bindHud("checkin",personal_hud::Mode::Checkin);
            bindHud("compact",personal_hud::Mode::Compact);
            bindHud("off",personal_hud::Mode::Off);
            bindHud("status",personal_hud::Mode::Status);
            hud.overload().text("hud").text("ledger").execute(
                [weakHud](CommandOrigin const& origin,CommandOutput& output) {
                    const auto lease=weakHud.lock();
                    if (!lease) {output.error("随身账本暂不可用。");return;}
                    std::lock_guard lock(lease->mutex);
                    if (lease->owner) lease->owner->selfLedgerHudCommand(origin,output);
                    else output.error("随身账本暂不可用。");
                });
            const auto bindPoem=[&](const char* text,std::optional<uint32_t> setting) {
                hud.overload().text("poem-delivery").text(text).execute(
                    [weakHud,setting](CommandOrigin const& origin,CommandOutput& output) {
                        const auto lease=weakHud.lock();
                        if (!lease) {output.error("诗笺偏好暂不可用。");return;}
                        std::lock_guard lock(lease->mutex);
                        if (lease->owner) lease->owner->poemDeliveryCommand(origin,output,setting);
                        else output.error("诗笺偏好暂不可用。");
                    });
            };
            bindPoem("chat",EP_LOGIN_POEM_CHAT);
            bindPoem("center",EP_LOGIN_POEM_CENTER);
            bindPoem("off",EP_LOGIN_POEM_QUIET);
            bindPoem("status",std::nullopt);
            const std::weak_ptr<PanelAccess> weakHomes=panelAccess;
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload().text("homes")
                .execute([weakHomes](CommandOrigin const& origin,CommandOutput& output) {
                    const auto lease=weakHomes.lock();
                    if (!lease) {output.error("居所表单暂不可用。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if (lease->owner) lease->owner->openWorldHomes(origin,output);
                    else output.error("居所表单暂不可用。");
                });
            auto& homeOrder=ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any);
            homeOrder.overload().text("home-order")
                .execute([weakHomes](CommandOrigin const& origin,CommandOutput& output) {
                    const auto lease=weakHomes.lock();
                    if (!lease) {output.error("原单暂不可查询。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if (lease->owner) lease->owner->homeOrderCommand(origin,output,{});
                    else output.error("原单暂不可查询。");
                });
            homeOrder.overload<NativeParams>().text("home-order").required("request")
                .execute([weakHomes](CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
                    const auto lease=weakHomes.lock();
                    if (!lease) {output.error("原单暂不可查询。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if (lease->owner) lease->owner->homeOrderCommand(origin,output,params.request.mText);
                    else output.error("原单暂不可查询。");
                });
            homeOrder.overload().text("death-return")
                .execute([weakHomes](CommandOrigin const& origin,CommandOutput& output) {
                    const auto lease=weakHomes.lock();
                    if (!lease) {output.error("重返故地暂不可用。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if (lease->owner) lease->owner->openDeathReturn(origin,output);
                    else output.error("重返故地暂不可用。");
                });
            homeOrder.overload().text("death-order")
                .execute([weakHomes](CommandOrigin const& origin,CommandOutput& output) {
                    const auto lease=weakHomes.lock();
                    if (!lease) {output.error("重返故地原单暂不可查询。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if (lease->owner) lease->owner->deathOrderCommand(origin,output,{});
                    else output.error("重返故地原单暂不可查询。");
                });
            homeOrder.overload<NativeParams>().text("death-order").required("request")
                .execute([weakHomes](CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
                    const auto lease=weakHomes.lock();
                    if (!lease) {output.error("重返故地原单暂不可查询。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if (lease->owner) lease->owner->deathOrderCommand(origin,output,params.request.mText);
                    else output.error("重返故地原单暂不可查询。");
                });
            homeOrder.overload().text("land-expand")
                .execute([weakHomes](CommandOrigin const& origin,CommandOutput& output) {
                    const auto lease=weakHomes.lock();
                    if (!lease) {output.error("宅地扩建暂不可用。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if (lease->owner) lease->owner->openLandExpand(origin,output);
                    else output.error("宅地扩建暂不可用。");
                });
            homeOrder.overload().text("land-expansion-order")
                .execute([weakHomes](CommandOrigin const& origin,CommandOutput& output) {
                    const auto lease=weakHomes.lock();
                    if (!lease) {output.error("宅地扩建原单暂不可查询。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if (lease->owner) lease->owner->landExpansionOrderCommand(origin,output,{});
                    else output.error("宅地扩建原单暂不可查询。");
                });
            homeOrder.overload<NativeParams>().text("land-expansion-order").required("request")
                .execute([weakHomes](CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
                    const auto lease=weakHomes.lock();
                    if (!lease) {output.error("宅地扩建原单暂不可查询。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if (lease->owner) lease->owner->landExpansionOrderCommand(origin,output,params.request.mText);
                    else output.error("宅地扩建原单暂不可查询。");
                });
            homeOrder.overload().text("roam")
                .execute([weakHomes](CommandOrigin const& origin,CommandOutput& output) {
                    const auto lease=weakHomes.lock();
                    if (!lease) {output.error("游历江湖暂不可用。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if (lease->owner) lease->owner->openRoam(origin,output);
                    else output.error("游历江湖暂不可用。");
                });
            homeOrder.overload().text("roam-order")
                .execute([weakHomes](CommandOrigin const& origin,CommandOutput& output) {
                    const auto lease=weakHomes.lock();
                    if (!lease) {output.error("游历江湖原单暂不可查询。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if (lease->owner) lease->owner->roamOrderCommand(origin,output,{});
                    else output.error("游历江湖原单暂不可查询。");
                });
            homeOrder.overload<NativeParams>().text("roam-order").required("request")
                .execute([weakHomes](CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
                    const auto lease=weakHomes.lock();
                    if (!lease) {output.error("游历江湖原单暂不可查询。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if (lease->owner) lease->owner->roamOrderCommand(origin,output,params.request.mText);
                    else output.error("游历江湖原单暂不可查询。");
                });
            homeOrder.overload<NativeParams>().text("remote-landmark").required("request")
                .execute([weakHomes](CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
                    const auto lease=weakHomes.lock();
                    if (!lease) {output.error("远方地标暂不可用。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if (lease->owner) lease->owner->remoteLandmarkCommand(origin,output,params.request.mText);
                    else output.error("远方地标暂不可用。");
                });
            homeOrder.overload().text("pair-order")
                .execute([weakHomes](CommandOrigin const& origin,CommandOutput& output) {
                    const auto lease=weakHomes.lock();
                    if (!lease) {output.error("邀约同行原单暂不可查询。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if (lease->owner) lease->owner->pairOrderCommand(origin,output,{});
                    else output.error("邀约同行原单暂不可查询。");
                });
            homeOrder.overload<NativeParams>().text("pair-order").required("request")
                .execute([weakHomes](CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
                    const auto lease=weakHomes.lock();
                    if (!lease) {output.error("邀约同行原单暂不可查询。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if (lease->owner) lease->owner->pairOrderCommand(origin,output,params.request.mText);
                    else output.error("邀约同行原单暂不可查询。");
                });
            const std::weak_ptr<PanelAccess> weakTicket=panelAccess;
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload().text("event-pass").execute([weakTicket](CommandOrigin const& origin,CommandOutput& output){
                    auto h=weakTicket.lock();if(!h)return;const std::lock_guard lock(h->mutex);
                    if(!h->owner||!h->owner->host.onBoundThread()||origin.getOriginType()!=CommandOriginType::Player){
                        output.error("请从本人游戏客户端打开。");return;
                    }
                    auto* entity=origin.getEntity();if(!entity||!entity->isPlayer()){output.error("需要真实玩家。");return;}
                    auto& player=*static_cast<Player*>(entity);
                    if(!(origin.getSourceId()==player.getNetworkIdentifier())||origin.getSourceSubId()!=player.getClientSubId()||
                       !h->owner->showEventPass(player)){output.error("请登录并确认 Content 已启用。");return;}
                    output.success("已请求打开本人活动报名。");
                });
            const std::weak_ptr<PanelAccess> weakEditor=panelAccess;
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload().text("content-editor")
                .execute([weakEditor](CommandOrigin const& origin,CommandOutput& output) {
                    auto lease=weakEditor.lock();
                    if(!lease){output.error("公告编审台暂不可用。");return;}
                    std::lock_guard lock(lease->mutex);
                    if(lease->owner) lease->owner->openContentEditor(origin,output);
                    else output.error("公告编审台暂不可用。");
                });
            const std::weak_ptr<PanelAccess> weakInbox=panelAccess;
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload().text("commerce")
                .execute([weakInbox](CommandOrigin const& origin,CommandOutput& output) {
                    auto lease=weakInbox.lock();
                    if(!lease){output.error("个人商贸记录暂不可用。");return;}
                    // The initial page may synchronously query Core from this callback.
                    std::lock_guard lock(lease->mutex);
                    if(lease->owner)lease->owner->openCommerceInbox(origin,output);
                    else output.error("个人商贸记录暂不可用。");
                });
            const std::weak_ptr<PanelAccess> weakMarket=panelAccess;
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload().text("market")
                .execute([weakMarket](CommandOrigin const& origin,CommandOutput& output) {
                    const auto lease=weakMarket.lock();
                    if(!lease){output.error("江湖集市暂不可用。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if(lease->owner)lease->owner->openCommerceMarket(origin,output);
                    else output.error("江湖集市暂不可用。");
                });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload().text("stalls")
                .execute([weakMarket](CommandOrigin const& origin,CommandOutput& output) {
                    const auto lease=weakMarket.lock();
                    if(!lease){output.error("大侠商铺暂不可用。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if(lease->owner)lease->owner->openCommerceMarket(origin,output,true);
                    else output.error("大侠商铺暂不可用。");
                });
            const std::weak_ptr<PanelAccess> weakAcquisition=panelAccess;
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload<NativeParams>().text("acquisition").required("request")
                .execute([weakAcquisition](CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
                    const auto lease=weakAcquisition.lock();
                    if(!lease){output.error("隔离收购不可用。");return;}
                    const std::lock_guard lock(lease->mutex);
                    if(lease->owner)lease->owner->acquisitionPayout(origin,output,params.request.mText);
                    else output.error("隔离收购不可用。");
                });
            const std::weak_ptr<PanelAccess> weakAudit=panelAccess;
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload().text("commerce-audit")
                .execute([weakAudit](CommandOrigin const& origin,CommandOutput& output) {
                    auto lease=weakAudit.lock();
                    if(!lease){output.error("交割审核台暂不可用。");return;}
                    std::lock_guard lock(lease->mutex);
                    if(lease->owner)lease->owner->openCommerceAudit(origin,output);
                    else output.error("交割审核台暂不可用。");
                });
            const std::weak_ptr<PanelAccess> weakEncounter=panelAccess;
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload().text("encounter-spawn")
                .execute([weakEncounter](CommandOrigin const& origin,CommandOutput& output) {
                    if(origin.getOriginType()!=CommandOriginType::DedicatedServer||origin.getEntity()) {
                        output.error("隔离首领演练仅允许专用服务器控制台。");return;
                    }
                    const auto lease=weakEncounter.lock();
                    if(!lease){output.error("隔离首领演练不可用。");return;}
                    std::lock_guard lock(lease->mutex);
                    auto* self=lease->owner;
                    try {
                        if(self&&self->active&&self->encountersValidation.requestConsoleSpawn())
                            output.success("隔离演练已提交模板和一次性生成权限核验。尚未生成，请查看后续服务端日志。");
                        else output.error("未满足隔离存档、模板服务、场地标记或单次操作要求。");
                    } catch(...) {output.error("隔离首领演练未能开始。");}
                });
            const auto consoleAudit=[weakEncounter](bool halt,CommandOrigin const& origin,CommandOutput& output,
                                                  const NativeParams& params) {
                if(origin.getOriginType()!=CommandOriginType::DedicatedServer||origin.getEntity()) {
                    output.error("首领演练审查仅允许专用服务器控制台。");return;
                }
                const auto lease=weakEncounter.lock();
                if(!lease){output.error("首领演练审查暂不可用。");return;}
                std::lock_guard lock(lease->mutex);
                auto* self=lease->owner;
                if(!self||!self->active){output.error("首领演练审查暂不可用。");return;}
                try {
                    if(halt) {
                        if(self->encountersValidation.requestConsoleHalt(params.request.mText))
                            output.success("已请求停止同一回合监测，等待持久结果；不会修改实体。");
                        else output.error("没有匹配的当前已核验、仍可停止的真实回合。");
                    } else {
                        const auto audit=self->encountersValidation.consoleAudit(params.request.mText);
                        if(audit.empty())output.error("首领演练记录暂不可核验。");
                        else output.success(audit);
                    }
                } catch(...) {output.error("首领演练请求无效或当前不可用。");}
            };
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload<NativeParams>().text("encounter-audit").required("request")
                .execute([consoleAudit](CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
                    consoleAudit(false,origin,output,params);
                });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload<NativeParams>().text("encounter-halt").required("request")
                .execute([consoleAudit](CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
                    consoleAudit(true,origin,output,params);
                });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload<NativeParams>().text("encounter-recover").required("request")
                .execute([weakEncounter](CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
                    if(origin.getOriginType()!=CommandOriginType::DedicatedServer||origin.getEntity()) {
                        output.error("封存失联的隔离回合仅允许专用服务器控制台。");return;
                    }
                    const auto lease=weakEncounter.lock();
                    if(!lease){output.error("隔离回合封存暂不可用。");return;}
                    std::lock_guard lock(lease->mutex);
                    auto* self=lease->owner;
                    try {
                        if(self&&self->active&&self->encountersValidation.requestConsoleRecovery(params.request.mText))
                            output.success("原回合封存已排队。请用 encounter-audit 核验持久结果；不改动实体，不发奖。");
                        else output.error("仅可封存同一隔离存档、已无监测的原回合：encounter-recover <回合键> confirm。");
                    } catch(...) {output.error("原回合封存请求无效或当前不可用。");}
                });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload<NativeParams>().text("encounter-sync-commission").required("request")
                .execute([weakEncounter](CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
                    if(origin.getOriginType()!=CommandOriginType::DedicatedServer||origin.getEntity()) {
                        output.error("隔离委托移交仅允许专用服务器控制台。");return;
                    }
                    const auto lease=weakEncounter.lock();
                    if(!lease){output.error("隔离委托移交暂不可用。");return;}
                    std::lock_guard lock(lease->mutex);
                    auto* self=lease->owner;
                    try {
                        if(self&&self->active&&self->encountersValidation.syncConsoleCommission(params.request.mText)==EC_OK)
                            output.success("原击败事实已由 Life 接收或去重；未发放任何奖励。");
                        else output.error("未确认任何移交。仅可提交当前隔离存档原回合已保留的确切委托凭据。");
                    } catch(...) {output.error("隔离委托移交暂不可用。");}
                });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload<NativeParams>().text("encounter-payout").required("request")
                .execute([weakEncounter](CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
                    if(origin.getOriginType()!=CommandOriginType::Player||!origin.getEntity()||!origin.getEntity()->isPlayer()) {
                        output.error("首领奖励仅限本人已认证的游戏会话。");return;
                    }
                    const std::string_view args=params.request.mText;
                    if(args.size()!=40||(!args.starts_with("confirm ")&&!args.starts_with("recover "))) {
                        output.error("使用 /ecore encounter-payout confirm <本人记录号>，或 recover <本人记录号> 只查原账。");return;
                    }
                    const auto lease=weakEncounter.lock();
                    if(!lease){output.error("原单结算暂不可用。");return;}
                    std::lock_guard lock(lease->mutex);
                    auto* self=lease->owner;
                    try {
                        if(!self||!self->active||!self->host.onBoundThread()) {
                            output.error("原单结算暂不可用。");return;
                        }
                        auto& player=*static_cast<Player*>(origin.getEntity());
                        if(!(origin.getSourceId()==player.getNetworkIdentifier())||origin.getSourceSubId()!=player.getClientSubId()) {
                            output.error("请从本人客户端核验或确认领取首领奖励。");return;
                        }
                        auto identity=authenticated(player);
                        const auto session=self->liveSession(player);
                        const auto* core=self->ingress();
                        if(!identity||!session||!core||!core->instance_epoch||!player.isPlayerInitialized()||player.isLoading()) {
                            output.error("请以原申请人重新连接游戏；未发起新入账。");return;
                        }
                        identity->bindName();
                        using State=EncountersValidation::PayoutState;
                        const auto result=self->encountersValidation.receiveReward(player,identity->value,
                            {session->id,session->generation},core->bridge_nonce,args.substr(8),args.starts_with("confirm "));
                        if(result.state==State::Posted) {
                            const auto fraction=std::to_string(result.coinMinor%100);
                            output.success("Core 原账已核验：银两 "+std::to_string(result.coinMinor/100)+"."+
                                (fraction.size()==1?"0":"")+fraction+" 两；声望 "+std::to_string(result.reputation)+
                                "。不会重复入账；本命令不交付物品。");
                        } else if(result.state==State::Pending)
                            output.error("原单结果仍待核验，不会重发；只用 recover 核对 Core 原账。");
                        else output.error("未发起新入账。请确认是当前隔离存档、本人获准的原准备单，且 Core 专用政策已启用。");
                    } catch(...) {output.error("未能确认原账；请只用 recover 核对。");}
                });
            ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
                "ecore","永恒世界核心：身份与权限诊断",CommandPermissionLevel::Any)
                .overload<NativeParams>().text("encounter-item").required("request")
                .execute([weakEncounter](CommandOrigin const& origin,CommandOutput& output,const NativeParams& params) {
                    if(origin.getOriginType()!=CommandOriginType::Player||!origin.getEntity()||!origin.getEntity()->isPlayer()) {
                        output.error("首领物品只接受本人直接游戏请求。");return;
                    }
                    const std::string_view args=params.request.mText;
                    if(args.size()!=40||(!args.starts_with("confirm ")&&!args.starts_with("recover "))) {
                        output.error("使用 /ecore encounter-item confirm <本人记录号>，或 recover <本人记录号> 核对原包裹。");return;
                    }
                    const auto lease=weakEncounter.lock();
                    if(!lease){output.error("物品原单暂不可用。");return;}
                    std::lock_guard lock(lease->mutex);
                    auto* self=lease->owner;
                    try {
                        if(!self||!self->active||!self->host.onBoundThread()){
                            output.error("物品原单暂不可用。");return;
                        }
                        auto& p=*static_cast<Player*>(origin.getEntity());
                        if(!(origin.getSourceId()==p.getNetworkIdentifier())||origin.getSourceSubId()!=p.getClientSubId()){
                            output.error("请在本人客户端操作。");return;
                        }
                        auto identity=authenticated(p);
                        const auto session=self->liveSession(p);
                        const auto* core=self->ingress();
                        if(!identity||!session||!core||!core->instance_epoch||!p.isPlayerInitialized()||p.isLoading()){
                            output.error("请以原申请人重新连接游戏。");return;
                        }
                        identity->bindName();
                        using State=EncountersValidation::PayoutState;
                        const auto r=self->encountersValidation.receiveRewardItem(p,identity->value,
                            {session->id,session->generation},core->bridge_nonce,args.substr(8),args.starts_with("confirm "));
                        if(r.state==State::Posted)
                            output.success(r.walletVerified?"Core 原账与原包裹存盘回执均已核验。":"原物品包裹已核验存盘，不会重复发放。");
                        else if(r.state==State::Pending)
                            output.error(r.walletVerified?"Core 原账已核验；原物品仍待查证，不重发、不回滚钱包。":
                                                          "原单仍待查证；只核对原始回执，不重发或退款。");
                        else output.error("未确认新交付。请核对本人已批准原单、隔离政策及普通背包空位。");
                    } catch(...) {output.error("未核验原包裹；请用 recover 核对。");}
                });
            registered = true;
        }
        sessions.clear();
        fenghuaCadence.reset();fenghuaCursor=0;fenghuaTickLevel=nullptr;fenghuaTickEpoch=0;
        if (auto level = ll::service::getLevel()) level->forEachPlayer([this](Player& player) { join(player); return true; });
        if (!worldValidation.enable(modDirectory)) {
            active=false;
            return false;
        }
        if (!encountersValidation.enable(modDirectory)) {
            worldValidation.disable();
            active=false;
            return false;
        }
        commissionHooks.enable(modDirectory);
        orbXp.enable(modDirectory);
        friendPresence.enable();
        personalHud.start();
        loginPoem.start();
        return true;
    }
};
LLAdapter::LLAdapter(eternal::host::Host& h, eternal::host::LogSink log, std::filesystem::path modDirectory)
    : impl_(std::make_unique<Impl>(h,std::move(log),std::move(modDirectory))) {}
LLAdapter::~LLAdapter() { impl_->invalidatePanels(); }
bool LLAdapter::enable() { return impl_->enable(); }
void LLAdapter::disable() noexcept {
    impl_->loginPoem.stop();
    impl_->personalHud.revoke();
    impl_->friendPresence.revoke();
    impl_->encountersValidation.disable();
    impl_->orbXp.disable();
    impl_->commissionHooks.disable();
    impl_->worldValidation.disable();
    impl_->active = false;
}
}
