#include "World.hpp"
#include "RemainsLedger.hpp"
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
namespace {
using namespace eternal::world;
namespace fs=std::filesystem;
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}
struct Scratch{
    fs::path dir=fs::temp_directory_path()/("EternalWorldDomainTests-"+std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    Scratch(){fs::create_directory(dir);}
    ~Scratch(){std::error_code ec;fs::remove_all(dir,ec);}
    std::string file()const{auto p=(dir/"world.sqlite3").u8string();return {reinterpret_cast<const char*>(p.data()),p.size()};}
};
}
int main(){
    try{
        Scratch tmp;
        const EcId128 save{1,2}, otherSave{3,4};
        const EcPlayerId a{5,6},b{7,8};
        {
            World w(tmp.file(),1000);
            EwObservation o{};o.operation=EW_OBS_FIRST_LAND;o.flags=EW_CHECKED_AREA;
            o.actor=a;o.event_id={10,11};o.position={save,0,0,64,0};o.unix_ms=1000;
            require(w.observe(o)==EC_OK,"first land");
            o.actor=b;o.event_id={12,13};o.position.x=32;
            require(w.observe(o)==EC_OK,"adjacent independent parcel");
        }
        World w(tmp.file(),2000);
        for(auto action:{EW_PISTON,EW_CONTAINER_AUTOMATION}){
            EwPolicyQuery q{};q.action=action;q.at={save,0,14,64,0};q.other={save,0,15,64,0};
            require(w.policy(q)==EC_OK,"within parcel");
            q.other.x=16;require(w.policy(q)==EC_DENIED,"different parcel");
            q.at.x=-16;q.other.x=-17;require(w.policy(q)==EC_DENIED,"claim to wilderness");
            q.at.x=-17;q.other.x=-18;require(w.policy(q)==EC_OK,"unclaimed cells");
            q.other.world_instance=otherSave;require(w.policy(q)==EC_DENIED,"cross-save");
            q.other.world_instance=save;q.other.dimension=1;require(w.policy(q)==EC_DENIED,"cross-dimension");
            q.other.dimension=0;q.actor=a;require(w.policy(q)==EC_DENIED,"actor cannot override");
            q.actor={};q.flags=EW_VERIFIED_BOUND_OWNER;require(w.policy(q)==EC_DENIED,"forged flags");
            q.flags=0;q.other.y=2048;require(w.policy(q)==EC_DENIED,"out-of-range target");
        }
        // Separate owner-only grant from private, paginated member discovery.
        const EcPlayerId guest{9,10};
        EwObservation joined{};joined.operation=EW_OBS_JOIN;joined.actor=guest;
        require(w.observe(joined)==EC_OK,"join guest");
        const std::string guestKey="000000000000000a0000000000000009";
        require(w.land(a,{20,21},"grant 1 "+guestKey+" builder",3000).code==EC_OK,"grant builder");
        const auto members=w.land(a,{22,23},"members 1",3001);
        require(members.code==EC_OK&&members.text.find(guestKey)!=std::string::npos,"owner roster");
        require(w.land(guest,{24,25},"members 1",3002).code==EC_DENIED,"builder cannot enumerate members");
        const auto trusted=w.land(guest,{26,27},"trusted",3003);
        require(trusted.code==EC_OK&&trusted.text.find("受托建造")!=std::string::npos,"own trusted land missing");
        require(w.land(b,{28,29},"members 1",3004).code==EC_DENIED,"unrelated owner enumerated land");
        require(w.land(a,{30,31},"revoke 1 "+guestKey,3005).code==EC_OK,"revoke builder");
        require(w.land(guest,{32,33},"trusted",3006).text=="暂无受托宅地。","revoked land remained visible");
        const auto storage=tmp.dir/"remains.sqlite3";
        EwRemainsOriginal row{a,21,22,1000,0,3,{17,0,255}};
        {
            RemainsLedger claims(storage);
            require(claims.keep(save,&row,1,1000)==EC_OK,"original not recorded");
            EwRemainsOriginal batch[]{row,row};
            batch[0].entity_id=24;
            batch[1].nbt[0]=99;
            require(claims.keep(save,batch,2,1100)==EC_CONFLICT,"entity overwritten");
            batch[1].owner=b;
            require(claims.keep(save,batch,2,1100)==EC_INVALID_ARGUMENT,"mixed death accepted");
            require(claims.keep(save,&row,1,999)==EC_INVALID_ARGUMENT,"future claim");
            require(claims.keep(save,&row,1,601000)==EC_INVALID_ARGUMENT,"expired claim revived");
        }
        {
            RemainsLedger claims(storage);
            EwRemainsOriginal out{};
            uint32_t count=1;
            require(claims.load(otherSave,&out,1,&count,1001)==EC_OK&&!count,"cross-save restore");
            require(claims.load(save,&out,1,&count,999)==EC_OK&&!count,"clock rollback");
            require(claims.load(save,&out,1,&count,600999)==EC_OK&&count==1&&
                    out.owner.low==a.low&&out.owner.high==a.high&&out.entity_id==21&&out.source_id==22&&
                    out.died_ms==1000&&out.length==3&&out.nbt[0]==17&&!out.nbt[1]&&out.nbt[2]==255,
                    "restart changed original or failed to roll back batch");
            require(claims.load(save,&out,1,&count,601000)==EC_OK&&!count,"TTL restarted at load");
        }
        std::cout<<"World Domain: 3 groups passed\n";return 0;
    }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
}
