#pragma once
#include "TravelValidation.hpp"

class ItemActor;

namespace eternal::adapter {
// Isolated, original-native-entity pickup protection only. This never owns
// storage, changes drops, creates graves, or keeps an item from despawning.
class WorldRemainsValidation final {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    WorldRemainsValidation();
    ~WorldRemainsValidation();
    WorldRemainsValidation(const WorldRemainsValidation&)=delete;
    WorldRemainsValidation& operator=(const WorldRemainsValidation&)=delete;
    void enable(eternal::host::Host&,eternal::host::LogSink,Level&,std::string_view rawStorage,
                TravelValidation::Resolve) noexcept;
    void disable() noexcept;
    void onTick(Level&) noexcept;
    enum class CleanupEvidence { NotTracked, ExactOriginal, ChangedOrUnresolved };
    // Read-only exclusion. NotTracked is deliberately not removal authority.
    CleanupEvidence cleanupEvidence(ItemActor&) const noexcept;
};
}
