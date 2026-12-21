#include "Journal.hpp"
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using namespace eternal::management;
namespace fs=std::filesystem;
struct Scratch {
    fs::path path=fs::temp_directory_path()/("EternalManagementTests-"+
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    ~Scratch(){ std::error_code ec; fs::remove_all(path,ec); }
};
void require(bool value,const char* message){ if(!value) throw std::runtime_error(message); }
template<class F> void conflict(F run) {
    try { run(); } catch(Fault fault){ require(fault==Fault::Conflict,"unexpected fault"); return; }
    throw std::runtime_error("expected conflict");
}
}
int main(){
    try {
        Scratch tmp;
        const std::string admin(32,'a'),player(32,'b'),reviewer(32,'c'),owner(32,'d');
        const Event open{admin,std::string(32,'1'),"open","test reason",1000};
        const Event triage{reviewer,std::string(32,'2'),"triage","test review",2000};
        const Event approve{owner,std::string(32,'3'),"approve","test approval",3000};
        Number id{};
        {
            Journal journal(tmp.path);
            const auto created=journal.open(open,player,"coin",100);
            id=created.id;
            require(created.state=="pending","open case");
            require(!journal.recordTriage(triage,id,"pending").replay,"triage");
            require(journal.recordTriage(triage,id,"pending").replay,"triage replay");
            conflict([&]{journal.recordTriage(triage,id,"approved");});
            const auto last=journal.latestEvent(id);
            require(journal.transition(approve,id,"pending",last).state=="approved","approval");
            require(journal.transition(approve,id,"pending",last).replay,"approval replay");
            conflict([&]{journal.transition(approve,id,"approved");});
            require(journal.get(id).state=="approved","approval state changed");
        }
        Journal reopened(tmp.path);
        require(reopened.transition(approve,id,"pending").replay,"replay after restart");
        conflict([&]{reopened.transition(approve,id,"approved");});
        require(reopened.get(id).state=="approved","case lost");
        std::cout<<"Management Domain: 1 groups passed\n";
        return 0;
    }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
     catch(Fault f){std::cerr<<"FAIL journal fault "<<static_cast<int>(f)<<'\n';return 1;}
}
