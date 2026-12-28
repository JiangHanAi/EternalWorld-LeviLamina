#include "NewcomerRoute.hpp"
#include "LifePanel.hpp"
#include "CommissionHall.hpp"
#include "CoreRewardFlow.hpp"
#include <cassert>
#include <iostream>
using namespace eternal::adapter;
namespace C=commission_hall;
namespace L=life_panel;
using F=ll::form::SimpleForm;
constexpr const char* id="00000000000000000000000000000001";
constexpr const char* ticket="00000000000000000000000000000004";
std::string checkinState(int state,std::int64_t day=20900){
    return "{\"v\":1,\"day\":"+std::to_string(day)+",\"state\":"+std::to_string(state)+",\"streak\":0,\"receipt\":\""+(state==1?id:"")+"\"}";
}
std::string starterState(int state){
    return "{\"v\":1,\"state\":"+std::to_string(state)+",\"receipt\":\""+(state==3?id:"")+"\"}";
}
void coordinator(){
    using namespace core_reward;
    auto alive=[] {return true;};
    int items=0, wallets=0,books=0,xp=0,materials=0,closed=0;
    auto book=[&] {++books;return EC_OK;};
    auto wallet=[&] {++wallets;return EC_OK;};
    auto item=[&]{++items;return std::array{Leg::Proven,Leg::Pending,Leg::Pending,Leg::Pending};};
    auto start=starter(alive,book,wallet,item);
    assert(!start.complete&&start.handbook==Leg::Proven&&start.wallet==Leg::Proven&&items==1&&wallets==1&&books==1);
    assert(start.items[0]==Leg::Proven&&start.items[1]==Leg::Pending&&start.items[2]==Leg::Pending);
    auto full=starter(alive,book,wallet,[&]{++items;return std::array{Leg::Proven,Leg::Proven,Leg::Proven,Leg::Proven};});
    assert(full.complete&&items==2&&wallets==2&&books==2);
    auto none=starter([] {return false;},book,wallet,item);
    assert(!none.complete&&books==2&&wallets==2&&items==2);
    auto x=[&] {++xp;return EC_PENDING;};auto m=[&] {++materials;return EC_PENDING;};
    auto wait=[&] {++closed;return EC_PENDING;};
    auto today=checkin(true,alive,wait,wallet,x,m);
    assert(!today.complete&&today.wallet==Leg::Proven&&today.xp==Leg::Pending&&today.material==Leg::Pending&&closed==2);
    auto history=checkin(false,alive,wait,wallet,x,m);
    assert(!history.complete&&closed==3&&wallets==3&&xp==1&&materials==1);
    auto proof=checkin(true,alive,[&]{++closed;return EC_OK;},wallet,x,m);
    assert(proof.complete&&closed==4&&wallets==3&&materials==1&&xp==1);
    auto blocked=checkin(true,alive,wait,[] {return EC_CONFLICT;},x,m);
    assert(!blocked.complete&&closed==5&&xp==1&&materials==1);
    auto c=commission(EC_OK,alive,wait,x);
    assert(!c.complete&&c.xp==Leg::Pending&&xp==2&&closed==7);
    auto replay=commission(EC_OK,alive,[&]{++closed;return EC_OK;},x);
    assert(replay.complete&&xp==2&&closed==8);
    auto bad=commission(EC_CONFLICT,alive,wait,x);
    assert(!bad.complete&&xp==2&&closed==8);
}
int main(){
    coordinator();Player p;
    for(int scenario=0;scenario<5;++scenario){
        int definitions=0,catalogs=0,backs=0,progress=0;
        C::Invoke api=[&](Player&,const C::Request& q)->std::optional<C::Reply>{
            if(q.query==C::Query::Access)return C::Reply{};
            if(q.query==C::Query::Catalog){
                ++catalogs;
                if(scenario==4)return {};
                if(scenario==1 || (scenario==2 && q.period==C::periods[0].code))return C::Reply{};
                return C::Reply{{{"commission-harvest","本服麦收",7,2,1}},{}};
            }
            if(q.query==C::Query::Definition){
                assert(q.key=="commission-harvest" && q.version==7);++definitions;
                return C::Reply{{},"原版已发布条款",scenario!=3};
            }
            if(q.query==C::Query::Progress){++progress;return C::Reply{{},"本人进度"};}
            assert(false);return {};
        };
        api.back=[&](Player&){++backs;return true;};api.backToGuide=true;
        bool shown=C::firstPublished(p,api);
        assert(shown==(scenario==0 || scenario==2));
        if(scenario==1)assert(catalogs==3 && !definitions);
        if(scenario==2)assert(catalogs==2 && definitions==1);
        if(scenario==3)assert(definitions==1);
        if(scenario==4)assert(catalogs==1 && !definitions);
        if(shown){
            assert(F::last.size()==3 && F::last.back()=="返回新手路线" && !progress && !backs);
            auto act=F::callback;act(p,2,{});act(p,1,{});assert(backs==1 && !progress);
        }
    }
    const std::string wire=std::string("v1|commission-harvest,7,2026-12-27,")+id+",0,100,2,7";
    auto page=C::originals(wire);
    assert(page&&page->size()==1&&page->front().receipt==id&&page->front().coin==100&&!page->front().settled);
    assert(!C::originals(wire+"|commission-harvest,7,2026-12-27,"+id+",1,100,2,7"));
    assert(!C::originals("v1|commission-harvest,0,2026-02-31,00000000000000000000000000000001,0,1,2,7"));
    assert(C::originals("v1")->empty());
    {
        int granted=0,resumed=0;
        C::Invoke api=[&](Player&,const C::Request& q)->std::optional<C::Reply>{
            if(q.query==C::Query::Access)return C::Reply{};
            if(q.query==C::Query::Catalog)return C::Reply{{{"commission-harvest","本服麦收",7,2,1}},{}};
            if(q.query==C::Query::Definition)return C::Reply{{},"条款",true};
            if(q.query==C::Query::RewardClaim){
                assert(q.key=="commission-harvest"&&q.version==7&&q.receipt.empty());++granted;
                return C::Reply{{},"原奖励已核对"};
            }
            if(q.query==C::Query::RewardHistory)return C::Reply{{},wire};
            if(q.query==C::Query::RewardResume){
                assert(q.receipt==id&&q.key=="commission-harvest"&&q.version==7);++resumed;return C::Reply{{},"原单已核对"};
            }
            return {};
        };
        api.back=[](Player&){return true;};api.backToGuide=true;
        assert(C::firstPublished(p,api));auto cb=F::callback;cb(p,1,{});assert(granted==0);
        auto offer=F::callback;offer(p,0,{});offer(p,0,{});assert(granted==1);
        assert(C::rewardHistory(p,api));auto list=F::callback;list(p,0,{});assert(resumed==0);
        auto recovery=F::callback;recovery(p,0,{});recovery(p,0,{});assert(resumed==1);
        C::Invoke npc=api;npc.back={};assert(!C::rewardHistory(p,npc));
    }
    int registered=0,advanced=0,backs=0,starterClaims=0,starterAdvance=0,prepared=0,charged=0,streakStarts=0;
    int checkState=0,bagState=2;
    std::int64_t day=20900;
    L::Invoke life=[&](Player&,L::Request r)->std::optional<L::Reply>{
        switch(r.action){
        case L::Action::Status:return L::Reply{EC_OK,R"({"v":1,"day":20900,"checkin":0,"welcomed":true,"starter_pending":true})"};
        case L::Action::CheckinPanel:return L::Reply{EC_OK,checkinState(checkState,day)};
        case L::Action::RegisterCheckin:++registered;checkState=1;return L::Reply{EC_OK,"原单"};
        case L::Action::AdvanceCheckin:assert(r.parameter==20900&&r.receipt==id);++advanced;return L::Reply{EC_PENDING,"经验待核验"};
        case L::Action::StarterView:return L::Reply{EC_OK,starterState(bagState)};
        case L::Action::ClaimStarter:++starterClaims;bagState=3;return L::Reply{EC_OK,"原行囊"};
        case L::Action::AdvanceStarter:assert(r.receipt==id);++starterAdvance;return L::Reply{EC_PENDING,"面包待核验"};
        case L::Action::MakeupState:assert(r.parameter==20899);return L::Reply{EC_PENDING,"原日未收费"};
        case L::Action::MakeupPrepare:assert(r.parameter==20899);++prepared;return L::Reply{EC_OK,"预检已通过",{},true};
        case L::Action::MakeupStart:assert(r.parameter==20899);++charged;return L::Reply{EC_PENDING,"原单待核验"};
        case L::Action::StreakState:return L::Reply{EC_PENDING,"原资格"};
        case L::Action::StreakPrepare:return L::Reply{EC_OK,"预检",ticket,true};
        case L::Action::StreakStart:assert(r.parameter%100==15&&r.receipt==ticket);++streakStarts;return L::Reply{EC_PENDING,"原单已受理"};
        default:return {};
        }
    };
    life.backToGuide=true;life.back=[&](Player&){++backs;return true;};
    assert(L::checkin(p,life) && !registered && F::last.at(1)=="返回新手路线，不登记");
    auto cb=F::callback;cb(p,1,{});cb(p,0,{});assert(backs==1 && !registered);
    assert(L::checkin(p,life));cb=F::callback;cb(p,0,{});cb(p,0,{});assert(registered==1 && advanced==1 && F::last.back()=="返回新手路线");
    assert(L::checkin(p,life));cb=F::callback;day=20901;cb(p,0,{});assert(advanced==1);
    day=20900;
    assert(L::starter(p,life));cb=F::callback;cb(p,0,{});cb(p,0,{});assert(starterClaims==1&&starterAdvance==1);
    assert(L::starter(p,life));cb=F::callback;cb(p,0,{});cb(p,0,{});assert(starterAdvance==2);
    assert(L::makeup(p,life));cb=F::callback;cb(p,0,{});assert(charged==0);
    cb=F::callback;cb(p,0,{});assert(prepared==1&&charged==0);
    cb=F::callback;cb(p,0,{});cb(p,0,{});assert(charged==1);
    assert(L::streak(p,life));cb=F::callback;cb(p,2,{});cb=F::callback;cb(p,0,{});cb=F::callback;cb(p,0,{});cb(p,0,{});assert(streakStarts==1);
    assert(L::streak(p,life));cb=F::callback;cb(p,3,{});assert(F::last.size()==1&&streakStarts==1);
    std::cout<<"PASS: original-order coordination, original-day sign-in/makeup, starter bag, streak confirmation, commissioned version/recovery, cancel, replay and stale receipt. Synthetic forms only.\n";
}
