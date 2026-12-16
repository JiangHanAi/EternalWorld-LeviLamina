#pragma once
#include "TravelValidation.hpp"

namespace eternal::adapter {
class WorldRemainsValidation;
// Isolated, native-tick-driven observation only. This type deliberately has
// no removal, merge, spawn, inventory or cleanup execution operation.
class WorldCleanupPreview final {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    WorldCleanupPreview();
    ~WorldCleanupPreview();
    WorldCleanupPreview(const WorldCleanupPreview&)=delete;
    WorldCleanupPreview& operator=(const WorldCleanupPreview&)=delete;
    void enable(eternal::host::Host&,eternal::host::LogSink,const std::filesystem::path& mod,
                const std::filesystem::path& storage,Level&,std::string_view rawStorage,
                std::string_view exactInstance,TravelValidation::Resolve) noexcept;
    void disable() noexcept;
    void onTick(Level&,const WorldRemainsValidation&) noexcept;
};
}
