#pragma once

#include "ll/api/command/CommandHandle.h"
#include "ll/api/command/CommandRegistrar.h"
#include "ll/api/service/Bedrock.h"
#include "mc/server/commands/CommandRegistry.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>

namespace eternal::adapter::mobile_menu {
inline constexpr std::string_view primary="eternalmenu";
inline constexpr std::array<std::string_view,2> shortcuts{"cd","menu"};

inline bool sameName(std::string_view left,std::string_view right) noexcept {
    const auto fold=[](char c) {return c>='A' && c<='Z' ? static_cast<char>(c-'A'+'a') : c;};
    return left.size()==right.size() && std::equal(left.begin(),left.end(),right.begin(),
        [&](char a,char b) {return fold(a)==fold(b);});
}

// Read only, from the exact registry used by the server registrar. A
// disabled signature or one end of an alias also reserves the name.
inline bool vacant(CommandRegistry& registry,const std::string& name) {
    // All three candidates are bare, lowercase ASCII literals. Refuse command
    // lines, prefixes and arguments before checking signatures and alias ends.
    if (name.empty() || !std::all_of(name.begin(),name.end(),[](char c){return c>='a'&&c<='z';}) ||
        registry.findCommand(name)) return false;
    if (std::any_of(registry.mSignatures.begin(),registry.mSignatures.end(),[&](const auto& pair) {
        return sameName(pair.first,name);
    })) return false;
    return std::none_of(registry.mAliases.begin(),registry.mAliases.end(),[&](const auto& pair) {
        return sameName(pair.first,name) || sameName(pair.second,name);
    });
}

struct Registered { bool entry{}; std::array<bool,2> alias{}; };
template<class Callback>
Registered registerAvailable(Callback&& callback,bool enableShortcuts=true) {
    Registered result{};
    auto server=ll::service::getCommandRegistry(false);
    const auto mod=ll::mod::NativeMod::current();
    const std::string name(primary);
    if (!server || !mod || !vacant(*server,name)) return result;
    auto& handle=ll::command::CommandRegistrar::getServerInstance().getOrCreateCommand(
        name,"永恒世界：移动端快捷菜单",CommandPermissionLevel::Any,CommandFlagValue::NotCheat,mod);
    handle.overload(mod).execute(std::forward<Callback>(callback));
    result.entry=true;
    if (!enableShortcuts) return result;
    for (std::size_t i=0;i<shortcuts.size();++i) {
        const std::string alias(shortcuts[i]);
        if (!vacant(*server,alias)) continue;
        // The pinned handle independently skips already resolved commands.
        // Do not alter the aliases map directly, and do not alias /ecore.
        handle.alias(alias);
        result.alias[i]=std::any_of(server->mAliases.begin(),server->mAliases.end(),[&](const auto& pair) {
            return (pair.first==alias && pair.second==name) || (pair.first==name && pair.second==alias);
        });
    }
    return result;
}
} // namespace eternal::adapter::mobile_menu
