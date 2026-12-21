// The only mutation entry for players is a Host-only, authenticated form.
// The Core editor route can register digests but cannot redeem on a player's behalf.
EcStatus issueTicketCommand(std::string_view args,const EcPhase2Invocation& call,EcUtf8Buffer& out) {
    const auto key=token(args);
    std::int64_t v{},start{},end{},total{},person{};
    if(!integer(token(args),v)||!integer(token(args),start)||!integer(token(args),end)||
       !integer(token(args),total)||!integer(token(args),person))return EC_INVALID_ARGUMENT;
    const auto digest=token(args);if(!args.empty())return EC_INVALID_ARGUMENT;
    const auto result=store->issueTicket(key,v,start,end,total,person,digest,hex(call.subject),nowMs());
    if(result==Status::Ok)return reply(out,"活动报名规则已登记；没有发放资产。");
    if(result==Status::Conflict)return reply(out,"同一公开版本的规则不能覆盖，也不能重用其他活动的券。",EC_CONFLICT);
    if(result==Status::NotFound)return reply(out,"请先发布该普通活动的确切版本。",EC_NOT_FOUND);
    if(result==Status::Invalid)return reply(out,"活动键、时间窗、限额或摘要无效。",EC_INVALID_ARGUMENT);
    return result==Status::Busy?EC_PENDING:EC_STORAGE_FAILURE;
}
EmStatus EM_CALL useEventTicket(EcPlayerId actor,EmUtf8View digest,uint32_t* state,EwTicketRow* out) noexcept {
    if(!enabled||!store)return EM_NOT_READY;
    if((!actor.low&&!actor.high)||!state||!out||!digest.data||digest.length!=64||digest.reserved)return EM_INVALID_ARGUMENT;
    try {
        *state=EW_TICKET_ERROR; *out={};
        auto r=store->useTicket(hex(actor),str(digest),nowMs());
        *state=static_cast<uint32_t>(r.state);
        if(r.key.size()>=sizeof(out->key))return EM_INTERNAL_ERROR;
        std::memcpy(out->key,r.key.data(),r.key.size());out->version=static_cast<uint64_t>(r.version);
        return EM_OK;
    } catch(...){return EM_INTERNAL_ERROR;}
}
EmStatus EM_CALL readEventTickets(EcPlayerId actor,EwTicketRow* out,uint32_t cap,uint32_t* count) noexcept {
    if(!enabled||!store)return EM_NOT_READY;
    if((!actor.low&&!actor.high)||!out||!count||cap!=EW_EVENT_TICKET_ROWS)return EM_INVALID_ARGUMENT;
    try{
        *count=0;const auto items=store->myTickets(hex(actor));
        if(items.size()>cap)return EM_INTERNAL_ERROR;
        for(auto& item:items){auto& row=out[*count];row={};
            if(item.key.size()>=sizeof(row.key)||item.seats<1||item.version<1)return EM_INTERNAL_ERROR;
            std::memcpy(row.key,item.key.data(),item.key.size());row.version=item.version;row.seats=item.seats;++*count;
        }
        return EM_OK;
    }catch(...){return EM_INTERNAL_ERROR;}
}
constexpr EwEventTicketApi eventTicketApi{sizeof(EwEventTicketApi),EM_STRUCT_VERSION,1,0,useEventTicket,readEventTickets};
static_assert(static_cast<uint32_t>(TicketState::Already)==EW_TICKET_ALREADY && static_cast<uint32_t>(TicketState::Error)==EW_TICKET_ERROR);
