#include "Content.hpp"
#include "Schema.hpp"
#include "EternalSDK/Content/commissions_abi.h"
#include <chrono>
#include <barrier>
#include <thread>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sqlite3.h>
#include <stdexcept>

namespace {
using namespace eternal::content;
namespace fs = std::filesystem;
void require(bool pass, const char *text) {
    if (!pass)
        throw std::runtime_error(text);
}
struct Scratch {
    const fs::path path = fs::temp_directory_path() / ("EternalContentTests-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Scratch() { fs::create_directories(path); }
    ~Scratch() { std::error_code ignore; fs::remove_all(path,ignore); }
    std::string file() const {
        const auto value = (path / "content.sqlite3").u8string();
        return {reinterpret_cast<const char *>(value.data()),value.size()};
    }
};
const std::string actor(32,'a'), one(32,'1'), two(32,'2'), three(32,'3'), four(32,'4'),
                  five(32,'5'), six(32,'6');
Write draft(Kind kind, std::string_view key, const std::string &request, std::int64_t previous=0) {
    return {Action::Draft,kind,key,actor,request,"synthetic test",previous,0,"测试标题","第一段\n第二段",100};
}
Write release(Kind kind, std::string_view key, const std::string &request,
              std::int64_t version, std::int64_t previous=0) {
    return {Action::Publish,kind,key,actor,request,"synthetic review",previous,version,{},{},200};
}
int groups{};
template<class F> void test(const char *label, F run) {
    run(); ++groups; std::cout << "PASS " << label << '\n';
}
}
int main() {
    try {
        test("Content migration source and refusal of foreign databases",[] {
            const auto file=fs::path(__FILE__).parent_path().parent_path().parent_path() /
                "migrations/EternalContent/001_initial.sql";
            std::ifstream input(file,std::ios::binary);
            const std::string actual{std::istreambuf_iterator<char>(input),std::istreambuf_iterator<char>()};
            require(actual==detail::schemaV1,"Schema mismatch");
            Scratch tmp;
            sqlite3 *db{};
            require(sqlite3_open(tmp.file().c_str(), &db)==SQLITE_OK,"Open foreign database");
            const auto code=sqlite3_exec(db,"CREATE TABLE unrelated(value TEXT)",nullptr,nullptr,nullptr);
            sqlite3_close(db);
            require(code==SQLITE_OK,"Seed foreign database");
            bool denied=false;
            try { Content content(tmp.file()); } catch (const std::exception &) { denied=true; }
            require(denied,"Mutated foreign database");
        });
        test("Notice is unique, draft is private and read versions survive restart",[] {
            Scratch tmp;
            {
                Content content(tmp.file());
                require(content.change(draft(Kind::Notice,"duplicate",one)).status==Status::Invalid,
                        "Second notice channel accepted");
                require(content.change(draft(Kind::Notice,"current",one)).version==1,"Draft missing");
                require(!content.published(Kind::Notice,"current"),"Private draft leaked");
                require(content.change(release(Kind::Notice,"current",two,1)).status==Status::Ok,
                        "Publish failed");
                require(content.change(draft(Kind::Notice,"current",three,1)).version==2,"Draft 2 missing");
            }
            Content next(tmp.file());
            const auto latest=next.latest(Kind::Notice,"current");
            const auto live=next.published(Kind::Notice,"current");
            require(latest && live && latest->version==2 && live->version==1 &&
                    live->publishedAt==200 && live->body=="第一段\n第二段","Published data lost or leaked");
            require(next.change(release(Kind::Notice,"current",four,2,1)).status==Status::Ok,"Replace");
            require(next.listPublished(Kind::Notice,{},20).size()==1,"Duplicate live notice");
        });
        test("stale publication rejected; withdrawal idempotent and preserves revision",[] {
            Scratch tmp;
            Content content(tmp.file());
            require(content.change(draft(Kind::Rule,"general",one)).version==1,"Draft rule");
            require(content.change(release(Kind::Rule,"general",two,1)).status==Status::Ok,"Publish");
            auto second=draft(Kind::Rule,"general",three,1);
            require(content.change(second).version==2 && content.change(second).replayed,"Draft replay");
            second.body="changed";
            require(content.change(second).status==Status::Conflict,"Changed payload replayed");
            require(content.change(release(Kind::Rule,"general",four,2)).status==Status::Conflict,
                    "Stale publication defeated CAS");
            auto withdraw=release(Kind::Rule,"general",five,1,1);
            withdraw.action=Action::Withdraw;
            require(content.change(withdraw).status==Status::Ok && !content.published(Kind::Rule,"general"),
                    "Withdraw did not remove published pointer");
            require(content.change(withdraw).replayed,"Withdraw replay lost");
            require(content.latest(Kind::Rule,"general")->version==2,"Withdraw deleted history");
            require(content.change(release(Kind::Rule,"general",six,1)).status==Status::Conflict,
                    "Older revision became live");
        });
        test("bounded cursor lists only released entries in the requested section",[] {
            Scratch tmp;
            Content content(tmp.file());
            require(content.change(draft(Kind::Guide,"beta",one)).version==1,"Draft beta");
            require(content.change(draft(Kind::Guide,"alpha",two)).version==1,"Draft alpha");
            require(content.change(draft(Kind::Activity,"alpha",three)).version==1,"Draft activity");
            require(content.change(release(Kind::Guide,"beta",four,1)).status==Status::Ok,"Publish beta");
            require(content.change(release(Kind::Guide,"alpha",five,1)).status==Status::Ok,"Publish alpha");
            const auto first=content.listPublished(Kind::Guide,{},1);
            const auto second=content.listPublished(Kind::Guide,"alpha",1);
            require(first.size()==1 && first.front().key=="alpha" && second.size()==1 &&
                    second.front().key=="beta" && content.listPublished(Kind::Activity,{},20).empty(),
                    "Ordering, section isolation or page bounds violated");
        });
        test("invalid UTF-8, legacy formatting and reasonless editing refused",[] {
            Scratch tmp;
            Content content(tmp.file());
            auto request=draft(Kind::Guide,"starter",one);
            request.body="\xc0\xaf";
            require(content.change(request).status==Status::Invalid,"UTF8 accepted");
            request.body="§c伪造";
            require(content.change(request).status==Status::Invalid,"Game formatting accepted");
            request.body="A\nB";
            request.reason=" ";
            require(content.change(request).status==Status::Invalid,"Missing reason accepted");
            request.reason="review";
            require(content.change(request).status==Status::Ok,"Valid UTF8 rejected");
        });
        test("Content v1 upgrades without replacing published notices",[] {
            Scratch tmp;
            sqlite3 *db{};
            require(sqlite3_open(tmp.file().c_str(),&db)==SQLITE_OK,"Open migration fixture");
            const auto original=sqlite3_exec(db,detail::schemaV1.data(),nullptr,nullptr,nullptr);
            const auto seeded=sqlite3_exec(db,
                "INSERT INTO revisions VALUES(1,'current',1,'notice','preserved');"
                "INSERT INTO published VALUES(1,'current',1,100);",nullptr,nullptr,nullptr);
            sqlite3_close(db);
            require(original==SQLITE_OK && seeded==SQLITE_OK,"Create v1 fixture");
            Content upgraded(tmp.file());
            const auto notice=upgraded.published(Kind::Notice,"current");
            require(notice && notice->body=="preserved","Migration replaced existing content");
            require(upgraded.listActiveCommissions(CommissionPeriod::Daily,{},20,100).empty(),
                    "Migration preloaded definitions");
            const auto file=fs::path(__FILE__).parent_path().parent_path().parent_path() /
                "migrations/EternalContent/002_commissions.sql";
            std::ifstream input(file,std::ios::binary);
            const std::string actual{std::istreambuf_iterator<char>(input),std::istreambuf_iterator<char>()};
            require(actual==detail::schemaV2,"Schema v2 mismatch");
        });
        test("commission draft suppressed; authorized publication binds immutable released revisions",[] {
            Scratch tmp;
            const std::string key="commission-synthetic";
            auto task=draft(Kind::Activity,key,one);
            task.commission=Commission{CommissionPeriod::Event,CommissionEvent::MatureCropHarvested,
                                      12,300,700};
            {
                Content content(tmp.file());
                require(content.change(draft(Kind::Activity,key,one)).status==Status::Invalid,
                        "Reserved key accepted an unstructured activity");
                require(content.change(task).version==1 && content.change(task).replayed,
                        "Structured draft was not idempotent");
                auto changed=task;
                changed.commission->goal=13;
                require(content.change(changed).status==Status::Conflict,"Changed goal replayed");
                require(content.latestCommission(key)->definition.goal==12 &&
                        !content.activeCommission(key,500) && !content.releasedCommission(key,1),
                        "Private draft leaked");
                require(content.change(release(Kind::Activity,key,two,1)).status==Status::Ok,
                        "Commission publish failed");
                require(!content.activeCommission(key,299) && content.activeCommission(key,300) &&
                        !content.activeCommission(key,700),"Active inclusive/exclusive window wrong");
            }
            Content reopened(tmp.file());
            require(reopened.listActiveCommissions(CommissionPeriod::Event,{},20,500).size()==1 &&
                    reopened.listActiveCommissions(CommissionPeriod::Daily,{},20,500).empty(),
                    "Commission was not persisted or leaked across periods");
            task.request=three;
            task.expected=1;
            task.commission->goal=30;
            require(reopened.change(task).version==2,"Commission revision 2");
            auto republish=release(Kind::Activity,key,four,2,1);
            republish.atMs=400;
            require(reopened.change(republish).status==Status::Conflict &&
                    reopened.activeCommission(key,500)->definition.goal==12 &&
                    !reopened.releasedCommission(key,2),
                    "Active pinned goal changed");
            task.request=six;
            task.expected=2;
            task.commission->goal=12;
            task.title="更新文字";
            require(reopened.change(task).version==3,"Copy revision");
            republish.version=3;
            require(reopened.change(republish).status==Status::Ok &&
                    reopened.activeCommission(key,500)->content.version==3 &&
                    reopened.releasedCommission(key,1)->definition.goal==12,
                    "Copy edit changed the pinned historic definition");
            auto withdraw=release(Kind::Activity,key,five,3,3);
            withdraw.action=Action::Withdraw;
            withdraw.atMs=410;
            require(reopened.change(withdraw).status==Status::Ok &&
                    !reopened.activeCommission(key,500) && reopened.releasedCommission(key,3),
                    "Withdrawal erased the released identity or left it active");
        });
        test("daily commission cap and future replacement preserve the currently active set",[] {
            constexpr std::int64_t day=86400000, start=72000000;
            Scratch tmp;
            Content content(tmp.file());
            for (char suffix='a';suffix<='d';++suffix) {
                const std::string key=std::string("commission-slot-")+suffix;
                const std::string draftId=std::string(31,'1')+suffix;
                const std::string publishId=std::string(31,'2')+suffix;
                auto task=draft(Kind::Activity,key,draftId);
                task.commission=Commission{CommissionPeriod::Daily,CommissionEvent::NaturalLogBroken,
                                           10,start,start+day};
                require(content.change(task).status==Status::Ok,"Daily task draft");
                require(content.change(release(Kind::Activity,key,publishId,1)).status==
                    (suffix=='d'?Status::Conflict:Status::Ok),"Daily cap differs");
            }
            auto future=draft(Kind::Activity,"commission-slot-a",one,1);
            future.commission=Commission{CommissionPeriod::Daily,CommissionEvent::NaturalLogBroken,
                                         15,start+day,start+2*day};
            require(content.change(future).version==2,"Future draft rejected");
            auto replace=release(Kind::Activity,"commission-slot-a",two,2,1);
            replace.atMs=start+1;
            require(content.change(replace).status==Status::Conflict &&
                    content.listActiveCommissions(CommissionPeriod::Daily,{},20,start+1).size()==3,
                    "Future publication replaced active tasks");
        });
        test("released daily and weekly slots cannot be recycled by withdrawal or counted twice by copy edits",[] {
            constexpr std::int64_t day=86400000;
            for (const auto period : {CommissionPeriod::Daily,CommissionPeriod::Weekly}) {
                const auto start=period==CommissionPeriod::Daily?72000000:3*day+72000000;
                const auto length=period==CommissionPeriod::Daily?day:7*day;
                Scratch tmp;
                Content content(tmp.file());
                for (char suffix='a';suffix<='c';++suffix) {
                    const auto key=std::string("commission-slot-")+suffix;
                    const auto draftId=std::string(31,'1')+suffix;
                    auto task=draft(Kind::Activity,key,draftId);
                    task.commission=Commission{period,CommissionEvent::NaturalLogBroken,10,start,start+length};
                    require(content.change(task).status==Status::Ok,"Draft slot");
                    require(content.change(release(Kind::Activity,key,std::string(31,'2')+suffix,1)).status==
                            Status::Ok,"Publish slot");
                }
                auto copy=draft(Kind::Activity,"commission-slot-a",one,1);
                copy.commission=Commission{period,CommissionEvent::NaturalLogBroken,10,start,start+length};
                copy.title="Updated title";
                require(content.change(copy).version==2,"Draft copy edit");
                auto republish=release(Kind::Activity,"commission-slot-a",two,2,1);
                republish.atMs=start+1;
                require(content.change(republish).status==Status::Ok,"Same-key copy consumed another slot");
                auto withdraw=release(Kind::Activity,"commission-slot-a",three,2,2);
                withdraw.action=Action::Withdraw; withdraw.atMs=start+2;
                require(content.change(withdraw).status==Status::Ok,"Withdraw released slot");
                auto extra=draft(Kind::Activity,"commission-slot-d",four);
                extra.commission=Commission{period,CommissionEvent::NaturalLogBroken,10,start,start+length};
                require(content.change(extra).status==Status::Ok,"Draft extra slot");
                auto blocked=release(Kind::Activity,"commission-slot-d",five,1);
                blocked.atMs=start+3;
                require(content.change(blocked).status==Status::Conflict,"Withdrawal recycled a released slot");
                require(content.listActiveCommissions(period,{},20,start+3).size()==2 &&
                        content.releasedCommission("commission-slot-a",2) &&
                        !content.releasedCommission("commission-slot-d",1),"Historical or active slot mismatch");
                Content reopened(tmp.file());
                require(reopened.change(blocked).status==Status::Conflict,"Restart recycled a released slot");
                auto next=draft(Kind::Activity,"commission-next",six);
                next.commission=Commission{period,CommissionEvent::NaturalLogBroken,10,start+length,start+2*length};
                require(reopened.change(next).status==Status::Ok,"Next cycle draft rejected");
                require(reopened.change(release(Kind::Activity,"commission-next",std::string(32,'7'),1)).status==
                        Status::Ok,"Previous cycle exhausted next cycle");
            }
        });
        test("commission accepts only documented trusted event classes and Shanghai windows",[] {
            constexpr std::int64_t hour=3600000, day=24*hour;
            Commission definition{CommissionPeriod::Daily,CommissionEvent::NaturalLogBroken,
                                  1,20*hour,20*hour+day};
            require(validCommission(definition),"Daily window rejected");
            definition.startsAt+=1;
            require(!validCommission(definition),"Off-boundary daily window accepted");
            definition.period=CommissionPeriod::Weekly;
            definition.startsAt=3*day+20*hour;
            definition.endsAt=definition.startsAt+7*day;
            require(validCommission(definition),"Monday 04:00 BJT window rejected");
            definition.event=static_cast<CommissionEvent>(42);
            require(!validCommission(definition),"Arbitrary event class accepted");
            definition.event=CommissionEvent::NaturalLogBroken;
            definition.goal=0;
            require(!validCommission(definition),"Zero goal accepted");
        });
#include "event_ticket_tests.inc"
        std::cout << "Content Domain: " << groups << " groups passed\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAIL " << e.what() << '\n';
        return 1;
    }
}
