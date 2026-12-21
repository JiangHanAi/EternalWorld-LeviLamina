    // These are Host-trusted calls with synthetic authenticated actors, not an in-game UI test.
    const auto passRef=service(host,EW_EVENT_TICKET_SERVICE);
    check(passRef.table_size==sizeof(EwEventTicketApi),"Event pass ABI size");
    const auto& pass=*static_cast<const EwEventTicketApi*>(passRef.table);
    std::array<EwTicketRow,EW_EVENT_TICKET_ROWS> ticketRows{};uint32_t ticketCount{};
    check(pass.mine({},ticketRows.data(),static_cast<uint32_t>(ticketRows.size()),&ticketCount)==EM_INVALID_ARGUMENT,
          "Event pass accepted an empty principal");
    const std::string tokenDigest(64,'c');
    command(b,"invoke content edit event-pass ticket-night 1 100 200 2 1 "+tokenDigest,EC_DENIED);
    if(isolated){
        const auto idOf=[](const Actor& subject){
            const auto hi=std::stoull(subject.key.substr(0,16),nullptr,16);
            const auto lo=std::stoull(subject.key.substr(16),nullptr,16);
            EcPlayerId id{};id.high=hi;id.low=lo;return id;};
        if(!iteration){
            const Actor owner(api,life,0,"SyntheticOwner");
            command(owner,"invoke content edit draft activities ticket-night 0 Ticket | Event registration | Test original");
            command(owner,"invoke content edit publish activities ticket-night 1 0 Test publication");
            command(owner,"invoke content edit event-pass ticket-night 1 "+std::to_string(now-1000)+" "+
                std::to_string(now+86400000)+" 2 1 "+tokenDigest);
        }
        uint32_t state{};EwTicketRow ticket{};
        check(pass.use(idOf(a),name(tokenDigest),&state,&ticket)==EM_OK&&state==(iteration?EW_TICKET_ALREADY:EW_TICKET_REGISTERED)&&ticket.version==1&&std::string(ticket.key)=="ticket-night","Missing original event registration");
        check(pass.use(idOf(a),name(tokenDigest),&state,&ticket)==EM_OK&&state==EW_TICKET_ALREADY,"Pass replay cost a seat");
        check(pass.mine(idOf(a),ticketRows.data(),EW_EVENT_TICKET_ROWS,&ticketCount)==EM_OK&&ticketCount==1&&ticketRows[0].seats==1,"Own registration missing");
        check(pass.mine(idOf(b),ticketRows.data(),EW_EVENT_TICKET_ROWS,&ticketCount)==EM_OK&&!ticketCount,"Leaked another player's registration");
    }
