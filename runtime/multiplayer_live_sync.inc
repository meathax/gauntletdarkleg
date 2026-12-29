    // The transport (EOS lobby or LAN room) owns membership/election; this handshake
    // owns gameplay state. Runs over either transport through transport_*(). Every
    // roster or authority change establishes a fresh input epoch from one
    // guest-thread checkpoint. Old-epoch input is never applied after restore.
    bool syncing=false,sync_guest_ready=false,sync_captured=false;
    bool sync_failed=false;
    bool sync_have_begin=false; // guest: the authority's Begin for this sync was accepted
    uint64_t sync_epoch=0,sync_sequence=0,sync_started=0,sync_hash=0,sync_ready_hash=0;
    uint64_t sync_ready_next=0; // guest: earliest UI time for the next Ready repeat
    uint64_t sync_request_ms=0; // guest: last checkpoint Request sent while waiting for Begin
    uint64_t sync_failed_at=0,sync_settled_ms=0;
    uint64_t sync_budget_ms=0; // host: checkpoint traffic is paced by time, not by pump count
    unsigned sync_retries=0;    // host: restarts after a failed sync before the session ends
    // Request.hash says why a guest asks (offset must stay <= total on the wire): kRequestFresh = it runs no party game (a new or
    // restarted player); kRequestStopped = it stopped its runtime in epoch Request.epoch
    // because its roster changed. A host that sees no change of its own must still answer
    // both, or that guest (and the lockstep waiting on it) stays frozen.
    static constexpr uint64_t kRequestFresh=2,kRequestStopped=1;
    void send_request(const std::string& owner,uint64_t now) {
        sync_request_ms=now;
        transport_send(owner,encode_sync({SyncMessage::Request,launched_?sync_epoch:0,
                                          0,0,launched_?kRequestStopped:kRequestFresh,local_hero}),true);
    }
    std::string sync_authority,sync_roster_key,applied_roster_key;
    std::unordered_map<std::string,unsigned> applied_members; // id -> slot of the running epoch
    std::vector<uint8_t> sync_state;
    CheckpointReceiver sync_receiver;
    std::unordered_map<std::string,size_t> sync_offsets;
    std::unordered_map<std::string,bool> sync_ready;
    std::unordered_map<std::string,bool> sync_resumed;
    std::unordered_map<std::string,uint64_t> sync_headers;
    std::unordered_map<std::string,bool> sync_accepted;
    std::vector<std::pair<std::string,std::vector<uint8_t>>> sync_early_inputs;
    // Resume carries the party's seat table in pieces: four saved heroes are about 1.6 KB, more than one sync packet.
    static constexpr size_t kSeatChunk=1000;
    std::vector<uint8_t> sync_seats;std::map<size_t,size_t> sync_seat_chunks; // guest: table so far, offset -> bytes
    std::unordered_map<std::string,uint64_t> sync_first_begin; // host: first Begin sent to each guest
    std::unordered_map<std::string,KickTry> sync_kicked;
    std::unordered_map<std::string,uint64_t> sync_sent_done; // host: when each guest reported the last checkpoint byte
    std::unordered_map<std::string,size_t> sync_unacked; // host: unacknowledged chunks per guest at the last pump (progress)
    size_t sync_received=0;                              // guest: checkpoint bytes at the last pump (progress)
    // The guest tells the host how much has really arrived (a further Accepted with offset = bytes so far). The
    // Internet transport only says what was queued: its send queue can hold a checkpoint that takes minutes to leave.
    uint64_t sync_total=0,sync_report_next=0;size_t sync_reported=0;  // guest
    std::unordered_map<std::string,uint64_t> sync_arrived;            // host: bytes each guest reported
    static constexpr uint64_t kSyncReportMs=500;
    std::unordered_map<std::string,uint64_t> request_sync_ms; // host: when a member's Request last started a sync
    bool sync_abdicate=false; // this PC became the owner without ever running the party's game
    bool send_resume(const std::string& peer,const std::vector<uint8_t>& table) {
        size_t at=0;
        do {
            const size_t count=std::min(kSeatChunk,table.size()-at);
            // Total and offset ride in the payload: the packet's own offset must stay within the machine state's size.
            std::vector<uint8_t> piece{uint8_t(table.size()&0xFF),uint8_t(table.size()>>8),uint8_t(at&0xFF),uint8_t(at>>8)};
            piece.insert(piece.end(),table.begin()+std::ptrdiff_t(at),table.begin()+std::ptrdiff_t(at+count));
            if(!sync_send(peer,SyncMessage::Resume,0,std::move(piece)))return false;
            at+=count;
        } while(at<table.size());
        return true;
    }

    std::string local_id()const {
        for(const auto& m:roster_entries())if(m.local)return m.id;
        return {};
    }
    std::string owner_id()const {
        for(const auto& m:roster_entries())if(m.owner)return m.id;
        return {};
    }
    // A roster change that only removes non-host members keeps the running epoch: the
    // host's authoritative ticks neutralize the leaver's slot for every peer at the same
    // tick, so nobody has to pause for a fresh checkpoint. Joins and host changes still do.
    bool removal_only()const {
        if(applied_members.empty()||owner_id()!=sync_authority)return false;
        bool local_present=false;
        for(const auto& m:roster_entries()) {
            const auto found=applied_members.find(m.id);
            if(found==applied_members.end()||found->second!=m.player)return false;
            local_present|=m.local;
        }
        return local_present;
    }
    void apply_removals() {
        std::unordered_map<std::string,unsigned> current;
        for(const auto& m:roster_entries())current.emplace(m.id,m.player);
        if(hosting_unlocked()) {
            for(const auto& [id,player]:applied_members) {
                if(current.count(id))continue;
                member_heroes.erase(id);
                if(!runtime_peers.count(id))continue;
                if(!runtime.disconnect(id)){status=runtime.last_error();continue;}
                runtime_peers.erase(id);
            }
        } else {
            for(const auto& [id,player]:applied_members)
                if(!current.count(id))member_heroes.erase(id);
        }
        applied_members=std::move(current);
        applied_roster_key=roster_key();
    }
    const std::string& roster_key()const {
        const auto& roster=roster_entries();
        if(!cached_key.empty())return cached_key;
        std::vector<std::string> rows;
        for(const auto& m:roster)rows.push_back(m.id+":"+std::to_string(m.player)+(m.owner?":host":""));
        std::sort(rows.begin(),rows.end());for(const auto& r:rows)cached_key+=r+";";return cached_key;
    }
    bool sync_send(const std::string& peer,SyncMessage kind,uint64_t offset=0,std::vector<uint8_t> payload={}) {
        return transport_send(peer,encode_sync({kind,sync_epoch,offset,sync_state.size(),sync_hash,std::move(payload)}),true);
    }
    void sync_cancel() {
        seat_commands.clear();seat_table_owner.clear();seat_table_seen=0;
        guest_seats.clear();apply_guest_seats();
        syncing=sync_guest_ready=sync_captured=sync_failed=false;
        clock_nudge_us.store(0,std::memory_order_relaxed);
        backlog_ticks.store(0,std::memory_order_relaxed);
        caught_up.store(false,std::memory_order_relaxed);
        sync_state.clear();sync_receiver.clear();sync_offsets.clear();sync_ready.clear();sync_resumed.clear();
        sync_headers.clear();sync_accepted.clear();sync_early_inputs.clear();
        sync_roster_key.clear();applied_roster_key.clear();sync_authority.clear();sync_ready_next=0;sync_ready_hash=0;
        applied_members.clear();sync_have_begin=false;sync_failed_at=0;sync_retries=0;
        sync_seats.clear();sync_seat_chunks.clear();sync_first_begin.clear();sync_sent_done.clear();sync_kicked.clear();input_heard.clear();sync_abdicate=false;
        sync_unacked.clear();sync_received=0;request_sync_ms.clear();sync_arrived.clear();sync_total=sync_report_next=0;sync_reported=0;
    }
    void sync_begin(uint64_t now) {
        const bool migrating=launched_&&!sync_authority.empty()&&sync_authority!=owner_id();
        syncing=true;sync_guest_ready=sync_captured=sync_failed=sync_have_begin=false;sync_failed_at=0;
        sync_started=now;sync_authority=owner_id();sync_roster_key=roster_key();sync_ready_next=0;sync_ready_hash=0;
        sync_state.clear();sync_receiver.clear();sync_offsets.clear();sync_ready.clear();sync_resumed.clear();
        sync_headers.clear();sync_accepted.clear();sync_early_inputs.clear();
        sync_seats.clear();sync_seat_chunks.clear();sync_first_begin.clear();sync_sent_done.clear();sync_kicked.clear();input_heard.clear();
        sync_unacked.clear();sync_received=0;sync_arrived.clear();sync_total=sync_report_next=0;sync_reported=0;
        runtime.stop();runtime_peers.clear();outbound.clear();
        // Monotonic within a host; authority ID scopes it across host migrations.
        sync_epoch=std::max(sync_epoch+1,(now<<16)|(++sync_sequence&65535));
        bool joining=false;
        if(launched_)for(const auto& m:roster_entries())joining|=!m.local&&!applied_members.count(m.id);
        status="Synchronizing party...";
        notify(migrating?"Host left - migrating the game":joining?"Player dropping in - syncing the game":
               launched_?"Synchronizing party - please wait":"Starting the game - synchronizing party");
    }
    void sync_finish() {
        runtime.stop();runtime_peers.clear();outbound.clear();
        if(!initialize_runtime()){sync_failed=true;return;}
        // The checkpoint's named-hero table does not include controllers
        // added in play. Late joiners missed their original announcements.
        if(hosting_unlocked())broadcast_guest_seats();
        for(const auto& packet:sync_early_inputs)runtime.receive(packet.first,packet.second);
        sync_early_inputs.clear();
        const bool first=!launched_;
        syncing=false;sync_guest_ready=false;sync_have_begin=false;sync_retries=0;sync_settled_ms=last_pump_ms;
        applied_roster_key=sync_roster_key;
        applied_members.clear();
        for(const auto& m:roster_entries())applied_members.emplace(m.id,m.player);
        launched_=true;launch_waiting_=false;lan_start_announced_=true;
        if(first)launch_request_=true;
        notify("Party synchronized - play resumed");status="Playing";
        sync_state.clear();sync_receiver.clear();sync_offsets.clear();sync_ready.clear();sync_resumed.clear();
    }
    void sync_packet(const std::string& peer,const SyncPacket& packet,uint64_t now) {
        if(transport_room().empty())return;
        const auto owner=owner_id();
        const auto& roster=roster_entries();
        const bool member=std::any_of(roster.begin(),roster.end(),[&](const RosterEntry& m){return m.id==peer&&!m.local;});
        if(!member)return;
        if(packet.kind==SyncMessage::Seat||packet.kind==SyncMessage::Seats){guest_seat_packet(peer,packet);return;}
        if(packet.kind==SyncMessage::Request) {
            receive_member_hero(peer,packet.payload);
            if(hosting_unlocked()&&launched_&&!syncing) {
                const bool changed=!runtime_peers.count(peer)||roster_key()!=applied_roster_key;
                // A guest that stopped in the running epoch, or a fresh instance in a seat the
                // host still counts as running (a LAN slot or EOS user that crashed and came back
                // before the old membership timed out): same roster, but it needs the state.
                // The 2 s guard drops a pre-launch Request that crossed the LAN start.
                const bool stopped=packet.hash==kRequestStopped&&packet.epoch==sync_epoch;
                // A fresh Request from a seat that is sending input right now is a late retransmit of the one
                // that got it in (a restarted game is silent for seconds first): no second pause for the party.
                const auto heard=input_heard.find(peer);
                const bool playing=heard!=input_heard.end()&&heard->second&&now-heard->second<1000;
                const bool fresh=packet.hash==kRequestFresh&&now>=sync_settled_ms+2000&&!playing;
                // A resync pauses everybody: the same member gets one at most every kRequestSyncGapMs (it repeats
                // its Request each second, so an honest one is answered as soon as the gap ends).
                auto& last=request_sync_ms[peer];
                const bool held=!changed&&last&&now<last+kRequestSyncGapMs;
                if((changed||stopped||fresh)&&!held){last=std::max<uint64_t>(1,now);sync_begin(now);}
            }
            // Internet host migration picked a member that never ran the game (it was still dropping in): it has no
            // state to give the players who ask. Step out so the lobby elects one of them instead of freezing all.
            else if(hosting_unlocked()&&!launched_&&!launch_waiting_&&!syncing&&packet.hash==kRequestStopped)sync_abdicate=true;
            return;
        }
        if(packet.kind==SyncMessage::Input) {
            if(packet.epoch==sync_epoch&&hosting_unlocked())input_heard[peer]=std::max<uint64_t>(1,now);
            if(!syncing&&runtime.active()&&packet.epoch==sync_epoch)
                runtime.receive(peer,packet.payload);
            // New-epoch input can overtake Resume/Ready (LAN delivery is unordered):
            // keep it for sync_finish instead of losing a tick for good.
            else if(syncing&&packet.epoch==sync_epoch&&sync_early_inputs.size()<512&&
                    (hosting_unlocked()?sync_ready.count(peer)!=0:peer==owner_id()))
                sync_early_inputs.emplace_back(peer,packet.payload);
            return;
        }
        if(packet.kind==SyncMessage::Begin) {
            if(peer!=owner||hosting_unlocked()||!packet.total)return;
            if(std::string(packet.payload.begin(),packet.payload.end())!=roster_key())return;
            if(peer==sync_authority&&packet.epoch<=sync_epoch) {
                if(packet.epoch==sync_epoch&&syncing&&!sync_failed)
                    transport_send(peer,encode_sync({SyncMessage::Accepted,sync_epoch,0,0,0,local_hero}),true);
                return;
            }
            sync_begin(now);sync_epoch=packet.epoch;sync_authority=peer;
            try {sync_receiver.begin(packet.total,packet.hash);sync_total=packet.total;sync_have_begin=true;transport_send(peer,encode_sync({SyncMessage::Accepted,sync_epoch,0,0,0,local_hero}),true);}
            catch(const std::exception& ex){sync_failed=true;error=ex.what();}
            return;
        }
        if(!syncing||packet.epoch!=sync_epoch||owner!=sync_authority||sync_failed)return;
        if(packet.kind==SyncMessage::Accepted&&hosting_unlocked()) {
            if(packet.offset) {   // how much of the checkpoint has arrived: only real, new progress keeps the sync alive
                auto& arrived=sync_arrived[peer];
                if(sync_captured&&packet.total==sync_state.size()&&packet.offset>arrived){arrived=packet.offset;sync_started=now;}
                return;
            }
            receive_member_hero(peer,packet.payload);
            sync_accepted[peer]=true;
        }
        else if(packet.kind==SyncMessage::Data&&peer==owner&&!hosting_unlocked()) {
            if(!sync_receiver.append(packet)){sync_failed=true;error="Invalid checkpoint stream";}
        } else if(packet.kind==SyncMessage::Ready&&hosting_unlocked()) {
            if(packet.hash==sync_hash)sync_ready[peer]=true;
        } else if(packet.kind==SyncMessage::Resume&&peer==owner&&sync_guest_ready) {
            // No roster test here: the host has already resumed, so a member this PC saw leave a moment early must not
            // strand it in the sync (the next pump applies the removal, or the host starts a new sync for a join).
            if(packet.payload.size()<4)return;
            const size_t total=size_t(packet.payload[0])|size_t(packet.payload[1])<<8,at=size_t(packet.payload[2])|size_t(packet.payload[3])<<8;
            const size_t count=packet.payload.size()-4;
            if(at>total||count>total-at||(count==0&&total!=0))return;
            if(sync_seats.size()!=total){sync_seats.assign(total,0);sync_seat_chunks.clear();}
            std::copy(packet.payload.begin()+4,packet.payload.end(),sync_seats.begin()+std::ptrdiff_t(at));
            auto& entry=sync_seat_chunks[at];entry=std::max(entry,count);
            size_t covered=0;
            for(const auto& [start,n]:sync_seat_chunks){if(start>covered)break;covered=std::max(covered,start+n);}
            if(covered<total)return;
            if(total&&seat_sink)seat_sink(sync_seats);
            sync_finish();
        }
    }
    void sync_pump(uint64_t now) {
        if(transport_room().empty()) {
            if(launched_||syncing){sync_cancel();runtime.stop();launched_=false;notify("Multiplayer party ended",Kind::Warning);}
            return;
        }
        // A transport can temporarily lose its roster during migration. Wait for it
        // without allowing a stalled checkpoint to hold the game indefinitely.
        if(roster_entries().empty()){
            if(syncing&&now>=sync_started&&now-sync_started>kSyncTimeoutMs){
                notify("Party roster unavailable - reconnect from Multiplayer",Kind::Warning);
                end_session("Party roster unavailable");
            }
            return;
        }
        const auto& key=roster_key();
        const auto owner=owner_id();
        if(launched_&&!syncing&&key!=applied_roster_key&&removal_only())apply_removals();
        const auto self=local_id();
        if(hosting_unlocked()&&!launched_&&!self.empty()&&(sync_abdicate||(syncing&&!sync_authority.empty()&&sync_authority!=self))) {
            notify("The host left before the game reached this PC - left the party",Kind::Warning);
            end_session("The host left the party");
            return;
        }
        if(hosting_unlocked()) {
            if((launched_&&key!=applied_roster_key&&!syncing)||(syncing&&(key!=sync_roster_key||owner!=sync_authority)))sync_begin(now);
        } else if(!syncing&&((launched_&&key!=applied_roster_key)||(!launched_&&now-sync_started>=1000))) {
            // New guests request the running owner's checkpoint. Pre-game hosts
            // ignore it until Start game; retries also cover notification races.
            // The Request carries this PC's hero for the party's seat table (docs/save_game.md).
            sync_started=now;send_request(owner,now);
            if(launched_){syncing=true;sync_guest_ready=sync_have_begin=false;runtime.stop();}
        } else if(syncing&&owner!=sync_authority&&!hosting_unlocked()) {
            // The authority changed mid-sync: wait for the new owner's Begin. Record the new
            // owner (instead of clearing it) so this runs once and the sync timeout still runs.
            sync_authority=owner;sync_epoch=0;sync_guest_ready=sync_captured=sync_have_begin=false;
            sync_failed=false;sync_failed_at=0;sync_ready_hash=0;sync_early_inputs.clear();
            sync_receiver.clear();runtime.stop();sync_started=now;send_request(owner,now);
        } else if(syncing&&!sync_have_begin&&!sync_failed&&!hosting_unlocked()&&now>=sync_request_ms+1000) {
            send_request(owner,now); // no Begin yet: the owner may have missed or ignored the first ask
        }
        if(!syncing)return;
        // A slow link is not a dead one: the timeout counts from the last checkpoint bytes received.
        if(!hosting_unlocked()&&sync_receiver.size()!=sync_received){sync_received=sync_receiver.size();sync_started=now;}
        // Nor is a guest that has loaded the state late because another one is still receiving it: while the host's link
        // answers, the host's own timeouts decide who holds up the party.
        if(!hosting_unlocked()&&sync_guest_ready)
            if(const auto link=links.find(owner);link!=links.end()&&now<link->second.last_heard+kHostTimeoutMs)sync_started=now;
        if(now-sync_started>kSyncTimeoutMs&&!sync_failed){
            sync_failed=true;error="Party synchronization timed out";notify(error,Kind::Warning);
            if(hosting_unlocked()&&sync_captured) {
                const auto snapshot=roster_entries();
                for(const auto& m:snapshot)if(!m.local&&!sync_ready.count(m.id))transport_kick(m.id);
            }
        }
        if(sync_failed) {
            // Never leave the party frozen on a failed sync. A guest leaves (the host then
            // resumes the others without it and the player can drop in again); a host restarts
            // the sync twice (a roster change from the kicks above restarts it sooner), then ends.
            status=error;
            if(!sync_failed_at)sync_failed_at=std::max<uint64_t>(1,now);
            if(now<sync_failed_at||now-sync_failed_at<1500)return;
            if(!hosting_unlocked()) {
                notify("Could not synchronize - rejoin from Multiplayer",Kind::Warning);
                end_session("Party synchronization failed");
            } else if(sync_retries<2) {
                const auto retries=sync_retries+1;
                sync_begin(now);sync_retries=retries;
                notify("Retrying party sync ("+std::to_string(retries)+"/2)",Kind::Warning);
            } else {
                notify("Party synchronization failed - session ended",Kind::Warning);
                end_session("Party synchronization failed");
            }
            return;
        }
        if(!hosting_unlocked()) {
            // Repeat Ready until Resume arrives, at most four times a second (Begin and
            // Request are paced the same way); every UI pump used to queue a reliable packet
            // and rehash the whole checkpoint.
            if(sync_have_begin&&sync_receiver.size()>sync_reported&&now>=sync_report_next) {
                const auto have=sync_receiver.size();sync_report_next=now+kSyncReportMs;
                if(transport_send(owner,encode_sync({SyncMessage::Accepted,sync_epoch,have,sync_total,0}),true))sync_reported=have;
            }
            if(sync_guest_ready&&now>=sync_ready_next) {
                sync_ready_next=now+250;
                if(!sync_ready_hash)sync_ready_hash=checkpoint_hash(sync_receiver.bytes());
                transport_send(owner,encode_sync({SyncMessage::Ready,sync_epoch,0,0,sync_ready_hash}),true);
            }
            return;
        }
        if(!sync_captured)return;
        // About 16 reliable packets (17.6 KB) per millisecond, at most 128 at once: the same rate whether the service
        // thread pumps every 2 ms or the UI pumps once per frame. On LAN each guest's congestion window paces it
        // below that to what its link carries.
        size_t budget=size_t(std::min<uint64_t>(128,(now-std::min(now,sync_budget_ms))*16));
        if(!sync_budget_ms||budget)sync_budget_ms=now;
        bool all_ready=true;
        // A timeout can kick a peer and refresh the live roster mid-loop.
        const auto recipients=roster_entries();
        // Pass 1: Begin handshakes and liveness kicks are never starved by another guest's bulk data transfer.
        auto kick_with_retry=[&](const std::string& id,const std::string& message){
            auto it=sync_kicked.find(id);
            if(it==sync_kicked.end()) {
                sync_kicked[id]={now,1};
                notify(message,Kind::Warning);
                transport_kick(id);
            } else if(now>=it->second.at+kKickRetryMs) {
                it->second.at=now;++it->second.count;
                transport_kick(id);
            }
        };
        std::vector<std::string> bulk_peers;
        for(const auto& m:recipients) {
            if(m.local)continue;
            all_ready&=sync_ready.count(m.id)!=0;
            if(!sync_accepted.count(m.id)) {
                if((!sync_headers.count(m.id)||now-sync_headers[m.id]>=1000)&&sync_send(m.id,SyncMessage::Begin,0,{sync_roster_key.begin(),sync_roster_key.end()})) {
                    sync_headers[m.id]=now;
                    if(!sync_first_begin.count(m.id))sync_first_begin[m.id]=now;
                }
                // A guest that never answers Begin must not hold everyone paused for the whole sync timeout.
                const auto first=sync_first_begin.find(m.id);
                if(first!=sync_first_begin.end()&&now-first->second>=kSyncAcceptMs) {
                    kick_with_retry(m.id,member_name(m.id)+" is not responding - removed from the party");
                }
                continue;
            }
            if(!sync_offsets.count(m.id))sync_offsets.emplace(m.id,0);
            bulk_peers.push_back(m.id);
        }
        // Pass 2: schedule bulk Data chunks round-robin across all accepted guests so slot 1 never starves slots 2-3.
        std::unordered_map<std::string,size_t> offset_before;
        for(const auto& id:bulk_peers)offset_before[id]=sync_offsets[id];
        bool progressed=true;
        while(budget&&progressed) {
            progressed=false;
            for(const auto& id:bulk_peers) {
                if(!budget)break;
                auto& offset=sync_offsets[id];
                if(offset>=sync_state.size()||!transport_bulk_ready(id))continue;
                const auto count=std::min<size_t>(1100,sync_state.size()-offset);
                if(!sync_send(id,SyncMessage::Data,offset,{sync_state.begin()+offset,sync_state.begin()+offset+count}))continue;
                offset+=count;--budget;progressed=true;
            }
        }
        for(const auto& id:bulk_peers) {
            const auto offset=sync_offsets[id];
            // A slow link is not a dead one: while chunks keep leaving and being acknowledged, the sync is alive.
            const auto unacked=transport_unacknowledged(id);
            if(offset!=offset_before[id]||unacked!=sync_unacked[id]){sync_unacked[id]=unacked;sync_started=now;}
            // The whole state has arrived (the guest said so: queued or sent is not arrived) and the guest answered Begin, yet it never reports Ready (its restore
            // hung): remove it rather than hold the party for the rest of the sync timeout.
            if(offset>=sync_state.size()&&sync_arrived[id]>=sync_state.size()&&!sync_ready.count(id)) {
                auto& done=sync_sent_done[id];
                if(!done)done=std::max<uint64_t>(1,now);
                else if(now-done>=kSyncReadyMs) {
                    kick_with_retry(id,member_name(id)+" could not load the game - removed from the party");
                }
            }
        }
        if(all_ready&&sync_guest_ready) {
            const auto table=seat_table();
            bool sent=true;
            for(const auto& m:roster_entries())if(!m.local&&!sync_resumed.count(m.id)) {
                if(send_resume(m.id,table))sync_resumed[m.id]=true;else sent=false;
            }
            if(sent) {
                if(!table.empty()&&seat_sink)seat_sink(table);
                sync_finish();
            }
        }
    }
