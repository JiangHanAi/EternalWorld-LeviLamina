#include "NewcomerRoute.hpp"
#include "LifePanel.hpp"
#include "CommissionHall.hpp"
#include <cassert>
#include <iostream>
using namespace eternal::adapter;
int main(){
    using F=ll::form::SimpleForm; namespace C=commission_hall;
    Player p;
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
            assert(F::last.size()==2 && F::last.back()=="返回新手路线" && !progress && !backs);
            auto act=F::callback;act(p,1,{});act(p,1,{});assert(backs==1 && !progress);
        }
    }
    int registered=0,backs=0;
    life_panel::Invoke life=[&](Player&,life_panel::Request r)->std::optional<life_panel::Reply>{
        if(r.action==life_panel::Action::CheckinPanel)return life_panel::Reply{EC_OK,R"({"v":1,"day":20900,"state":0,"streak":0,"receipt":""})"};
        if(r.action==life_panel::Action::RegisterCheckin){++registered;return life_panel::Reply{EC_OK,"原单"};}
        return {};
    };
    life.backToGuide=true;life.back=[&](Player&){++backs;return true;};
    assert(life_panel::checkin(p,life) && !registered && F::last.at(1)=="返回新手路线，不登记");
    auto cb=F::callback;cb(p,1,{});cb(p,0,{});assert(backs==1 && !registered);
    assert(life_panel::checkin(p,life));cb=F::callback;cb(p,0,{});cb(p,0,{});assert(registered==1 && F::last.back()=="返回新手路线");
    std::cout<<"PASS: native check-in and first published commission forms, cancel/return, no automatic or repeated registration, current/empty/stale/unavailable catalogue and weekly fallback. Fake form transport, no runtime client.\n";
}
