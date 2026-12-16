#pragma once
#include "ll/api/mod/NativeMod.h"
#include "runtime/Host.hpp"
#include "native/LLAdapter.hpp"
#include <atomic>

namespace eternal::adapter {
class HostMod final {
public:
    static HostMod& getInstance();
    HostMod();
    bool load();
    bool enable();
    bool disable();
    void finishServerStop() noexcept;
private:
    ll::mod::NativeMod& self_;
    eternal::host::Host host_;
    std::unique_ptr<LLAdapter> native_;
    bool firstEnableThreadBound_ = false;
    bool handbookCommandRegistered_ = false;
    bool presentationCommandRegistered_ = false;
    std::atomic_bool stopDeferred_ = false;
};
}
