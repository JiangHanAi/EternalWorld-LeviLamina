// Included after Content::Impl so all ticket operations use the same private connection
// and BEGIN IMMEDIATE serialization as editorial publication. No asset is issued.
namespace {
bool ticketDigest(std::string_view value) {
    return value.size()==64 && value.find_first_not_of("0123456789abcdef")==value.npos;
}
std::int64_t liveTicketPublication(sqlite3* db,std::string_view key,std::int64_t version) {
    if (revision(db,Kind::Activity,key,true)!=version) return 0;
    Statement q(db,"SELECT count(*) FROM publication_audit WHERE action=2 AND kind=5 AND key=? AND version=?");
    q.text(1,key); q.number(2,version); return q.row()?q.number(0):0;
}
}

Status Content::issueTicket(std::string_view key,std::int64_t version,std::int64_t start,std::int64_t end,
        std::int64_t total,std::int64_t perPerson,std::string_view digest,std::string_view issuer,std::int64_t now) {
    if (!validId(issuer)||!validKey(Kind::Activity,key)||commissionKey(key)||!ticketDigest(digest)||
        version<=0||start<0||end<=start||now<0||end<=now||end-start>31LL*86400000||
        total<1||total>4096||perPerson<1||perPerson>8||perPerson>total) return Status::Invalid;
    std::lock_guard lock(impl_->mutex); auto* db=impl_->db;
    try {
        Transaction tx(db);
        const auto seq=liveTicketPublication(db,key,version); if(!seq)return Status::NotFound;
        Statement setup(db,"INSERT INTO event_ticket_campaigns(eventKey,version,publicationNo,startsAt,expiresAt,totalCap,personCap) "
                           "VALUES(?,?,?,?,?,?,?) ON CONFLICT(eventKey,version) DO NOTHING");
        setup.text(1,key);setup.number(2,version);setup.number(3,seq);setup.number(4,start);setup.number(5,end);
        setup.number(6,total);setup.number(7,perPerson);setup.done();
        Statement rule(db,"SELECT publicationNo,startsAt,expiresAt,totalCap,personCap FROM event_ticket_campaigns WHERE eventKey=? AND version=?");
        rule.text(1,key);rule.number(2,version);
        if(!rule.row()||rule.number(0)!=seq||rule.number(1)!=start||rule.number(2)!=end||
           rule.number(3)!=total||rule.number(4)!=perPerson)return Status::Conflict;
        Statement existing(db,"SELECT eventKey,version FROM event_ticket_codes WHERE digest=?");
        existing.text(1,digest);
        if(existing.row()){
            if(existing.text(0)!=key||existing.number(1)!=version)return Status::Conflict;
            tx.commit();return Status::Ok;
        }
        Statement count(db,"SELECT count(*) FROM event_ticket_codes WHERE eventKey=? AND version=?");
        count.text(1,key);count.number(2,version);if(!count.row()||count.number(0)>=128)return Status::Conflict;
        Statement add(db,"INSERT INTO event_ticket_codes(digest,eventKey,version,issuer,issuedAt) VALUES(?,?,?,?,?)");
        add.text(1,digest);add.text(2,key);add.number(3,version);add.text(4,issuer);add.number(5,now);add.done();
        tx.commit();return Status::Ok;
    } catch(const SqlError& e){return (e.code==SQLITE_BUSY||e.code==SQLITE_LOCKED)?Status::Busy:Status::StorageError;}
      catch(...){return Status::StorageError;}
}
TicketResult Content::useTicket(std::string_view player,std::string_view digest,std::int64_t now) {
    if(!validId(player)||!ticketDigest(digest)||now<0)return {};
    std::lock_guard lock(impl_->mutex);auto* db=impl_->db;
    try{
        Transaction tx(db);
        Statement rule(db,"SELECT c.eventKey,c.version,c.publicationNo,c.startsAt,c.expiresAt,c.personCap,c.totalCap "
                          "FROM event_ticket_codes k JOIN event_ticket_campaigns c USING(eventKey,version) WHERE k.digest=?");
        rule.text(1,digest);if(!rule.row())return {};
        const auto key=rule.text(0);const auto version=rule.number(1);
        Statement prior(db,"SELECT 1 FROM event_ticket_entries WHERE digest=? AND player=?");
        prior.text(1,digest);prior.text(2,player);
        if(prior.row()){tx.commit();return {TicketState::Already,key,version};}
        if(now<rule.number(3)||now>=rule.number(4)||liveTicketPublication(db,key,version)!=rule.number(2))return {};
        Statement used(db,"SELECT count(*),count(CASE WHEN e.player=? THEN 1 END) FROM event_ticket_entries e "
                          "JOIN event_ticket_codes k USING(digest) WHERE k.eventKey=? AND k.version=?");
        used.text(1,player); used.text(2,key);used.number(3,version);if(!used.row())return {TicketState::Error,{},0};
        if(used.number(1)>=rule.number(5))return {TicketState::PersonLimit,{},0};
        if(used.number(0)>=rule.number(6))return {TicketState::Full,{},0};
        Statement put(db,"INSERT INTO event_ticket_entries(digest,player,claimedAt) VALUES(?,?,?)");
        put.text(1,digest);put.text(2,player);put.number(3,now);put.done();
        tx.commit();return {TicketState::Registered,key,version};
    } catch(const SqlError& e){return {(e.code==SQLITE_BUSY||e.code==SQLITE_LOCKED)?TicketState::Busy:TicketState::Error,{},0};}
      catch(...){return {TicketState::Error,{},0};}
}
std::vector<TicketReceipt> Content::myTickets(std::string_view player) const {
    if(!validId(player))return {};
    std::lock_guard lock(impl_->mutex);auto* db=impl_->db;
    Statement q(db,"SELECT k.eventKey,k.version,count(*),max(e.claimedAt) FROM event_ticket_entries e "
                   "JOIN event_ticket_codes k USING(digest) WHERE e.player=? GROUP BY k.eventKey,k.version "
                   "ORDER BY max(e.claimedAt) DESC,k.eventKey,k.version LIMIT 8");
    q.text(1,player);std::vector<TicketReceipt> rows;
    while(q.row())rows.push_back({q.text(0),q.number(1),q.number(2),q.number(3)});
    return rows;
}
