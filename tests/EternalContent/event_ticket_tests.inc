        test("event pass migration, published original, fixed terms and interval",[] {
            const auto sql=fs::path(__FILE__).parent_path().parent_path().parent_path()/"migrations/EternalContent/004_event_tickets.sql";
            std::ifstream input(sql,std::ios::binary);
            require(std::string(std::istreambuf_iterator<char>(input),{})==detail::schemaV4,"Ticket migration source differs");
            Scratch tmp; Content c(tmp.file()); const std::string code(64,'a');
            auto issue=[&](int version,int start,int end,int total,int each,const std::string& digest){
                return c.issueTicket("spring-meet",version,start,end,total,each,digest,actor,201);};
            require(c.change(draft(Kind::Activity,"spring-meet",one)).version==1,"draft");
            require(issue(1,300,400,2,1,code)==Status::NotFound,"Draft accepted");
            require(c.change(release(Kind::Activity,"spring-meet",two,1)).status==Status::Ok,"publish");
            require(issue(2,300,400,2,1,code)==Status::NotFound,"Wrong revision accepted");
            require(issue(1,300,400,1,2,code)==Status::Invalid&&issue(1,300,400,2,1,"plaintext")==Status::Invalid,"Bad rule accepted");
            require(issue(1,300,400,2,1,code)==Status::Ok&&issue(1,300,400,2,1,code)==Status::Ok,"Issue replay");
            require(issue(1,300,401,2,1,code)==Status::Conflict,"Immutable terms overwritten");
            require(c.useTicket(one,code,299).state==TicketState::Invalid&&c.useTicket(two,code,400).state==TicketState::Invalid,"Interval must be [start,end)");
            require(c.useTicket(one,code,300).state==TicketState::Registered&&c.useTicket(one,code,999).state==TicketState::Already,"Replay after expiry not idempotent");
            require(c.myTickets(two).empty()&&c.myTickets(one).size()==1&&c.myTickets(one)[0].seats==1,"Cross-account visibility");
            require(c.useTicket(std::string(32,'0'),code,310).state==TicketState::Invalid,"Missing actor accepted");
        });
        test("event pass distinct-code caps persist and withdrawn versions never reactivate old codes",[] {
            Scratch tmp; const std::string a(64,'a'),b(64,'b'),d(64,'c');
            { Content c(tmp.file());
              require(c.change(draft(Kind::Activity,"meet",one)).version==1,"draft");
              require(c.change(release(Kind::Activity,"meet",two,1)).status==Status::Ok,"publish");
              for(auto code:{a,b,d})require(c.issueTicket("meet",1,200,900,3,2,code,actor,250)==Status::Ok,"issue");
              require(c.useTicket(one,a,300).state==TicketState::Registered&&c.useTicket(one,a,301).state==TicketState::Already,"Replay consumed seat");
              require(c.useTicket(one,b,301).state==TicketState::Registered&&c.useTicket(one,d,302).state==TicketState::PersonLimit,"Person quota bypassed");
              require(c.useTicket(two,a,302).state==TicketState::Registered&&c.useTicket(three,d,302).state==TicketState::Full,"Global campaign quota bypassed");}
            Content c(tmp.file());require(c.myTickets(one).at(0).seats==2&&c.myTickets(two).at(0).seats==1&&c.myTickets(three).empty(),"Persistence isolation");
            auto withdraw=release(Kind::Activity,"meet",three,1,1);withdraw.action=Action::Withdraw;withdraw.atMs=400;
            require(c.change(withdraw).status==Status::Ok,"withdraw");
            require(c.useTicket(three,d,410).state==TicketState::Invalid,"Withdrawal ignored");
            require(c.useTicket(two,a,410).state==TicketState::Already,"Historical receipt lost");
            auto again=release(Kind::Activity,"meet",four,1);again.atMs=420;
            require(c.change(again).status==Status::Ok,"republish");
            require(c.useTicket(three,d,430).state==TicketState::Invalid&&c.issueTicket("meet",1,200,900,3,2,std::string(64,'e'),actor,430)==Status::Conflict,"Re-publish revived original code or terms");
        });
        test("concurrent independent connections never overbook last registration",[] {
            Scratch tmp; Content c(tmp.file()),other(tmp.file());const std::string code(64,'f');
            require(c.change(draft(Kind::Activity,"race",one)).version==1&&c.change(release(Kind::Activity,"race",two,1)).status==Status::Ok,"seed");
            require(c.issueTicket("race",1,200,400,1,1,code,actor,205)==Status::Ok,"issue race");
            std::barrier start(3);TicketState x{},y{};
            std::thread t([&]{start.arrive_and_wait();x=c.useTicket(one,code,250).state;});
            std::thread u([&]{start.arrive_and_wait();y=other.useTicket(two,code,250).state;});
            start.arrive_and_wait();t.join();u.join();
            require((x==TicketState::Registered)!=(y==TicketState::Registered),"Racing claims both won or neither did");
            const auto& won=x==TicketState::Registered?one:two;const auto& lost=x==TicketState::Registered?two:one;
            require(c.useTicket(lost,code,251).state==TicketState::Full&&c.useTicket(won,code,252).state==TicketState::Already,"Lost cap or replay on retry");
        });
