#include "EternalSDK/Module/Module.hpp"
#include "EternalSDK/UI/presentation_abi.h"
#include "../../modules/EternalPresentation/domain/LoginPoemLedger.hpp"
#include <iostream>
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <thread>
#include <vector>

namespace {
using eternal::sdk::view;
using Json = nlohmann::json;
struct Scratch {
    std::filesystem::path path;
    Scratch() {
        const auto base = std::filesystem::temp_directory_path();
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        for (int i = 0; i < 100; ++i) {
            path = base / ("eternal-presentation-" + std::to_string(tick) + "-" + std::to_string(i));
            if (std::filesystem::create_directory(path)) return;
        }
        throw std::runtime_error("Unable to create test directory");
    }
    ~Scratch() { std::error_code ec; std::filesystem::remove_all(path, ec); }
    void write(const char* filename, std::string_view contents) const {
        std::ofstream out(path / filename, std::ios::binary);
        out << contents;
        if (!out) throw std::runtime_error("Unable to create test configuration");
    }
};
struct MockHost {
    const EpPresentationApi* api{};
    uint32_t publications{};
    bool reject = false;
};
EmStatus EM_CALL publish(void* instance, const EmServiceOffer* offer) noexcept {
    auto& host = *static_cast<MockHost*>(instance);
    if (host.reject) return EM_CONFLICT;
    if (!offer || offer->struct_size != sizeof(EmServiceOffer) ||
        eternal::sdk::text(offer->id) != EP_SERVICE_ID || offer->api_major != EP_API_MAJOR ||
        offer->table_size != sizeof(EpPresentationApi)) return EM_INVALID_ARGUMENT;
    host.api = static_cast<const EpPresentationApi*>(offer->table);
    ++host.publications;
    return EM_OK;
}
EmStatus EM_CALL log(void*, uint32_t, EmUtf8View) noexcept { return EM_OK; }
constexpr uint64_t midnightInJianghu = 20ull * 60 * 60 * 1000;
constexpr uint64_t day = 24ull * 60 * 60 * 1000;
EpFrame frame(uint64_t t, uint32_t flags = EP_ANIMATIONS) {
    return {sizeof(EpFrame), EM_STRUCT_VERSION, t, flags, 0};
}
EpJsonBuffer buffer() { return {sizeof(EpJsonBuffer), EM_STRUCT_VERSION, nullptr, 0, 0}; }

template <class Read>
Json json(Read read) {
    auto reply = buffer();
    assert(read(&reply) == EM_LIMIT_EXCEEDED && reply.required > 1);
    std::vector<char> bytes(reply.required, 'X');
    const auto required = reply.required;
    reply.data = bytes.data();
    reply.capacity = required - 1;
    assert(read(&reply) == EM_LIMIT_EXCEEDED && reply.required == required && bytes.front() == 'X');
    reply.capacity = required;
    assert(read(&reply) == EM_OK && reply.required == required && bytes.back() == 0);
    return Json::parse(bytes.data());
}
}

int main() {
    Scratch scratch;
    const auto db=scratch.path/"poem.sqlite3";
    const std::string actor(32,'a'), other(32,'b');
    {
        eternal::presentation::LoginPoemLedger ledger(db);
        assert(ledger.surface(actor)==0);
        ledger.setSurface(actor,2);
        assert(ledger.reserve(actor,10,"one"));
        assert(!ledger.attempted(actor,10,"wrong"));
        assert(ledger.attempted(actor,10,"one"));
        assert(!ledger.attempted(actor,10,"one"));
    }
    {
        eternal::presentation::LoginPoemLedger ledger(db);
        assert(ledger.surface(actor)==2 && ledger.surface(other)==0);
        assert(!ledger.reserve(actor,10,"rejoin") && !ledger.reserve(actor,9,"rollback"));
        assert(ledger.reserve(actor,11,"new"));
        assert(!ledger.attempted(actor,10,"one"));
        ledger.setSurface(actor,0);
        assert(ledger.surface(actor)==0);
    }
    std::string path;
    for (const auto c : scratch.path.u8string()) path.push_back(static_cast<char>(c));
    MockHost mock;
    EmHostContext host{};
    host.struct_size=sizeof(host);
    host.struct_version=EM_STRUCT_VERSION;
    host.abi_major=EM_ABI_MAJOR;
    host.abi_minor=EM_ABI_MINOR;
    host.capabilities=EM_HOST_LOGGING | EM_HOST_SERVICES;
    host.instance=&mock;
    host.config_directory=view(path);
    host.log=log;
    host.publish_service=publish;

    assert((EternalModule_GetDescriptor()->flags & EM_MODULE_PLANNED) == 0);
    assert(EternalModule_Enable() == EM_NOT_READY);
    assert(EternalModule_Load(&host) == EM_OK);
    mock.reject = true;
    assert(EternalModule_Enable() == EM_CONFLICT);
    mock.reject = false;
    assert(EternalModule_Enable() == EM_OK && mock.publications == 1 && mock.api);
    const auto& api = *mock.api;
    auto out = buffer();
    auto t = frame(midnightInJianghu);
    assert(api.poem(&t, &out) == EM_NOT_FOUND && out.required == 0);
    std::thread wrong([&] { auto o = buffer(); assert(api.theme(&o) == EM_WRONG_THREAD); });
    wrong.join();
    const auto theme = json(api.theme);
    assert(theme.at("handbook").at("buttons").size() == 11);
    assert(theme.at("handbook").at("buttons").at(0).at("id") == "daily");
    assert(theme.at("handbook").at("buttons").at(10).at("id") == "settings");
    auto motd = [&](uint64_t ms, uint32_t flags=EP_ANIMATIONS) {
        const auto time = frame(ms, flags);
        return json([&](auto* o) { return api.motd(&time, o); });
    };
    assert(motd(midnightInJianghu-1).at("day_key") == 0);
    assert(motd(midnightInJianghu).at("day_key") == 1);
    assert(motd(midnightInJianghu-1).at("variant") != motd(midnightInJianghu).at("variant"));
    assert(motd(midnightInJianghu).at("subtitle") == motd(midnightInJianghu+5999).at("subtitle"));
    assert(motd(midnightInJianghu).at("subtitle") != motd(midnightInJianghu+6000).at("subtitle"));
    assert(motd(midnightInJianghu, 0).at("subtitle") == motd(midnightInJianghu+6000, 0).at("subtitle"));

    EpPlayerView person{};
    person.struct_size=sizeof(person);
    person.struct_version=EM_STRUCT_VERSION;
    person.time=t;
    person.player=view("侠客");
    person.title=view("初入江湖");
    person.balance_minor=105;
    person.experience=2;
    person.reputation=3;
    person.available_fields=EP_FIELD_BALANCE | EP_FIELD_TITLE | EP_FIELD_XP | EP_FIELD_REPUTATION;
    person.channel=EP_HANDBOOK;
    auto player = [&] { return json([&](auto* o) { return api.player(&person, o); }); };
    assert(player().at("lines").at(1) == "碎银几两：1.05 两");
    person.channel=EP_ACTIONBAR;
    assert(player().at("lines").empty());
    person.channel=EP_TAB;
    person.player_flags=EP_PLAYER_HUD_ENABLED;
    person.visible_fields=EP_FIELD_TITLE;
    assert(player().at("surface") == EP_ACTIONBAR && player().at("lines").size() == 1);
    person.channel=EP_NAMEPLATE;
    assert(player().at("lines").size() == 1 && player().at("lines").at(0) == "[初入江湖] 侠客");
    person.channel=EP_WELCOME;
    person.player_flags=0;
    assert(player().at("lines").size() == 1);
    person.player_flags=EP_PLAYER_CHECKIN_KNOWN;
    assert(player().at("lines").size() == 2);
    person.player=view("bad\xC0\xAF");
    assert(api.player(&person, &out) == EM_INVALID_ARGUMENT);
    person.player=view("§a格式");
    assert(api.player(&person, &out) == EM_INVALID_ARGUMENT);
    assert(EternalModule_Disable() == EM_OK && api.theme(&out) == EM_NOT_READY);

    scratch.write("presentation.json", R"({"schema_version":1,"revision":1,"revision":2})");
    assert(EternalModule_Enable() == EM_INVALID_ARGUMENT && api.theme(&out) == EM_NOT_READY);
    scratch.write("presentation.json", R"({
      "schema_version":1,"revision":4,
      "motd":{"lock_id":"special","variants":[{"id":"special","title":"永恒世界","subtitles":["甲","乙"]}]},
      "particles":{"per_player_max":6,"styles":{"breeze":{"effect":"minecraft:example","tier_counts":[1,1,2,2,3]}}}
    })");
    scratch.write("poems.json", R"({"schema_version":1,"revision":5,"poems":[
      {"id":"b","line":"乙","author":"测试","title":"乙","tags":[]},
      {"id":"a","line":"甲","author":"测试","title":"甲","tags":[]}
    ]})");
    assert(EternalModule_Enable() == EM_OK && mock.publications == 2);
    assert(motd(midnightInJianghu).at("locked") == true);
    assert(motd(midnightInJianghu).at("subtitle") == motd(midnightInJianghu+day+6000).at("subtitle"));
    auto poem = [&](uint64_t ms) {
        const auto time = frame(ms);
        return json([&](auto* o) { return api.poem(&time, o); });
    };
    assert(poem(midnightInJianghu-1).at("id") == "a");
    assert(poem(midnightInJianghu).at("id") == "b");
    assert(poem(midnightInJianghu+day-1).at("id") == "b");
    assert(poem(midnightInJianghu+day).at("id") == "a");
    EpNotice notice{sizeof(EpNotice), EM_STRUCT_VERSION, t, view("返回主城"), EP_NOTICE_CENTER, 0};
    const auto prompt = json([&](auto* o) { return api.notice(&notice, o); });
    assert(prompt.at("style").at("palette").size() > 1 && prompt.at("text") == "返回主城");
    notice.text=view("第一行\n第二行");
    assert(api.notice(&notice, &out) == EM_INVALID_ARGUMENT);
    notice.channel=EP_NOTICE_CHAT;
    assert(json([&](auto* o) { return api.notice(&notice, o); }).at("text") == "第一行\n第二行");

    EpParticleView particle{sizeof(EpParticleView), EM_STRUCT_VERSION, t, view("breeze"), 5, 1600,
        EP_PARTICLE_ON | EP_PARTICLE_VISIBLE, 2};
    auto count = [&] { return json([&](auto* o) { return api.particles(&particle, o); }).at("count"); };
    assert(count() == 2);
    particle.tps_times_100=1599;
    assert(count() == 0);
    particle.tps_times_100=2000;
    particle.flags |= EP_PARTICLE_OCCLUDED;
    assert(count() == 0);
    particle.flags &= ~EP_PARTICLE_OCCLUDED;
    particle.time.flags=0;
    assert(count() == 0);
    assert(EternalModule_Disable() == EM_OK);
    assert(EternalModule_Unload() == EM_OK);
    assert(api.theme(&out) == EM_NOT_READY && out.required == 0);
    std::cout << "Presentation: 2 groups passed\n";
}
