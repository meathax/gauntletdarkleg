    // ---- Local guests (docs/multiplayer.md "Local players in an online party")
    // A PC plays its own seat with its first controller; its second to fourth controllers can take further seats of
    // the party (local guests). The host owns the table: a guest PC asks for a seat (SyncMessage::Seat), the host
    // picks a free slot, seats it in its authoritative ticks from the next one (neutral until the guest PC's first
    // input for it, so nobody waits; MultiplayerRuntime::add_seat) and sends the table to everyone (SyncMessage::Seats).
    // Every PC reads the same seat mask at the same tick from the host's ticks, so a guest's arrival and departure
    // need no checkpoint. The table outlives resynchronizations (it is applied again to every new epoch) and host
    // migrations (every PC holds the last copy). Seat packet: hash = kSeatAdd (offset = controller, payload = name),
    // kSeatDrop (offset = controller) or, host to guest, kSeatRefused (offset = controller, payload = reason); total is
    // kPlayers (a sync packet's offset must not pass its total).
    struct GuestSeat {unsigned slot=0,controller=0;std::string owner,name;};
    std::vector<GuestSeat> guest_seats;
    static constexpr uint64_t kSeatAdd=1,kSeatDrop=2,kSeatRefused=3;
    // Reliable LAN packets can arrive out of order. Number commands per
    // sender and check them per controller, and number the host's snapshots.
    // Seat messages previously left epoch zero. Accept unnumbered peers.
    uint64_t seat_serial=0,seat_table_seen=0;
    std::string seat_table_owner;
    std::unordered_map<std::string,std::array<uint64_t,kPlayers>> seat_commands;
    uint64_t next_seat_serial(){
        // A restarted client learns the new host epoch before asking for a
        // seat, even when it reconnects with its old peer ID.
        return seat_serial=std::max(seat_serial+1,sync_epoch);
    }
    // AI companions are for offline play. Builds that seated them online asked for a guest seat under this name:
    // no host grants it.
    static constexpr const char* kAiSeatName="AI";
    std::uint16_t guest_mask() const {
        std::uint16_t m=0;
        for(const auto& g:guest_seats)m=std::uint16_t(m|(1u<<g.slot));
        return m;
    }
    std::uint16_t roster_mask() const {
        std::uint16_t m=0;
        for(const auto& r:roster_entries())if(r.player<kPlayers)m=std::uint16_t(m|(1u<<r.player));
        return m;
    }
    std::uint16_t local_guest_mask() const {
        if(guest_seats.empty())return 0;
        const auto me=local_id();
        std::uint16_t m=0;
        for(const auto& g:guest_seats)if(!me.empty()&&g.owner==me)m=std::uint16_t(m|(1u<<g.slot));
        return m;
    }
    int controller_slot(unsigned controller) const {
        if(controller==0)return int(runtime.active()?runtime.local_player():local_player_unlocked());
        if(guest_seats.empty())return -1;
        const auto me=local_id();
        for(const auto& g:guest_seats)if(g.owner==me&&g.controller==controller)return int(g.slot);
        return -1;
    }
    std::vector<std::uint8_t> encode_guest_seats() const {
        std::vector<std::uint8_t> out{std::uint8_t(guest_seats.size())};
        const auto put=[&](const std::string& s){out.push_back(std::uint8_t(std::min<size_t>(s.size(),255)));out.insert(out.end(),s.begin(),s.begin()+std::ptrdiff_t(std::min<size_t>(s.size(),255)));};
        for(const auto& g:guest_seats){out.push_back(std::uint8_t(g.slot));out.push_back(std::uint8_t(g.controller));put(g.owner);put(g.name);}
        return out;
    }
    static std::optional<std::vector<GuestSeat>> decode_guest_seats(const std::vector<std::uint8_t>& b) {
        if(b.empty()||b[0]>kPlayers)return {};
        std::vector<GuestSeat> seats;size_t at=1;
        const auto get=[&](std::string& s){if(at>=b.size())return false;const size_t n=b[at++];if(b.size()-at<n)return false;s.assign(b.begin()+std::ptrdiff_t(at),b.begin()+std::ptrdiff_t(at+n));at+=n;return true;};
        for(unsigned i=0;i<b[0];++i) {
            GuestSeat g;
            if(b.size()-at<2)return {};
            g.slot=b[at++];g.controller=b[at++];
            if(g.slot>=kPlayers||g.controller==0||g.controller>=kPlayers||!get(g.owner)||!get(g.name))return {};
            seats.push_back(std::move(g));
        }
        return at==b.size()?std::optional(std::move(seats)):std::nullopt;
    }
    // The table changed (host: after its own edit; guest: a Seats packet): announce it, reserve the slots on the
    // transport, and seat it in the running epoch.
    void adopt_guest_seats(std::vector<GuestSeat> seats) {
        for(const auto& g:seats) {
            const bool known=std::any_of(guest_seats.begin(),guest_seats.end(),[&](const GuestSeat& o){return o.slot==g.slot&&o.owner==g.owner;});
            if(!known)notify(g.name+" joined as player "+std::to_string(g.slot+1),Kind::Joined,g.name,int(g.slot));
        }
        for(const auto& o:guest_seats) {
            const bool kept=std::any_of(seats.begin(),seats.end(),[&](const GuestSeat& g){return o.slot==g.slot&&o.owner==g.owner;});
            if(!kept)notify(o.name+" left the party",Kind::Left,o.name,int(o.slot));
        }
        guest_seats=std::move(seats);
        apply_guest_seats();
    }
    void apply_guest_seats() {
        const auto reserved=guest_mask();
        if(transport==Transport::Lan)lan.set_reserved_players(reserved);
#ifdef GDL_HAS_EOS
        if(transport==Transport::Eos&&eos)eos->set_reserved_players(reserved);
#endif
        if(!runtime.active())return;
        if(runtime.host()) {
            for(const auto& g:guest_seats)
                if(!(runtime.active_players()&(1u<<g.slot)))runtime.add_seat(g.owner,g.slot);
            // seats in the runtime the table no longer has
            for(unsigned p=0;p<kPlayers;++p)
                if((runtime.active_players()&(1u<<p))&&!(reserved&(1u<<p))&&!(roster_mask()&(1u<<p)))runtime.remove_seat(p);
        } else runtime.set_local_extra(local_guest_mask());
    }
    void broadcast_guest_seats() {
        const auto packet=encode_sync({SyncMessage::Seats,next_seat_serial(),0,0,0,encode_guest_seats()});
        for(const auto& m:roster_entries())
            if(!m.local)transport_send(m.id,packet,true);
    }
    // Host: the table without the guests of PCs that left, and without a slot a member now holds (an Internet lobby
    // assigns its members' slots itself; a guest gives way).
    void maintain_guest_seats() {
        if(!hosting_unlocked()||(guest_seats.empty()&&seat_commands.empty()))return;
        const auto& roster=roster_entries();
        for(auto it=seat_commands.begin();it!=seat_commands.end();){
            if(std::none_of(roster.begin(),roster.end(),[&](const RosterEntry& r){return r.id==it->first;}))
                it=seat_commands.erase(it);
            else ++it;
        }
        if(guest_seats.empty())return;
        auto seats=guest_seats;
        seats.erase(std::remove_if(seats.begin(),seats.end(),[&](const GuestSeat& g){
            const bool owner_here=std::any_of(roster.begin(),roster.end(),[&](const RosterEntry& r){return r.id==g.owner;});
            const bool taken=std::any_of(roster.begin(),roster.end(),[&](const RosterEntry& r){return r.player==g.slot;});
            return !owner_here||taken;
        }),seats.end());
        if(seats.size()==guest_seats.size())return;
        adopt_guest_seats(std::move(seats));
        broadcast_guest_seats();
    }
    // Host: seat a guest of `owner` (this PC: local_id()). Empty: done; else the reason.
    std::string host_add_guest(const std::string& owner,unsigned controller,std::string name) {
        if(controller==0||controller>=kPlayers)return "That controller already plays";
        for(const auto& g:guest_seats)if(g.owner==owner&&g.controller==controller)return {};   // a repeated request
        if(name==kAiSeatName)return "AI companions are for offline play";
        const std::uint16_t used=std::uint16_t(roster_mask()|guest_mask());
        unsigned slot=kPlayers;
        for(unsigned p=0;p<kPlayers;++p)if(!(used&(1u<<p))){slot=p;break;}
        auto seats=guest_seats;
        if(slot==kPlayers)return "The party is full (4 players)";
        for(auto& c:name)if(static_cast<unsigned char>(c)<32)c=' ';
        if(name.empty()||name.size()>40)name=member_name(owner)+" "+std::to_string(controller+1);
        seats.push_back({slot,controller,owner,std::move(name)});
        adopt_guest_seats(std::move(seats));
        broadcast_guest_seats();
        return {};
    }
    void host_drop_guest(const std::string& owner,unsigned controller) {
        auto seats=guest_seats;
        seats.erase(std::remove_if(seats.begin(),seats.end(),[&](const GuestSeat& g){return g.owner==owner&&g.controller==controller;}),seats.end());
        if(seats.size()==guest_seats.size())return;
        adopt_guest_seats(std::move(seats));
        broadcast_guest_seats();
    }
    // A Seat or Seats packet (sync_packet, any epoch).
    void guest_seat_packet(const std::string& peer,const SyncPacket& packet) {
        if(packet.kind==SyncMessage::Seats) {
            if(hosting_unlocked()||peer!=owner_id())return;   // only the host's table counts
            if(peer==seat_table_owner&&packet.epoch&&packet.epoch<=seat_table_seen)return;
            if(auto seats=decode_guest_seats(packet.payload)){
                seat_table_owner=peer;seat_table_seen=packet.epoch;
                adopt_guest_seats(std::move(*seats));
            }
            return;
        }
        if(packet.hash==kSeatRefused) {
            if(peer==owner_id())notify(std::string(packet.payload.begin(),packet.payload.end()),Kind::Warning);
            return;
        }
        if(!hosting_unlocked())return;
        const unsigned controller=unsigned(std::min<uint64_t>(packet.offset,kPlayers));
        if(!controller||controller>=kPlayers||(packet.hash!=kSeatAdd&&packet.hash!=kSeatDrop))return;
        if(packet.epoch){
            auto& last=seat_commands[peer][controller];
            if(packet.epoch<=last)return;
            last=packet.epoch;
        }
        if(packet.hash==kSeatAdd) {
            const std::string name(packet.payload.begin(),packet.payload.end());
            const auto refused=host_add_guest(peer,controller,name);
            if(!refused.empty())transport_send(peer,encode_sync({SyncMessage::Seat,0,packet.offset,kPlayers,kSeatRefused,{refused.begin(),refused.end()}}),true);
        } else if(packet.hash==kSeatDrop)host_drop_guest(peer,controller);
    }
