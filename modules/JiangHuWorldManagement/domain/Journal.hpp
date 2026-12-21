#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct sqlite3;

namespace eternal::management {
using Number = std::int64_t;
struct Case {
    Number id{};
    std::string requester, player, kind;
    Number delta{};
    std::string reason;
    Number openedAt{};
    std::string state;
};
struct Event {
    std::string actor, requestId, verb, reason;
    Number time{};
};
struct Change {
    Number id{};
    std::string state;
    bool replay{};
};
inline constexpr Number healthCountCap=100;
struct QueueHealth {
    Number pendingCases{}, warningReviews{}, unmirroredEvents{};
};
struct AuditMirrorBatch {
    Number appended{};
    bool caughtUp{};
};
enum class Fault { Invalid, Forbidden, Missing, Conflict, Busy, Storage, TriageUnavailable };
enum class Inbox { Personal, Pending, Alerts, Decisions };

// Private to this DLL. Only server-thread callbacks use this instance.
// Roles are freshly obtained at the boundary and never stored in this database.
class Journal final {
    sqlite3* db_{};
    std::filesystem::path log_;
    bool triageAvailable_{};
public:
    explicit Journal(const std::filesystem::path& directory);
    ~Journal();
    Journal(const Journal&)=delete;
    Journal& operator=(const Journal&)=delete;

    Case get(Number id) const;
    std::vector<Case> inbox(Inbox view, std::string_view subject, Number before, uint32_t limit=8) const;
    std::string history(Number id,std::string_view viewer) const;
    Number latestEvent(Number id) const;
    QueueHealth queueHealth() const;
    Change open(const Event& event, std::string_view target, std::string_view kind, Number delta);
    Change transition(const Event& event, Number id, std::string_view expectedState,
                      std::optional<Number> expectedEvent={});
    Change recordTriage(const Event& event,Number id,std::string_view expectedState);
    // The DB decision is authoritative. Append one bounded batch from the
    // committed cursor. A crash can repeat a line, never an approval.
    // Failure reports no progress, while a successful batch can leave backlog.
    std::optional<AuditMirrorBatch> flushAudit() noexcept;
};

bool validReason(std::string_view reason);
bool validKind(std::string_view kind, Number delta);
} // namespace eternal::management
