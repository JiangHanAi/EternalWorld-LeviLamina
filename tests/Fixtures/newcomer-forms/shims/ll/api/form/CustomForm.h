#pragma once
#include "SimpleForm.h"
#include <map>
#include <variant>
namespace ll::form{
using CustomFormResult=std::optional<std::map<std::string,std::variant<std::string,bool>>>;
struct CustomForm{
    CustomForm(std::string){}
    void appendInput(std::string,std::string){}
    void setSubmitButton(std::string){}
    template<class F> void sendTo(Player&,F){}
};}
