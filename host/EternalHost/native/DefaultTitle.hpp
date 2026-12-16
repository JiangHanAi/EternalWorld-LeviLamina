#pragma once

#include "PresentationOverlay.hpp"
#include "EternalSDK/Life/native_default_title_abi.h"
#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace eternal::adapter::presentation {
// Input originates in the authenticated Life route, never a client nickname or form value.
inline std::optional<std::string> titleLine(Host& host,std::string_view displayName,
                                            std::string_view title) noexcept {
    if (!host.onBoundThread() || !host.isDispatching() || displayName.empty() || displayName.size()>96 ||
        title.empty() || title.size()>95) return {};
    try {
        const auto* renderer=readApi(host);
        if (!renderer) return {};
        const EpPlayerView snapshot{sizeof(snapshot),EM_STRUCT_VERSION,now(),view(displayName),view(title),
            0,0,0,0,EP_NAMEPLATE,EP_FIELD_TITLE,0,0,0};
        Json model;
        if (readObject([&](EpJsonBuffer* out){return renderer->player(&snapshot,out);},model)!=EM_OK ||
            model.value("surface",0u)!=EP_NAMEPLATE) return {};
        const auto& lines=model.at("lines");
        if (!lines.is_array() || lines.size()!=1 || !lines.front().is_string()) return {};
        auto line=label(Json{{"text",lines.front()}},"text",194);
        if (line!="["+std::string(title)+"] "+std::string(displayName)) return {};
        return line;
    } catch (...) {return {};}
}

// Called only after the private profile's same-session identity check.
// Neither provider nor player identity is retained across form callbacks.
inline std::optional<std::string> defaultTitleLine(Host& host,EcPlayerId self,
                                                   std::string_view displayName) noexcept {
    if (!host.onBoundThread() || !host.isDispatching() || (!self.low && !self.high) ||
        displayName.empty() || displayName.size()>96) return {};
    try {
        const EmServiceRequest request{sizeof(request),EM_STRUCT_VERSION,
            view(EL_DEFAULT_TITLE_SERVICE),EL_DEFAULT_TITLE_MAJOR,EL_DEFAULT_TITLE_MINOR,0,0};
        EmServiceReference ref{sizeof(ref),EM_STRUCT_VERSION};
        if (host.queryService(request,ref)!=EM_OK || !ref.table ||
            ref.struct_size!=sizeof(ref) || ref.struct_version!=EM_STRUCT_VERSION || !ref.generation || ref.reserved ||
            ref.table_size<sizeof(ElDefaultTitleApi) || ref.api_major!=EL_DEFAULT_TITLE_MAJOR)
            return {};
        const auto* life=static_cast<const ElDefaultTitleApi*>(ref.table);
        if (life->struct_size<sizeof(*life) || life->struct_size>ref.table_size ||
            life->struct_version!=EL_DEFAULT_TITLE_VERSION || life->api_major!=ref.api_major ||
            life->api_minor!=ref.api_minor || !life->read) return {};
        ElDefaultTitle owned{sizeof(owned),EL_DEFAULT_TITLE_VERSION};
        if (life->read(self,&owned)!=EC_OK || owned.struct_size!=sizeof(owned) ||
            owned.struct_version!=EL_DEFAULT_TITLE_VERSION) return {};
        const auto end=std::find(owned.name,owned.name+sizeof(owned.name),'\0');
        if (end==owned.name || end==owned.name+sizeof(owned.name)) return {};
        return titleLine(host,displayName,{owned.name,static_cast<std::size_t>(end-owned.name)});
    } catch (...) {return {};}
}
} // namespace eternal::adapter::presentation
