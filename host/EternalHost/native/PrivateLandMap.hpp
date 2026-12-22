#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>

// A private, read-only form illustration, never a source of permission.
// No world reads, packets, timers or stored player positions.
namespace eternal::adapter::private_land_map {
struct Bounds {int dimension,west,north,east,south;};
struct Viewer {int dimension; double x,z;};

inline bool valid(Bounds b) noexcept {
    if(b.dimension<0 || b.dimension>2 || b.west < -30000000 || b.east>=30000000 ||
       b.north < -30000000 || b.south>=30000000 || b.west>b.east || b.north>b.south) return false;
    const auto span=b.east-b.west;
    return span==b.south-b.north && (span==31 || span==47 || span==63 || span==95);
}
inline std::optional<int> cell(double coordinate) noexcept {
    if(!std::isfinite(coordinate) || coordinate < -30000000.0 || coordinate >= 30000000.0) return {};
    return static_cast<int>(std::floor(coordinate));
}
inline std::string describe(Bounds b,Viewer viewer) {
    if(!valid(b)) return {};
    const auto pos=[](int x,int z){return "("+std::to_string(x)+", "+std::to_string(z)+")";};
    std::string out="北 ↑　东 →　边界含两端，按方块 X/Z 计算。\n西北 "+pos(b.west,b.north)+
        "　东北 "+pos(b.east,b.north)+"\n西南 "+pos(b.west,b.south)+"　东南 "+pos(b.east,b.south);
    if(viewer.dimension!=b.dimension) return out+"\n你不在这块宅地所在维度；不显示相对位置。";
    const auto x=cell(viewer.x), z=cell(viewer.z);
    if(!x || !z) return out+"\n无法读取你所在的方块；不显示相对位置。";
    const int dx=std::clamp(*x,b.west,b.east)-*x, dz=std::clamp(*z,b.north,b.south)-*z;
    if(dx || dz) {
        out+="\n你在界外；最近界内格相对你：";
        if(dx) out+=std::string(dx>0?"东 ":"西 ")+std::to_string(dx>0?dx:-dx)+" 格";
        if(dx && dz) out+="、";
        if(dz) out+=std::string(dz>0?"南 ":"北 ")+std::to_string(dz>0?dz:-dz)+" 格";
        return out+"。仅标方位，不表示可通行。";
    }
    const int side=b.east-b.west+1, col=(*x-b.west)*5/side, row=(*z-b.north)*5/side;
    out+="\n你在界内。俯视分区（● 是你所在的区域，不代表单格）：";
    for(int r=0;r<5;++r) {
        out+='\n';
        for(int c=0;c<5;++c) out+=(r==row && c==col)?"●":"□";
    }
    const std::array<int,4> d{*z-b.north,b.east-*x,b.south-*z,*x-b.west};
    const auto least=std::min_element(d.begin(),d.end());
    constexpr std::array<const char*,4> names{"北","东","南","西"};
    out+="\n距最近的"+std::string(names[least-d.begin()])+"边界格 "+std::to_string(*least)+" 格";
    return out+(*least==0?"（你正站在界内的边线上）。":"；越过边界格才算出界。");
}
inline const char* permissions(int role) noexcept {
    if(role==3) return "庄主：可管理本宅地成员。扩建需另行满足条件，查看地图不预留或扣费。";
    if(role==2) return "共同管理：可建造、操作箱柜、邀请新建造者；不能撤销或提权其他成员。";
    if(role==1) return "受托建造：可建造；不含箱柜、成员管理和扩建权限。";
    return "访客：无权查看未授权宅地边界或成员。";
}
} // namespace eternal::adapter::private_land_map
