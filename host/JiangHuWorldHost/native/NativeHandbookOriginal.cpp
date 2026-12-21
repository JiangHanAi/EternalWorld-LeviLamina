#include "NativeHandbookOriginal.hpp"
#include "ll/api/service/Bedrock.h"
#include "mc/deps/core/file/PathBuffer.h"
#include "mc/world/level/Level.h"
#include "mc/world/level/storage/LevelStorage.h"
#include "mc/deps/nbt/ByteTag.h"
#include "mc/deps/nbt/CompoundTag.h"
#include "mc/deps/nbt/StringTag.h"
#include "mc/world/actor/player/Player.h"
#include "mc/world/actor/player/Inventory.h"
#include "mc/world/item/ItemLockHelper.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/item/SaveContext.h"
#include <Windows.h>
#include <bcrypt.h>
#include <nlohmann/json.hpp>
#include <array>
#include <charconv>
#include <chrono>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>

#pragma comment(lib,"bcrypt.lib")

namespace eternal::adapter {
namespace {
namespace fs=std::filesystem;
struct Profile {
    const char* sealTag;
    const char* item;
    const char* display;
    const char* binding;
    const char* directory;
    const char* archives;
    const char* reviewMode;
};
constexpr auto lockTag="minecraft:item_lock";
constexpr Profile handbookProfile{"EternalWorldHandbookOriginal","minecraft:compass","江湖手册","claim",
    "life","handbook-originals","owner-reviewed-isolated-original"};
constexpr Profile clockItem{"EternalWorldManagementClockOriginal","minecraft:clock","管理时钟","approval",
    "management","clock-originals","owner-reviewed-isolated-management-clock"};
constexpr auto maxEvidence=4096;
bool nonzeroHex(std::string_view value,std::size_t bytes) {
    return value.size()==bytes&&value.find_first_not_of("0123456789abcdef")==value.npos&&
        value.find_first_not_of('0')!=value.npos;
}
bool same(EcId128 a,EcId128 b){return a.low==b.low&&a.high==b.high;}
std::string key(EcId128 id) {
    static constexpr char hex[]="0123456789abcdef";
    std::string out(32,'0');
    for(unsigned i=0;i<16;++i){
        out[i]=hex[(id.high>>((15-i)*4))&15];
        out[16+i]=hex[(id.low>>((15-i)*4))&15];
    }
    return out;
}
std::optional<EcId128> parse(std::string_view value) {
    if(!nonzeroHex(value,32))return {};
    EcId128 out{};
    const auto* p=value.data();
    const auto a=std::from_chars(p,p+16,out.high,16);
    const auto b=std::from_chars(p+16,p+32,out.low,16);
    if(a.ec!=std::errc{}||b.ec!=std::errc{}||a.ptr!=p+16||b.ptr!=p+32)return {};
    return out;
}
std::optional<std::string> evidence(const fs::path& path) {
    if(fs::symlink_status(path).type()!=fs::file_type::regular)return {};
    std::ifstream input(path,std::ios::binary);
    if(!input)return {};
    std::array<char,maxEvidence+1> bytes{};
    input.read(bytes.data(),static_cast<std::streamsize>(bytes.size()));
    if(input.bad()||!input.eof()||input.gcount()<1||input.gcount()>maxEvidence)return {};
    return std::string(bytes.data(),static_cast<std::size_t>(input.gcount()));
}
std::string digest(const std::string& bytes) {
    BCRYPT_ALG_HANDLE algorithm{};
    if(BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)<0)return {};
    std::array<unsigned char,32> hash{};
    const auto result=BCryptHash(algorithm,nullptr,0,
        reinterpret_cast<PUCHAR>(const_cast<char*>(bytes.data())),static_cast<ULONG>(bytes.size()),
        hash.data(),static_cast<ULONG>(hash.size()));
    BCryptCloseAlgorithmProvider(algorithm,0);
    if(result<0)return {};
    constexpr char hex[]="0123456789abcdef";
    std::string out(64,'0');
    for(std::size_t i=0;i<hash.size();++i){out[2*i]=hex[hash[i]>>4];out[2*i+1]=hex[hash[i]&15];}
    return out;
}
const Tag* field(const CompoundTag& data,std::string_view name,Tag::Type type) {
    const auto* value=data.get(name);
    return value&&value->getId()==type?value:nullptr;
}
std::string_view string(const CompoundTag& data,std::string_view name) {
    if(const auto* tag=field(data,name,Tag::Type::String))return tag->as<StringTag>();
    return {};
}
struct Seal { EcId128 player{},world{},claim{},serial{}; };
std::optional<Seal> parseStack(const ItemStack& stack,const Profile& profile) {
    if(stack.isNull()||stack.getTypeName()!=profile.item||stack.getAuxValue()!=0||stack.mCount!=1||
       !stack.mUserData)return {};
    const auto& data=*stack.mUserData;
    const auto* seal=field(data,profile.sealTag,Tag::Type::Compound);
    const auto* lock=field(data,lockTag,Tag::Type::Byte);
    // Do not guess which persisted key implements the engine's death flag.
    // Permit a single bounded native byte flag besides the typed lock and
    // attested seal, then require the engine itself (not a gamerule) says true.
    if(!seal||!lock||lock->as<ByteTag>().data!=static_cast<unsigned char>(ItemLockMode::LockInInventory)||
       data.size()<3||data.size()>4)return {};
    unsigned nativeFlags=0;
    for(const auto& entry:data.mTags) {
        const auto& name=entry.first;
        if(name==profile.sealTag||name==lockTag)continue;
        if(name=="display"){
            const auto* display=field(data,name,Tag::Type::Compound);
            if(!display)return {};
            const auto& fields=display->as<CompoundTag>();
            if(fields.size()!=1||string(fields,"Name")!=profile.display)return {};
        }else {
            if(name.empty()||name.size()>64||!field(data,name,Tag::Type::Byte))return {};
            ++nativeFlags;
        }
    }
    if(nativeFlags!=1||ItemLockHelper::getItemLockMode(stack)!=ItemLockMode::LockInInventory||
       !ItemLockHelper::shouldKeepOnDeath(stack))return {};
    const auto& fields=seal->as<CompoundTag>();
    if(fields.size()!=5||string(fields,"edition")!="1")return {};
    const auto who=parse(string(fields,"player")),world=parse(string(fields,"world")),
        claim=parse(string(fields,profile.binding)),serial=parse(string(fields,"serial"));
    if(!who||!world||!claim||!serial)return {};
    return Seal{*who,*world,*claim,*serial};
}
bool matches(const Seal& a,const Seal& b) {
    return same(a.player,b.player)&&same(a.world,b.world)&&same(a.claim,b.claim)&&same(a.serial,b.serial);
}
std::string snapshot(const ItemStack& stack) {
    const auto saved=stack.save(SaveContext{SaveContext::SaveUseCase::SaveToDisk});
    if(!saved)return {};
    auto bytes=saved->toBinaryNbt();
    if(bytes.empty()||bytes.size()>maxEvidence)return {};
    return bytes;
}
std::string reviewed(const fs::path& mod,const Seal& seal,const std::string& live,const Profile& profile) {
    const auto parent=mod/"config"/profile.directory/profile.archives;
    const auto archive=parent/key(seal.player);
    if(fs::symlink_status(parent).type()!=fs::file_type::directory||
       fs::symlink_status(archive).type()!=fs::file_type::directory)return {};
    const auto config=evidence(archive/"approval.json");
    if(!config)return {};
    bool repeated{},nested{};
    std::array<std::string,10> names{};
    std::size_t count=0;
    const auto proof=nlohmann::json::parse(*config,[&](int depth,nlohmann::json::parse_event_t event,nlohmann::json& v){
        if(depth>1||event==nlohmann::json::parse_event_t::array_start||
           (event==nlohmann::json::parse_event_t::object_start&&depth!=0))nested=true;
        if(event==nlohmann::json::parse_event_t::key){
            if(count>=names.size()){repeated=true;return true;}
            const auto name=v.get<std::string>();
            for(std::size_t i=0;i<count;++i)if(names[i]==name)repeated=true;
            names[count++]=name;
        }
        return true;
    });
    if(nested||repeated||!proof.is_object()||proof.size()!=10||proof.at("mode")!=profile.reviewMode||
       proof.at("world")!=key(seal.world)||proof.at("player")!=key(seal.player)||proof.at(profile.binding)!=key(seal.claim)||
       proof.at("serial")!=key(seal.serial))return {};
    const auto issueHash=proof.at("issue_trace_sha256").get<std::string>();
    const auto reloadHash=proof.at("reload_trace_sha256").get<std::string>();
    const auto savedHash=proof.at("stack_sha256").get<std::string>();
    if(!nonzeroHex(issueHash,64)||!nonzeroHex(reloadHash,64)||!nonzeroHex(savedHash,64)||issueHash==reloadHash)return {};
    const auto timestamp=[&](const char* fieldName){
        const auto& token=proof.at(fieldName);
        if(!token.is_number_integer()||(token.is_number_unsigned()&&token.get<std::uint64_t>()>253402271999999ULL))
            return std::int64_t{0};
        return token.get<std::int64_t>();
    };
    const auto issued=timestamp("issued_at_unix_ms"),reloaded=timestamp("reloaded_at_unix_ms");
    const auto now=std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    if(issued<=0||reloaded<=issued||reloaded>now)return {};
    // These are two operator-obtained real SaveToDisk exports and their
    // independent evidence files, not configuration-only assertions.
    const auto source=evidence(archive/"issue.nbt"),reloadedStack=evidence(archive/"reload.nbt");
    const auto issue=evidence(archive/"issue.trace"),reload=evidence(archive/"reload.trace");
    if(!source||!reloadedStack||!issue||!reload||*source!=live||*reloadedStack!=live||
       digest(live)!=savedHash||digest(*issue)!=issueHash||digest(*reload)!=reloadHash)return {};
    return digest(*config);
}

bool hasSealFor(const ItemStack& stack,const Profile& profile) noexcept {
    try{return !stack.isNull()&&stack.mUserData&&stack.mUserData->contains(profile.sealTag);}
    catch(...){return false;}
}
bool hasSerial(const ItemStack& stack,const Profile& profile,std::string_view serial) {
    if(!hasSealFor(stack,profile))return false;
    const auto* raw=field(*stack.mUserData,profile.sealTag,Tag::Type::Compound);
    return raw&&string(raw->as<CompoundTag>(),"serial")==serial;
}
std::optional<native_management_clock::Original> readFor(const fs::path& mod,Player& player,
        EcPlayerId owner,EcId128 world,const ItemStack* gesture,const Profile& profile) {
    const auto& inventory=player.getInventory();
    const auto slot=player.getSelectedItemSlot(),size=inventory.getContainerSize();
    if(size!=36||slot<0||slot>8)return {};
    const auto& current=inventory.getItem(slot);
    const auto selected=parseStack(current,profile);
    if(!selected||!same(selected->world,world)||!same(selected->player,owner))return {};
    const auto nativeSelected=parseStack(player.getSelectedItem(),profile);
    if(!nativeSelected||!matches(*nativeSelected,*selected))return {};
    const auto bytes=snapshot(current);
    if(bytes.empty()||snapshot(player.getSelectedItem())!=bytes)return {};
    if(gesture) {
        const auto item=parseStack(*gesture,profile);
        if(!item||!matches(*item,*selected)||snapshot(*gesture)!=bytes)return {};
    }
    const auto serial=key(selected->serial);
    for(int i=0;i<size;++i)
        if(i!=slot&&hasSerial(inventory.getItem(i),profile,serial))return {};
    if(&profile==&clockItem){
        // Check the bound player and both live views of the item. 26.60
        // exposes only the item overload of shouldKeepOnDeath.
        if(player.isSimulated()||player.isLoading()||!player.isPlayerInitialized()||
           !player.isInWorld()||!player.isAlive()||player.isDead()||
           hasSerial(player.getOffhandSlot(),profile,serial)||
           !ItemLockHelper::shouldKeepOnDeath(player.getSelectedItem()))return {};
    }
    auto proof=reviewed(mod,*selected,bytes,profile);
    if(proof.empty())return {};
    return native_management_clock::Original{world,selected->claim,selected->serial,std::move(proof)};
}

std::optional<EcId128> clockWorld(const fs::path& mod,Level& level) {
    const auto live=ll::service::getLevel();
    if(!live||&*live!=&level)return {};
    const auto configDir=mod/"config"/"management";
    if(fs::symlink_status(configDir).type()!=fs::file_type::directory)return {};
    const auto config=evidence(configDir/"clock-native.json");
    if(!config)return {};
    std::array<bool,3> seen{};
    bool bad{};
    const auto node=nlohmann::json::parse(*config,[&](int depth,nlohmann::json::parse_event_t e,nlohmann::json& v){
        if(depth>1||e==nlohmann::json::parse_event_t::array_start||
           (e==nlohmann::json::parse_event_t::object_start&&depth!=0))bad=true;
        if(e==nlohmann::json::parse_event_t::key){
            const auto& name=v.get_ref<const std::string&>();
            const auto field=name=="mode"?0u:name=="storage_path"?1u:name=="world_instance_id"?2u:3u;
            if(field>=seen.size()||seen[field])bad=true;
            else seen[field]=true;
        }
        return true;
    });
    if(bad||!node.is_object()||node.size()!=seen.size()||node.at("mode")!="isolated-test")return {};
    const auto& marker=node.at("world_instance_id").get_ref<const std::string&>();
    const auto id=parse(marker);
    const auto& path=node.at("storage_path").get_ref<const std::string&>();
    if(!id||path.empty()||path.size()>1024||path.find(char{})!=path.npos)return {};
    const auto configured=fs::u8path(path);
    const auto actualPath=level.getLevelStorage().getFullPath().value;
    if(!configured.is_absolute()||actualPath.empty())return {};
    const auto actual=fs::canonical(fs::u8path(actualPath));
    if(!fs::equivalent(configured,actual))return {};
    auto markerFile=evidence(actual/".eternalworld-management-clock-id");
    if(!markerFile)return {};
    if(markerFile->ends_with('\n')){
        markerFile->pop_back();
        if(markerFile->ends_with('\r'))markerFile->pop_back();
    }
    return *markerFile==marker?id:std::nullopt;
}
} // namespace

bool restrictedInventoryItem(const ItemStack& stack) noexcept {
    try {
        if(stack.isNull())return false;
        if(stack.mUserData&&(stack.mUserData->contains(clockItem.sealTag)||
           stack.mUserData->contains(handbookProfile.sealTag)||stack.mUserData->contains(lockTag)))return true;
        return ItemLockHelper::shouldKeepOnDeath(stack);
    }catch(...){return true;}
}

namespace native_handbook {
bool hasSeal(const ItemStack& stack) noexcept { return hasSealFor(stack,handbookProfile); }
std::optional<Original> read(const fs::path& mod,Player& player,EcPlayerId owner,EcId128 world,
                             const ItemStack* gesture) noexcept {
    try {
        const auto result=readFor(mod,player,owner,world,gesture,handbookProfile);
        if(result)return Original{result->world,result->approval,result->serial};
        return {};
    }catch(...){return {};}
}
}

namespace native_management_clock {
bool hasSeal(const ItemStack& stack) noexcept { return hasSealFor(stack,clockItem); }
std::optional<Original> read(const fs::path& mod,Player& player,EcPlayerId owner,
                             const ItemStack* gesture) noexcept {
    try {
        auto& level=player.getLevel();
        const auto world=clockWorld(mod,level);
        if(!world)return {};
        const auto item=readFor(mod,player,owner,*world,gesture,clockItem);
        if(!item||&player.getLevel()!=&level)return {};
        const auto current=clockWorld(mod,level);
        return current&&same(*current,*world)?item:std::nullopt;
    }catch(...){return {};}
}
}
} // namespace eternal::adapter
