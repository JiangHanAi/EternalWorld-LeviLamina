#pragma once
#include "mc/world/actor/player/Player.h"
#include <string>
#include <optional>
#include <vector>
#include <functional>
namespace ll::form{
using FormCancelReason=std::optional<int>;
struct SimpleForm{
    static inline std::vector<std::string> last{};
    static inline std::function<void(Player&,int,FormCancelReason)> callback{};
    std::vector<std::string> labels;
    SimpleForm(std::string, std::string){}
    void appendButton(std::string label,std::string={},std::string={}){labels.push_back(label);}
    template<class F> void sendTo(Player&,F f){last=labels;callback=f;}
};}
