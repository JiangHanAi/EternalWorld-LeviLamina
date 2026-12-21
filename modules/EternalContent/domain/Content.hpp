#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace eternal::content {
enum class Kind : std::uint32_t { Notice = 1, Rule = 2, Guide = 3, Changelog = 4, Activity = 5 };
enum class Status { Ok, Invalid, NotFound, Conflict, Busy, StorageError };
enum class Action : std::uint32_t { Draft = 1, Publish = 2, Withdraw = 3 };
inline constexpr std::size_t maxKey = 48, maxTitle = 120, maxBody = 1350, maxReason = 180;
struct Record {
    Kind kind{};
    std::string key;
    std::int64_t version{};
    std::string title, body;
    std::int64_t publishedAt{};
};
// These values are persistent and map directly to the Commissions SDK.
enum class CommissionPeriod : std::uint32_t { Daily = 1, Weekly = 2, Event = 3 };
enum class CommissionEvent : std::uint32_t {
    NaturalLogBroken = 1, NaturalIronOreMined = 2, HostileMobDefeated = 3,
    OverworldDistanceTravelled = 4, MatureCropHarvested = 5
};
struct Commission {
    CommissionPeriod period{};
    CommissionEvent event{};
    std::int64_t goal{}, startsAt{}, endsAt{};
    bool operator==(const Commission&) const = default;
};
// Storage/wire ceilings, not awards or approved Core budgets. No term is
// created unless a ContentManage operator explicitly supplies its amounts.
inline constexpr std::int64_t commissionCoinLimit=1000000, commissionXpLimit=2147483647,
                              commissionReputationLimit=10000;
struct CommissionReward {
    std::int64_t coinMinor{}, xp{}, reputation{};
    bool operator==(const CommissionReward&) const=default;
};
constexpr bool validCommissionReward(const CommissionReward& reward) {
    return reward.coinMinor>=0 && reward.coinMinor<=commissionCoinLimit &&
           reward.xp>=0 && reward.xp<=commissionXpLimit &&
           reward.reputation>=0 && reward.reputation<=commissionReputationLimit &&
           (reward.coinMinor || reward.xp || reward.reputation);
}
struct CommissionRecord {
    Record content;
    Commission definition;
    std::optional<CommissionReward> reward{};
};
constexpr bool commissionKey(std::string_view key) {
    return key.size()>11 && key.starts_with("commission-");
}
constexpr bool validPeriod(CommissionPeriod period) {
    return period == CommissionPeriod::Daily || period == CommissionPeriod::Weekly ||
           period == CommissionPeriod::Event;
}
bool validCommission(const Commission &definition);
struct NoticeFence {
    // The marker may belong to a different item. Bind the reviewed publication
    // separately so a shared audit frontier cannot authorize other revisions.
    std::int64_t sequence{};
    std::string actor, request;
    Kind kind{};
    std::string key;
    std::int64_t version{};
};
struct CommissionRollover {
    std::string_view sourceKey;
    std::int64_t sourceVersion{};
    std::int64_t startsAt{};
};
struct Write {
    Action action{};
    Kind kind{};
    std::string_view key, actor, request, reason;
    // Draft: expected latest revision. Publish/Withdraw: expected live revision.
    std::int64_t expected{};
    std::int64_t version{}; // Publish/Withdraw only.
    std::string_view title, body;
    std::int64_t atMs{};
    std::optional<Commission> commission{};
    // Used only by interactive withdrawal. A republish of the same revision
    // after review must not be mistaken for the reviewed publication.
    std::optional<NoticeFence> noticeFence{};
    // Only a create-only structured draft, copied from an exact release.
    std::optional<CommissionRollover> rollover{};
    std::optional<CommissionReward> reward{};
};
struct Result {
    Status status{Status::Invalid};
    std::int64_t version{};
    bool replayed{};
};
constexpr bool validKind(Kind kind) {
    return kind == Kind::Notice || kind == Kind::Rule || kind == Kind::Guide ||
           kind == Kind::Changelog || kind == Kind::Activity;
}
bool validKey(Kind kind, std::string_view value);
bool validText(std::string_view value, std::size_t maximum, bool allowNewline = false);
struct NoticeSnapshot {
    std::optional<Record> latest;
    std::int64_t published{};
};
struct NoticeWithdrawalReview { Record released; NoticeFence fence; };
inline constexpr std::size_t noticeAuditPageSize=6;
struct NoticeAuditEvent {
    std::int64_t sequence{}, version{}, before{}, atMs{};
    Action action{};
    std::string actor, request;
};
struct NoticeAuditPage {
    std::int64_t next{};
    std::vector<NoticeAuditEvent> events;
};
struct NoticeAuditDetail {
    NoticeAuditEvent event;
    std::string title, body, reason;
};
enum class TicketState : unsigned { Invalid, Registered, Already, PersonLimit, Full, Busy, Error };
struct TicketResult { TicketState state{TicketState::Invalid}; std::string key; std::int64_t version{}; };
struct TicketReceipt {std::string key;std::int64_t version{},seats{},lastAt{};};

class Content {
  public:
    explicit Content(const std::string &filename);
    ~Content();
    Content(const Content &) = delete;
    Content &operator=(const Content &) = delete;

    // Caller is the authorized Content command service, never an untrusted player.
    Result change(const Write &write);
    std::optional<Record> latest(Kind kind, std::string_view key) const;
    NoticeSnapshot editorialSnapshot(Kind, std::string_view key) const;
    NoticeSnapshot noticeSnapshot() const {return editorialSnapshot(Kind::Notice,"current");}
    std::optional<NoticeWithdrawalReview> editorialWithdrawalReview(Kind, std::string_view key) const;
    std::optional<NoticeWithdrawalReview> noticeWithdrawalReview() const {
        return editorialWithdrawalReview(Kind::Notice,"current");
    }
    // Private editorial reads. Caller MUST revalidate ContentManage first.
    NoticeAuditPage editorialAuditPage(Kind, std::string_view key, std::int64_t before) const;
    std::optional<NoticeAuditDetail> editorialAuditDetail(Kind, std::string_view key,
                                        std::string_view actor, std::string_view request) const;
    NoticeAuditPage noticeAuditPage(std::int64_t before) const {
        return editorialAuditPage(Kind::Notice,"current",before);
    }
    std::optional<NoticeAuditDetail> noticeAuditDetail(std::string_view actor,
                                                      std::string_view request) const {
        return editorialAuditDetail(Kind::Notice,"current",actor,request);
    }
    std::optional<Record> published(Kind kind, std::string_view key) const;
    std::vector<Record> listPublished(Kind kind, std::string_view after, std::size_t count) const;
    std::optional<CommissionRecord> latestCommission(std::string_view key) const;
    std::optional<CommissionRecord> activeCommission(std::string_view key, std::int64_t nowMs) const;
    std::vector<CommissionRecord> listActiveCommissions(CommissionPeriod period, std::string_view after,
                                                        std::size_t count, std::int64_t nowMs) const;
    Status issueTicket(std::string_view key,std::int64_t version,std::int64_t starts,std::int64_t ends,
                       std::int64_t total,std::int64_t perPerson,std::string_view digest,
                       std::string_view authorizedIssuer,std::int64_t now);
    TicketResult useTicket(std::string_view authenticatedPlayer,std::string_view digest,std::int64_t now);
    std::vector<TicketReceipt> myTickets(std::string_view authenticatedPlayer) const;
    // Only previously published versions are visible here; never expose a draft.
    std::optional<CommissionRecord> releasedCommission(std::string_view key, std::int64_t version) const;
    std::optional<CommissionReward> releasedCommissionReward(std::string_view key,std::int64_t version) const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
