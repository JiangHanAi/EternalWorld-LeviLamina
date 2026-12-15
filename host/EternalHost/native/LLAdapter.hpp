#pragma once
#include "runtime/Host.hpp"
#include <memory>

namespace eternal::adapter {
// Engine hooks consume scoped policy services using live authenticated identity;
// player and asset authority stays inside Core.
class LLAdapter final {
public:
    LLAdapter(eternal::host::Host&, eternal::host::LogSink, std::filesystem::path modDirectory);
    ~LLAdapter();
    LLAdapter(const LLAdapter&) = delete;
    LLAdapter& operator=(const LLAdapter&) = delete;
    bool enable();
    void disable() noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
