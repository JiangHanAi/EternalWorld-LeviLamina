#include "Content.hpp"
#include "Schema.hpp"
#include "EternalSDK/Content/content_abi.h"
#include <chrono>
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
        std::cout << "Content Domain: " << groups << " groups passed\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "FAIL " << e.what() << '\n';
        return 1;
    }
}
