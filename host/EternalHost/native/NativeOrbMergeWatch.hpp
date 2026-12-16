#pragma once
#include "runtime/Host.hpp"
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>

class AABB;
class Level;
namespace eternal::adapter {
// Observes only native try-merge return values. Counts are process-local
// invocations, not a count of XP, removed entities, or distinct source IDs.
class NativeOrbMergeWatch final {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    struct Counts { std::uint64_t attempts{},reportedTrue{}; bool saturated{}; };
    NativeOrbMergeWatch();
    ~NativeOrbMergeWatch();
    NativeOrbMergeWatch(const NativeOrbMergeWatch&)=delete;
    NativeOrbMergeWatch& operator=(const NativeOrbMergeWatch&)=delete;
    void enable(eternal::host::Host&,eternal::host::LogSink,Level&,std::string_view raw,int dimension,const AABB&) noexcept;
    void disable() noexcept;
    std::optional<Counts> read(Level&) const noexcept;
};
}
