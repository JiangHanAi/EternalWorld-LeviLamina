#pragma once
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace eternal::life {
constexpr std::int64_t msPerDay = 86400000;
enum class Status { Ok, Invalid, Conflict, StorageError };
enum class Period { Daily = 1, Weekly = 2, Event = 3 };
enum class CheckinState { Unrequested, AwaitingSettlement, Settled };
enum class FriendAction { Code=1, Rotate, Request, Accept, Reject, Withdraw, Remove, Block, Unblock, Hide };
enum class FriendStatus { Ok, Invalid, Unavailable, Conflict, Limit, StorageError };
struct FriendResult {
    FriendStatus status{FriendStatus::StorageError};
    std::int64_t id{};
    std::string code; // Only returned for the caller's own Code / Rotate.
};
struct FriendPage {
    FriendStatus status{FriendStatus::StorageError};
    bool hidden{};
    std::vector<std::int64_t> incoming, outgoing, connected, blocked;
};

struct Cycle {
    std::int64_t day{}, week{};
};
Cycle shanghaiCycle(std::int64_t unixMs) noexcept;

struct Title {
    std::string_view name;
    std::int64_t reputation, costMinor;
};
std::span<const Title> titles() noexcept;
unsigned friendCapacity(std::int64_t reputation) noexcept;

struct Checkin {
    Status status{Status::StorageError};
    CheckinState state{CheckinState::Unrequested};
    bool replayed{};
};
struct PlayerSummary {
    Status status{Status::StorageError};
    bool welcomeAcknowledged{}, starterPending{};
    CheckinState checkin{CheckinState::Unrequested};
    std::int64_t xpEarned{}, lifetimeCheckins{}, streak{};
};
struct TaskProgress {
    std::string definitionKey;
    std::int64_t revision{}, target{}, done{};
    Period period{};
};
struct ProgressPage {
    Status status{Status::StorageError};
    std::vector<TaskProgress> tasks;
};

// Internal-only contract for a future trusted Host bridge and Content publication.
// Never construct from /invoke arguments, inventory totals or an untrusted event.
struct VerifiedProgress {
    std::string player;
    std::int64_t xpGained{}; // XP actually received from the engine; spending is not a change.
    std::string definitionKey; // Empty for XP-only deltas.
    std::int64_t definitionRevision{}, target{}, units{}, cycle{};
    Period period{Period::Daily};
};
class Life final {
public:
    explicit Life(const std::string& dbPath);
    ~Life();
    Life(const Life&) = delete;
    Life& operator=(const Life&) = delete;
    // Host-only onboarding signal. Existing/migrated players pass created=false.
    Status recordVerifiedJoin(std::string_view player, bool created, std::int64_t now);
    Status acknowledgeWelcome(std::string_view player, std::int64_t now);
    PlayerSummary summary(std::string_view player, std::int64_t now) const;
    Checkin requestCheckin(std::string_view player, std::int64_t now);
    // Uses days in the server's current UTC+8/04:00 cycle; no deduction or reward.
    Status canRequestMakeup(std::string_view player, unsigned daysAgo, std::int64_t now) const;
    // Only the Core-authenticated route supplies the actor and current, independently
    // derived capacity. Operand never supplies actor identity or reputation.
    FriendResult friendsAct(std::string_view player, std::string_view requestKey, FriendAction action,
                            std::string_view operand, unsigned capacity, std::int64_t now);
    FriendPage friends(std::string_view player) const;
    ProgressPage currentTasks(std::string_view player, std::int64_t now) const;
    // Worker commits a bounded verified batch, not one write per game action.
    // The same key + bytes replays; a changed payload is a permanent conflict.
    // Neither this method nor a progress threshold issues currency/items/XP.
    Status applyVerifiedBatch(std::string_view key, std::span<const VerifiedProgress> progress);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace eternal::life
