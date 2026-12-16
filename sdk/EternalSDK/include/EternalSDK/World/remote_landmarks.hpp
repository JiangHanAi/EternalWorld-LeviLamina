#pragma once
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
namespace eternal::sdk {
struct RemoteLandmarkRule {
    std::string key;
    std::int64_t revision{},minor{};
    std::int32_t x{},y{},z{};
    bool operator==(const RemoteLandmarkRule&) const=default;
};
inline bool remoteLandmarkKey(std::string_view s) {
    if(s.empty()||s.size()>32||s.front()<'a'||s.front()>'z'||
       s.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-")!=s.npos)return false;
    constexpr std::array<std::string_view,14> reserved{
        "spawn","bank","inn","station","commissions","commission","market","hub","home","return","roam",
        "notice","arena","farm"};
    return std::find(reserved.begin(),reserved.end(),s)==reserved.end();
}
inline bool remoteLandmarkId(std::string_view v) {
    return v.size()==32&&v.find_first_not_of("0123456789abcdef")==v.npos&&v.find_first_not_of('0')!=v.npos;
}
template<class T> bool remoteLandmarkNumber(std::string_view text,T& out) {
    if(text.empty()||text.size()>20)return false;
    const auto p=std::from_chars(text.data(),text.data()+text.size(),out);
    return p.ec==std::errc{}&&p.ptr==text.data()+text.size()&&std::to_string(out)==text;
}
inline bool validRemoteLandmark(const RemoteLandmarkRule& r) {
    return remoteLandmarkKey(r.key)&&r.revision>0&&r.minor>0&&r.minor<=1000000000&&
        r.x>=-1048573&&r.x<=1048573&&r.z>=-1048573&&r.z<=1048573&&r.y>=-2048&&r.y<2048;
}
struct RemoteLandmarkPolicy {
    std::string world;
    std::vector<RemoteLandmarkRule> rules;
};
inline std::optional<RemoteLandmarkPolicy> readRemoteLandmarks(std::istream& stream) {
    // Strict ASCII TSV, bounded whole-file read, no aliases/defaults or duplicate destinations.
    std::array<char,8193> data{};
    stream.read(data.data(),static_cast<std::streamsize>(data.size()));
    if(stream.bad()||!stream.eof()||stream.gcount()<35||stream.gcount()>8192)return {};
    std::string_view rest(data.data(),static_cast<std::size_t>(stream.gcount()));
    const auto row=[&] {
        const auto end=rest.find('\n');
        auto v=rest.substr(0,end);
        rest=end==v.npos?std::string_view{}:rest.substr(end+1);
        if(v.ends_with('\r'))v.remove_suffix(1);
        return v;
    };
    const auto header=row();
    if(!header.starts_with("v1\t")||!remoteLandmarkId(header.substr(3)))return {};
    RemoteLandmarkPolicy out{std::string(header.substr(3)),{}};
    while(!rest.empty()) {
        auto line=row();
        std::array<std::string_view,6> cells{};
        for(std::size_t i=0;i<cells.size();++i) {
            const auto sep=line.find('\t');
            if((sep==line.npos)!=(i+1==cells.size()))return {};
            cells[i]=line.substr(0,sep);
            if(sep!=line.npos)line.remove_prefix(sep+1);
        }
        RemoteLandmarkRule rule{std::string(cells[0])};
        if(out.rules.size()>=64||!remoteLandmarkNumber(cells[1],rule.revision)||
           !remoteLandmarkNumber(cells[2],rule.x)||!remoteLandmarkNumber(cells[3],rule.y)||
           !remoteLandmarkNumber(cells[4],rule.z)||!remoteLandmarkNumber(cells[5],rule.minor)||
           !validRemoteLandmark(rule)||std::any_of(out.rules.begin(),out.rules.end(),[&](const auto& old){
               return old.key==rule.key||(old.x==rule.x&&old.y==rule.y&&old.z==rule.z);
           }))return {};
        out.rules.push_back(std::move(rule));
    }
    return out;
}
}
