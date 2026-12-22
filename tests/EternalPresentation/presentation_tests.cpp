#include "EternalSDK/Module/Module.hpp"
#include "EternalSDK/UI/presentation_abi.h"
#include "../../modules/EternalPresentation/domain/LoginPoemLedger.hpp"
#include "../../host/EternalHost/native/FenghuaCadence.hpp"
#include "../../host/EternalHost/native/PlayerMenuInput.hpp"
#include "../../host/EternalHost/native/NewcomerRoute.hpp"
#include "../../host/EternalHost/native/HubNavigation.hpp"
#include "../../host/EternalHost/native/CompactHudState.hpp"
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <string>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <thread>
#include <vector>

namespace {
using eternal::sdk::view;
using Json = nlohmann::json;
// These expressions also drive the module and read its output. They must
// execute in release builds, regardless of how the CRT defines NDEBUG.
#define REQUIRE(expr) do { if (!(expr)) throw std::runtime_error( \
    std::string("check failed at line ") + std::to_string(__LINE__) + " (" #expr ")"); } while (false)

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
    REQUIRE(read(&reply) == EM_LIMIT_EXCEEDED && reply.required > 1);
    std::vector<char> bytes(reply.required, 'X');
    const auto required = reply.required;
    reply.data = bytes.data();
    reply.capacity = required - 1;
    REQUIRE(read(&reply) == EM_LIMIT_EXCEEDED && reply.required == required && bytes.front() == 'X');
    reply.capacity = required;
    REQUIRE(read(&reply) == EM_OK && reply.required == required && bytes.back() == 0);
    return Json::parse(bytes.data());
}
}

int main() try {
    std::cout << "RUN presentation login poem persistence and replay" << std::endl;
    Scratch scratch;
    const auto db=scratch.path/"poem.sqlite3";
    const std::string actor(32,'a'), other(32,'b');
    {
        eternal::presentation::LoginPoemLedger ledger(db);
        REQUIRE(ledger.surface(actor)==0);
        ledger.setSurface(actor,2);
        REQUIRE(ledger.reserve(actor,10,"one"));
        REQUIRE(!ledger.attempted(actor,10,"wrong"));
        REQUIRE(ledger.attempted(actor,10,"one"));
        REQUIRE(!ledger.attempted(actor,10,"one"));
    }
    {
        eternal::presentation::LoginPoemLedger ledger(db);
        REQUIRE(ledger.surface(actor)==2 && ledger.surface(other)==0);
        REQUIRE(!ledger.reserve(actor,10,"rejoin") && !ledger.reserve(actor,9,"rollback"));
        REQUIRE(ledger.reserve(actor,11,"new"));
        REQUIRE(!ledger.attempted(actor,10,"one"));
        ledger.setSurface(actor,0);
        REQUIRE(ledger.surface(actor)==0);
    }
    std::cout << "PASS presentation login poem persistence and replay" << std::endl;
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

    REQUIRE((EternalModule_GetDescriptor()->flags & EM_MODULE_PLANNED) == 0);
    REQUIRE(EternalModule_Enable() == EM_NOT_READY);
    REQUIRE(EternalModule_Load(&host) == EM_OK);
    mock.reject = true;
    REQUIRE(EternalModule_Enable() == EM_CONFLICT);
    mock.reject = false;
    REQUIRE(EternalModule_Enable() == EM_OK && mock.publications == 1 && mock.api);
    const auto& api = *mock.api;
    auto out = buffer();
    auto t = frame(midnightInJianghu);
    REQUIRE(api.poem(&t, &out) == EM_NOT_FOUND && out.required == 0);
    EmStatus otherThread = EM_INTERNAL_ERROR;
    std::thread wrong([&] { auto o = buffer(); otherThread = api.theme(&o); });
    wrong.join();
    REQUIRE(otherThread == EM_WRONG_THREAD);
    const auto theme = json(api.theme);
    REQUIRE(theme.at("player_clock_menu")==false && theme.at("player_menu_priority").empty());
    REQUIRE(theme.at("handbook").at("buttons").size() == 11);
    REQUIRE(theme.at("handbook").at("title") == "永恒世界");
    REQUIRE(theme.at("handbook").at("buttons").at(0).at("id") == "daily");
    REQUIRE(theme.at("handbook").at("buttons").at(10).at("id") == "settings");
    auto motd = [&](uint64_t ms, uint32_t flags=EP_ANIMATIONS) {
        const auto time = frame(ms, flags);
        return json([&](auto* o) { return api.motd(&time, o); });
    };
    REQUIRE(motd(midnightInJianghu-1).at("day_key") == 0);
    REQUIRE(motd(midnightInJianghu-1).at("title") == "永恒世界｜古风武侠生存");
    REQUIRE(motd(midnightInJianghu).at("day_key") == 1);
    REQUIRE(motd(midnightInJianghu).at("title") == "永恒世界｜长期生存");
    REQUIRE(motd(midnightInJianghu-1).at("variant") != motd(midnightInJianghu).at("variant"));
    REQUIRE(motd(midnightInJianghu).at("subtitle") == motd(midnightInJianghu+5999).at("subtitle"));
    REQUIRE(motd(midnightInJianghu).at("subtitle") != motd(midnightInJianghu+6000).at("subtitle"));
    REQUIRE(motd(midnightInJianghu, 0).at("subtitle") == motd(midnightInJianghu+6000, 0).at("subtitle"));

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
    REQUIRE(player().at("lines").at(1) == "碎银几两：1.05 两");
    person.channel=EP_ACTIONBAR;
    REQUIRE(player().at("lines").empty());
    person.channel=EP_TAB;
    person.player_flags=EP_PLAYER_HUD_ENABLED;
    person.visible_fields=EP_FIELD_TITLE;
    REQUIRE(player().at("surface") == EP_ACTIONBAR && player().at("lines").size() == 1);
    person.channel=EP_NAMEPLATE;
    REQUIRE(player().at("lines").size() == 1 && player().at("lines").at(0) == "[初入江湖] 侠客");
    person.channel=EP_WELCOME;
    person.player_flags=0;
    REQUIRE(player().at("lines").size() == 1);
    person.player_flags=EP_PLAYER_CHECKIN_KNOWN;
    REQUIRE(player().at("lines").size() == 2);
    person.player=view("bad\xC0\xAF");
    REQUIRE(api.player(&person, &out) == EM_INVALID_ARGUMENT);
    person.player=view("§a格式");
    REQUIRE(api.player(&person, &out) == EM_INVALID_ARGUMENT);
    REQUIRE(EternalModule_Disable() == EM_OK && api.theme(&out) == EM_NOT_READY);
    std::cout << "RUN presentation configuration reload and particle budgets" << std::endl;

    scratch.write("presentation.json", R"({"schema_version":1,"revision":1,"revision":2})");
    REQUIRE(EternalModule_Enable() == EM_INVALID_ARGUMENT && api.theme(&out) == EM_NOT_READY);
    scratch.write("presentation.json", R"({"schema_version":1,"revision":1,"player_clock_menu":"yes"})");
    REQUIRE(EternalModule_Enable()==EM_INVALID_ARGUMENT && api.theme(&out)==EM_NOT_READY);
    for(const char* invalid: {R"(["bank","bank"])",R"(["checkin"])",R"(["/give"])",R"([42])"}){
        scratch.write("presentation.json",std::string(R"({"schema_version":1,"revision":4,"player_menu_priority":)")+invalid+"}");
        REQUIRE(EternalModule_Enable()==EM_INVALID_ARGUMENT && api.theme(&out)==EM_NOT_READY);
    }
    scratch.write("presentation.json", R"({
      "schema_version":1,"revision":4,"player_clock_menu":true,"player_menu_priority":["orders","bank"],
      "motd":{"lock_id":"special","variants":[{"id":"special","title":"永恒世界","subtitles":["甲","乙"]}]},
      "particles":{"per_player_max":6,"styles":{"breeze":{"effect":"minecraft:example","tier_counts":[1,1,2,2,3]}}}
    })");
    scratch.write("poems.json", R"({"schema_version":1,"revision":5,"poems":[
      {"id":"b","line":"乙","author":"测试","title":"乙","tags":[]},
      {"id":"a","line":"甲","author":"测试","title":"甲","tags":[]}
    ]})");
    REQUIRE(EternalModule_Enable() == EM_OK && mock.publications == 2);
    REQUIRE(motd(midnightInJianghu).at("locked") == true);
    REQUIRE(motd(midnightInJianghu).at("subtitle") == motd(midnightInJianghu+day+6000).at("subtitle"));
    const auto configured=json(api.theme);
    REQUIRE(configured.at("player_clock_menu")==true);
    const auto keys=configured.at("player_menu_priority").get<std::vector<std::string>>();
    const auto order=eternal::ui::player_menu::prioritize(keys);
    using namespace eternal::ui::player_menu;
    REQUIRE(order && entries[order->at(0)].route==Route::Checkin &&
            entries[order->at(1)].route==Route::Orders && entries[order->at(2)].route==Route::Bank &&
            entries[order->at(3)].route==Route::Archive);
    auto sorted=*order;std::sort(sorted.begin(),sorted.end());REQUIRE(sorted==defaultOrder());
    auto poem = [&](uint64_t ms) {
        const auto time = frame(ms);
        return json([&](auto* o) { return api.poem(&time, o); });
    };
    REQUIRE(poem(midnightInJianghu-1).at("id") == "a");
    REQUIRE(poem(midnightInJianghu).at("id") == "b");
    REQUIRE(poem(midnightInJianghu+day-1).at("id") == "b");
    REQUIRE(poem(midnightInJianghu+day).at("id") == "a");
    EpNotice notice{sizeof(EpNotice), EM_STRUCT_VERSION, t, view("返回主城"), EP_NOTICE_CENTER, 0};
    const auto prompt = json([&](auto* o) { return api.notice(&notice, o); });
    REQUIRE(prompt.at("style").at("palette").size() > 1 && prompt.at("text") == "返回主城");
    notice.text=view("第一行\n第二行");
    REQUIRE(api.notice(&notice, &out) == EM_INVALID_ARGUMENT);
    notice.channel=EP_NOTICE_CHAT;
    REQUIRE(json([&](auto* o) { return api.notice(&notice, o); }).at("text") == "第一行\n第二行");

    EpParticleView particle{sizeof(EpParticleView), EM_STRUCT_VERSION, t, view("breeze"), 5, 1600,
        EP_PARTICLE_ON | EP_PARTICLE_VISIBLE, 2};
    auto count = [&] { return json([&](auto* o) { return api.particles(&particle, o); }).at("count"); };
    REQUIRE(count() == 2);
    particle.tps_times_100=1599;
    REQUIRE(count() == 0);
    particle.tps_times_100=2000;
    particle.flags |= EP_PARTICLE_OCCLUDED;
    REQUIRE(count() == 0);
    particle.flags &= ~EP_PARTICLE_OCCLUDED;
    particle.time.flags=0;
    REQUIRE(count() == 0);
    REQUIRE(EternalModule_Disable() == EM_OK);
    REQUIRE(EternalModule_Unload() == EM_OK);
    REQUIRE(api.theme(&out) == EM_NOT_READY && out.required == 0);
    using namespace std::chrono_literals;
    using eternal::adapter::fenghua::Cadence;
    using eternal::adapter::fenghua::Clock;
    const auto start=Clock::time_point{};
    Cadence cadence;
    const auto sample=[&](auto interval) {
        cadence.reset();
        for(int i=0;i<20;++i)REQUIRE(!cadence.observe(start+i*interval)&&cadence.budget()==0);
        return cadence.observe(start+20*interval);
    };
    REQUIRE(sample(50ms)&&cadence.budget()==5);
    REQUIRE(!cadence.observe(start+1050ms)&&!cadence.budget());
    REQUIRE(sample(62500us)&&cadence.budget()==1);
    REQUIRE(!cadence.observe(start+1500ms)&&!cadence.budget());
    REQUIRE(!sample(63ms)&&!cadence.budget());
    REQUIRE(sample(58ms)&&cadence.budget()==1);
    REQUIRE(!cadence.observe(start)&&!cadence.budget());
    {
        using namespace eternal::adapter::player_menu;
        REQUIRE(entries.front().route==Route::Checkin && entries.size()==13);
        REQUIRE(entries.back().route==Route::Compact && entries.back().module=="presentation");
        REQUIRE(std::any_of(entries.begin(),entries.end(),
            [](const auto& entry){return entry.route==Route::Orders && entry.module=="commerce";}));
        for (std::size_t i=0;i<entries.size();++i)
            for(std::size_t j=0;j<i;++j) REQUIRE(entries[i].route!=entries[j].route);
        // The same row mapping drives the rendered forms and their guarded callbacks.
        namespace journey=eternal::adapter::newcomer;
        const auto configured=eternal::ui::player_menu::prioritize(std::array{std::string_view{"orders"}});
        REQUIRE(configured.has_value());
        const auto normal=journey::layout(false,*configured);
        REQUIRE(normal.count==entries.size()+2 && normal.at(1)->kind==journey::Slot::Guide);
        REQUIRE(entries[normal.at(0)->index].route==Route::Checkin && entries[normal.at(2)->index].route==Route::Orders);
        const auto route=journey::layout(true,*configured);
        REQUIRE(route.count==6 && !route.at(-1) && !route.at(6));
        journey::Notes notes;
        for(std::size_t i=0;i<journey::steps.size();++i){
            REQUIRE(route.at(i)->kind==journey::Slot::Business && notes.next()==i);
            REQUIRE(entries[route.at(i)->index].route==journey::steps[i]);
            REQUIRE(journey::stepIndex(journey::steps[i])==i);
            notes.opened[i]=true;
        }
        REQUIRE(route.at(4)->kind==journey::Slot::Home && route.at(5)->kind==journey::Slot::Close);
        REQUIRE(notes.next()==4 && !notes.atLandmark && journey::Notes{}.next()==0);
        REQUIRE(plainClock("minecraft:clock",1,0,false));
        REQUIRE(plainClock("minecraft:clock",64,0,false));
        REQUIRE(!plainClock("minecraft:clock",1,0,true)); // sealed, named or otherwise tagged
        REQUIRE(!plainClock("minecraft:clock",0,0,false) && !plainClock("minecraft:clock",1,1,false));
        REQUIRE(!plainClock("minecraft:compass",1,0,false));
        REQUIRE(surface(true,"minecraft:stone") && surface(true,"minecraft:cobblestone"));
        REQUIRE(!surface(false,"minecraft:stone"));
        REQUIRE(!surface(true,"minecraft:chest") && !surface(true,"minecraft:oak_door") && !surface(true,"minecraft:lectern"));
        Gate gate;
        auto t=Gate::Clock::now();
        auto first=gate.open(t);
        REQUIRE(first && !gate.open(t) && !gate.open(t+2s)); // duplicate holds/alias while shown
        REQUIRE(gate.state(t)==Gate::State::Open);
        REQUIRE(gate.close(first) && !gate.close(first) && !gate.open(t+100ms));
        REQUIRE(gate.state(t+100ms)==Gate::State::Cooling);
        REQUIRE(gate.state(t+1s)==Gate::State::Ready);
        auto second=gate.open(t+1s);
        REQUIRE(second && second!=first && !gate.accepts(first,t+2s));
        REQUIRE(!gate.close(first) && !gate.open(t+3s));
        REQUIRE(!gate.accepts(second,t+122s) && gate.open(t+122s)!=0);
        Gate nav;
        auto initial=nav.open(t);
        REQUIRE(!nav.fromChild(initial,t)); // not a presented child
        REQUIRE(nav.close(initial) && !nav.open(t));
        auto returned=nav.fromChild(initial,t);
        REQUIRE(returned && !nav.fromChild(initial,t) && !nav.accepts(initial,t));
        REQUIRE(nav.close(returned) && !nav.fromChild(returned,t+121s));
        using Handler=eternal::adapter::hub_navigation::Endpoint<int(int)>;
        std::function<int(int)> standalone=[](int id){return id+1;};
        Handler direct=standalone;REQUIRE(direct && !direct.back && direct(2)==3);
        direct.back=[](Player&){return true;};
        Handler forwarded=direct; REQUIRE(forwarded && forwarded.back && forwarded(3)==4);
    }
    {
        using namespace eternal::adapter::personal_hud;
        const auto now=HudClock::now();
        REQUIRE(compactCaption({},123,now)=="签到待核对");
        REQUIRE(compactCaption({CheckinSignal::Unrequested,123,now},123,now)=="签到未登记");
        REQUIRE(compactCaption({CheckinSignal::Pending,123,now},123,now+1s)=="签到奖励待结算");
        REQUIRE(compactCaption({CheckinSignal::Settled,123,now},123,now+29s)=="签到已结算");
        REQUIRE(compactCaption({CheckinSignal::Settled,123,now},123,now+30s)=="签到待核对");
        REQUIRE(compactCaption({CheckinSignal::Settled,123,now},124,now+1s)=="签到待核对");
        REQUIRE(compactCaption({CheckinSignal::Settled,123,now},123,now-1s)=="签到待核对");
        REQUIRE(compactCadence>=2400ms);
    }
    std::cout << "Presentation: 5 groups passed\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "FAIL PresentationTests " << e.what() << '\n';
    return 1;
}
