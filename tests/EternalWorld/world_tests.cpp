#include "World.hpp"
#include "../../host/EternalHost/native/PrivateLandMap.hpp"
#include "RemainsLedger.hpp"
#include <chrono>
#include <filesystem>
#include <iostream>
#include <limits>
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
        // Player-facing map formatting; authority remains the scoped atlas below.
        namespace mapview=eternal::adapter::private_land_map;
        const mapview::Bounds plot{0,-16,-16,15,15};
        const auto sw=mapview::describe(plot,{0,-15.2,15.9});
        require(sw.find("●□□□□")!=sw.npos && sw.find("边界格 0 格")!=sw.npos &&
                sw.find("西北 (-16, -16)")!=sw.npos,"negative floor and inclusive southwest marker");
        const auto north=mapview::describe(plot,{0,0,-16.1});
        require(north.find("南 1 格")!=north.npos && north.find("●")==north.npos,"negative outside north");
        const auto outside=mapview::describe(plot,{0,17.5,18});
        require(outside.find("西 2 格、北 3 格")!=outside.npos,"nearest in-bounds cell from southeast");
        require(mapview::describe(plot,{2,0,0}).find("不在这块宅地所在维度")!=std::string::npos,
                "never compare coordinates across dimensions");
        require(!mapview::cell(std::numeric_limits<double>::quiet_NaN()) &&
                !mapview::cell(30000000) && mapview::cell(-30000000)==-30000000,"world limits");
        for(int size:{32,48,64,96}) {
            const mapview::Bounds area{0,0,0,size-1,size-1};
            require(mapview::describe(area,{0,static_cast<double>(size-1),static_cast<double>(size-1)})
                    .find("□□□□●\n距最近的")!=std::string::npos,"last cell in last map sector");
        }
        require(mapview::describe({0,0,0,32,31},{0,0,0}).empty(),"invalid rectangle rejected");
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
        // Current-save atlas only lists the viewer's active role. Bounds use inclusive
        // cells; the adjacent parcel starts at 16, not 15. Reading grants no authority.
        const std::string atlas="atlas 00000000000000020000000000000001";
        const std::string otherAtlas="atlas 00000000000000040000000000000003";
        const auto map=[&](EcPlayerId who,const std::string& arg) {return w.land(who,{90,91},arg,3000);};
        const std::string empty=R"({"v":1,"rows":[],"next":0})";
        require(map(a,atlas).text==R"({"v":1,"rows":[[1,0,-16,-16,15,15,3]],"next":0})","only owned inclusive bounds");
        require(map(guest,atlas).text==R"({"v":1,"rows":[[1,0,-16,-16,15,15,1]],"next":0})","builder sees own grant only");
        require(map(b,atlas).text==R"({"v":1,"rows":[[2,0,16,-16,47,15,3]],"next":0})","adjacent unrelated parcel hidden");
        require(map(a,otherAtlas).text==empty && map(guest,atlas+" 1").text==empty,"world scope and exclusive cursor");
        require(map(guest,atlas+" 1 2").code==EC_INVALID_ARGUMENT && map(guest,"atlas not-a-world").code==EC_INVALID_ARGUMENT,
                "invalid map scope or cursor");
        require(map({},atlas).code==EC_DENIED,"missing identity");
        // Fire source/destination, horizontal claim edges, and real action classifications.
        EwPolicyQuery edge{}; edge.at={save,0,-17,70,0}; edge.other=edge.at; edge.other.x=-16;
        edge.action=EW_FIRE; require(w.policy(edge)==EC_DENIED,"fire into claim");
        std::swap(edge.at,edge.other); require(w.policy(edge)==EC_DENIED,"fire from claim");
        edge.other={}; edge.action=EW_FIRE_PLACEMENT;require(w.policy(edge)==EC_DENIED,"fire placement inside");
        edge.action=EW_EXPLOSION;require(w.policy(edge)==EC_DENIED,"blast cell inside");
        edge.at.x=-17;require(w.policy(edge)==EC_OK,"adjacent blast cell not in claim");
        edge.action=EW_FIRE_PLACEMENT;require(w.policy(edge)==EC_OK,"adjacent initial fire check");
        edge.at.x=-16;edge.actor=guest;edge.action=EW_BREAK;require(w.policy(edge)==EC_OK,"builder break");
        edge.action=EW_OPEN;require(w.policy(edge)==EC_DENIED,"builder cannot open storage");
        edge.action=EW_TAKE;require(w.policy(edge)==EC_DENIED,"builder cannot extract");
        require(w.land(a,{43,44},"grant 1 "+guestKey+" manager",3000).code==EC_OK,"upgrade own grant");
        require(map(guest,atlas).text==R"({"v":1,"rows":[[1,0,-16,-16,15,15,2]],"next":0})" &&
                w.policy(edge)==EC_OK,"role and container policy reflect upgrade");
        require(w.land(a,{45,46},"grant 1 "+guestKey+" builder",3000).code==EC_OK,"restore builder");
        const auto members=w.land(a,{22,23},"members 1",3001);
        require(members.code==EC_OK&&members.text.find(guestKey)!=std::string::npos,"owner roster");
        require(w.land(guest,{24,25},"members 1",3002).code==EC_DENIED,"builder cannot enumerate members");
        const auto trusted=w.land(guest,{26,27},"trusted",3003);
        require(trusted.code==EC_OK&&trusted.text.find("受托建造")!=std::string::npos,"own trusted land missing");
        require(w.land(b,{28,29},"members 1",3004).code==EC_DENIED,"unrelated owner enumerated land");
        require(w.land(a,{30,31},"revoke 1 "+guestKey,3005).code==EC_OK,"revoke builder");
        require(w.land(guest,{32,33},"trusted",3006).text=="暂无受托宅地。","revoked land remained visible");
        require(map(guest,atlas).text==empty,"revoked grant hidden from next view");
        // More than one page of grants: exclusive cursor, no missing/duplicated last row.
        for(uint32_t n=0;n<5;++n) {
            const EcPlayerId donor{100+n,1234};
            EwObservation o{};o.operation=EW_OBS_FIRST_LAND;o.flags=EW_CHECKED_AREA;
            o.actor=donor;o.event_id={115+n,2345};o.position={save,0,100+static_cast<int>(n)*48,64,100};o.unix_ms=4000;
            require(w.observe(o)==EC_OK,"independent new grantable parcel");
            require(w.land(donor,{288+n,3456},"grant "+std::to_string(n+3)+" "+guestKey+" builder",4001).code==EC_OK,
                    "bounded grants");
        }
        const auto first=map(guest,atlas).text;
        const auto second=map(guest,atlas+" 6").text;
        require(first.find(R"(],"next":6})")!=std::string::npos && first.find("[7,0,")==std::string::npos &&
                second.find("[7,0,")!=std::string::npos && second.find("[6,0,")==std::string::npos &&
                second.ends_with(R"(],"next":0})"),"atlas page boundary");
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
        std::cout<<"World Domain: 5 groups passed\n";return 0;
    }catch(const std::exception& e){std::cerr<<"FAIL "<<e.what()<<'\n';return 1;}
}
