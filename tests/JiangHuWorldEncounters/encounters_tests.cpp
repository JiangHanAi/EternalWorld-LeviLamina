#include "Encounters.hpp"
#include "../../host/JiangHuWorldHost/native/CounterStrike.hpp"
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
        require(skill.arm(1,now,plan)&&skill.tick(now,true)==Step::Warn,"counter warning");
        require(!skill.arm(2,now,plan)&&*skill.target()==1,"counter retargeted");
        require(skill.tick(now+1199ms,true)==Step::Idle,"early strike");
        require(skill.tick(now+1200ms,true)==Step::Strike&&!skill.target(),"missing strike");
        require(skill.tick(now+1200ms,true)==Step::Idle&&!skill.arm(1,now+6199ms,plan),"replayed strike");
        require(skill.arm(2,now+6200ms,plan)&&skill.tick(now+6200ms,true)==Step::Warn,"cooldown");
        require(skill.tick(now+7s,false)==Step::Cancel&&skill.tick(now+7400ms,true)==Step::Idle,
                "lost session or range was ignored");
        require(skill.arm(3,now+13s,plan)&&skill.tick(now+13s,true)==Step::Warn&&
                skill.tick(now+15s,true)==Step::Cancel,"late strike");
        constexpr CounterPhase phase{40,{1000,7000}};
        require(phase.applies(40,100)&&!phase.applies(40.01,100)&&!phase.applies(0,100)&&
                !phase.applies(-1,100)&&!phase.applies(1,0)&&!CounterPhase{100,plan}.valid()&&
                !CounterPhase{40,{900,7000}}.valid(),"invalid phase threshold");
        CounterStrike<int> phases;
        require(phases.arm(1,now,plan)&&phases.tick(now,true)==Step::Warn,"first phase");
        require(!phases.arm(2,now+200ms,phase.timing)&&phases.tick(now+1000ms,true)==Step::Idle&&
                phases.tick(now+1200ms,true)==Step::Strike,"phase changed a pending attack");
        require(phases.arm(2,now+6200ms,phase.timing)&&phases.tick(now+6200ms,true)==Step::Warn&&
                phases.tick(now+7200ms,true)==Step::Strike&&!phases.arm(2,now+14000ms,plan)&&
                phases.arm(2,now+14200ms,plan),"low-health timing was not retained");
        std::cout<<"Encounters Domain: 3 groups passed\n";
        return 0;
    } catch(const std::exception& e) { std::cerr<<"FAIL "<<e.what()<<'\n'; return 1; }
}
