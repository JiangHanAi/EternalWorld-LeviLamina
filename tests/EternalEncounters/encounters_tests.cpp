#include "Encounters.hpp"
#include "../../host/EternalHost/native/CounterStrike.hpp"
#include <array>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace eternal::encounters;
void require(bool value,const char* message) { if(!value) throw std::runtime_error(message); }
}
int main() {
    try {
        const std::array policies{Template{"test-boss",1,"minecraft:zombie",Mode::FinalHit,
            1,0,0,60000,10,{100,1,"",0}}};
        Encounters store(":memory:",policies);
        const std::string round(32,'1'),spawn(32,'2'),a(32,'a'),b(32,'b'),
                          first(32,'3'),second(32,'4'),late(32,'5'),terminal(32,'6');
        require(store.spawn({round,spawn,"test-boss","minecraft:zombie",1,100})==Result::Ok,"spawn");
        const std::array hits{Hit{first,a,200,10,DamageSource::Direct},
                              Hit{second,b,200,10,DamageSource::Direct}};
        require(store.hits(round,hits)==Result::Ok,"ordered equal-time hits");
        require(store.hits(round,hits)==Result::Ok,"identical replay");
        const std::array outOfOrder{Hit{late,a,199,10,DamageSource::Direct}};
        require(store.hits(round,outOfOrder)==Result::Conflict,"accepted late new hit");
        require(store.finish(round,{terminal,first,200,TerminalState::Killed})==Result::Conflict,
                "accepted an earlier equal-time hit as fatal");
        require(store.finish(round,{terminal,second,200,TerminalState::Killed})==Result::Ok,"correct fatal hit rejected");
        require(store.finish(round,{terminal,second,200,TerminalState::Killed})==Result::Ok,"terminal replay");
        require(store.pending(a).total==0 && store.pending(b).total==1,"wrong or duplicated final-hit eligibility");
        require(store.hits(round,hits)==Result::Ok,"exact replay after terminal");
        require(store.hits(round,outOfOrder)==Result::Conflict,"new hit after terminal");
        using namespace eternal::adapter::encounter;
        using namespace std::chrono_literals;
        constexpr CounterPlan plan{1200,5000};
        const std::chrono::steady_clock::time_point now{};
        CounterStrike<int> skill;
        require(!skill.arm(1,now,{50,5000})&&!skill.arm(1,now,{1200,1}),"unsafe timing");
        require(skill.arm(1,now,plan)&&skill.tick(now,plan,true)==Step::Warn,"counter warning");
        require(!skill.arm(2,now,plan)&&*skill.target()==1,"counter retargeted");
        require(skill.tick(now+1199ms,plan,true)==Step::Idle,"early strike");
        require(skill.tick(now+1200ms,plan,true)==Step::Strike&&!skill.target(),"missing strike");
        require(skill.tick(now+1200ms,plan,true)==Step::Idle&&!skill.arm(1,now+6199ms,plan),"replayed strike");
        require(skill.arm(2,now+6200ms,plan)&&skill.tick(now+6200ms,plan,true)==Step::Warn,"cooldown");
        require(skill.tick(now+7s,plan,false)==Step::Cancel&&skill.tick(now+7400ms,plan,true)==Step::Idle,
                "lost session or range was ignored");
        require(skill.arm(3,now+13s,plan)&&skill.tick(now+13s,plan,true)==Step::Warn&&
                skill.tick(now+15s,plan,true)==Step::Cancel,"late strike");
        std::cout<<"Encounters Domain: 2 groups passed\n";
        return 0;
    } catch(const std::exception& e) { std::cerr<<"FAIL "<<e.what()<<'\n'; return 1; }
}
