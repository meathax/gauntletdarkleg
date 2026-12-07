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
    std::string roster_key()const {
        std::vector<std::string> rows;
        for(const auto& m:roster_entries())rows.push_back(m.id+":"+std::to_string(m.player)+(m.owner?":host":""));
        std::sort(rows.begin(),rows.end());std::string key;for(const auto& r:rows)key+=r+";";return key;
    }
    bool sync_send(const std::string& peer,SyncMessage kind,uint64_t offset=0,std::vector<uint8_t> payload={}) {
        return transport_send(peer,encode_sync({kind,sync_epoch,offset,sync_state.size(),sync_hash,std::move(payload)}),true);
    }
    void sync_cancel() {
        syncing=sync_guest_ready=sync_captured=sync_failed=false;
        sync_state.clear();sync_receiver.clear();sync_offsets.clear();sync_ready.clear();sync_resumed.clear();
        sync_headers.clear();sync_accepted.clear();sync_early_inputs.clear();
        sync_roster_key.clear();applied_roster_key.clear();sync_authority.clear();sync_ready_next=0;sync_ready_hash=0;
        applied_members.clear();sync_have_begin=false;sync_failed_at=0;sync_retries=0;
    }
    void sync_begin(uint64_t now) {
        const bool migrating=launched_&&!sync_authority.empty()&&sync_authority!=owner_id();
        syncing=true;sync_guest_ready=sync_captured=sync_failed=sync_have_begin=false;sync_failed_at=0;
        sync_started=now;sync_authority=owner_id();sync_roster_key=roster_key();sync_ready_next=0;sync_ready_hash=0;
        sync_state.clear();sync_receiver.clear();sync_offsets.clear();sync_ready.clear();sync_resumed.clear();
        sync_headers.clear();sync_accepted.clear();sync_early_inputs.clear();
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
        const auto roster=roster_entries();
        const bool member=std::any_of(roster.begin(),roster.end(),[&](const RosterEntry& m){return m.id==peer&&!m.local;});
        if(!member)return;
        if(packet.kind==SyncMessage::Request) {
            if(!packet.payload.empty()&&packet.payload.size()<=1024)member_heroes[peer]=packet.payload;
            if(hosting_unlocked()&&launched_&&!syncing) {
                const bool changed=!runtime_peers.count(peer)||roster_key()!=applied_roster_key;
                // A guest that stopped in the running epoch, or a fresh instance in a seat the
                // host still counts as running (a LAN slot or EOS user that crashed and came back
                // before the old membership timed out): same roster, but it needs the state.
                // The 2 s guard drops a pre-launch Request that crossed the LAN start.
                const bool stopped=packet.hash==kRequestStopped&&packet.epoch==sync_epoch;
                const bool fresh=packet.hash==kRequestFresh&&now>=sync_settled_ms+2000;
                if(changed||stopped||fresh)sync_begin(now);
            }
            return;
        }
        if(packet.kind==SyncMessage::Input) {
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
            try {sync_receiver.begin(packet.total,packet.hash);sync_have_begin=true;transport_send(peer,encode_sync({SyncMessage::Accepted,sync_epoch,0,0,0,local_hero}),true);}
            catch(const std::exception& ex){sync_failed=true;error=ex.what();}
            return;
        }
        if(!syncing||packet.epoch!=sync_epoch||owner!=sync_authority||sync_failed)return;
        if(packet.kind==SyncMessage::Accepted&&hosting_unlocked()) {
            if(!packet.payload.empty()&&packet.payload.size()<=1024)member_heroes[peer]=packet.payload;
            sync_accepted[peer]=true;
        }
        else if(packet.kind==SyncMessage::Data&&peer==owner&&!hosting_unlocked()) {
            if(!sync_receiver.append(packet)){sync_failed=true;error="Invalid checkpoint stream";}
        } else if(packet.kind==SyncMessage::Ready&&hosting_unlocked()) {
            if(packet.hash==sync_hash)sync_ready[peer]=true;
        } else if(packet.kind==SyncMessage::Resume&&peer==owner&&sync_guest_ready&&roster_key()==sync_roster_key) {
            if(!packet.payload.empty()&&seat_sink)seat_sink(packet.payload);
            sync_finish();
        }
    }
    void sync_pump(uint64_t now) {
        if(transport_room().empty()) {
            if(launched_||syncing){sync_cancel();runtime.stop();launched_=false;notify("Multiplayer party ended",Kind::Warning);}
            return;
        }
        if(roster_entries().empty())return;
        const auto key=roster_key(),owner=owner_id();
        if(launched_&&!syncing&&key!=applied_roster_key&&removal_only())apply_removals();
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
            sync_receiver.clear();runtime.stop();sync_started=now;send_request(owner,now);
        } else if(syncing&&!sync_have_begin&&!sync_failed&&!hosting_unlocked()&&now>=sync_request_ms+1000) {
            send_request(owner,now); // no Begin yet: the owner may have missed or ignored the first ask
        }
        if(!syncing)return;
        if(now-sync_started>kSyncTimeoutMs&&!sync_failed){
            sync_failed=true;error="Party synchronization timed out";notify(error,Kind::Warning);
            if(hosting_unlocked()&&sync_captured) {
                for(const auto& m:roster_entries())if(!m.local&&!sync_ready.count(m.id))transport_kick(m.id);
            }
        }
        if(sync_failed) {
            // Never leave the party frozen on a failed sync. A guest leaves (the host then
            // resumes the others without it and the player can drop in again); a host restarts
            // the sync twice (a roster change from the kicks above restarts it sooner), then ends.
            status=error;
            if(!sync_failed_at)sync_failed_at=std::max<uint64_t>(1,now);
            if(now-sync_failed_at<1500)return;
            if(!hosting_unlocked()) {
                notify("Could not synchronize with the party - left the game",Kind::Warning);
                end_session("Party synchronization failed");
            } else if(sync_retries<2) {
                const auto retries=sync_retries+1;
                sync_begin(now);sync_retries=retries;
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
            if(sync_guest_ready&&now>=sync_ready_next) {
                sync_ready_next=now+250;
                if(!sync_ready_hash)sync_ready_hash=checkpoint_hash(sync_receiver.bytes());
                transport_send(owner,encode_sync({SyncMessage::Ready,sync_epoch,0,0,sync_ready_hash}),true);
            }
            return;
        }
        if(!sync_captured)return;
        // About 4 reliable packets (4.4 KB) per millisecond, at most 64 at once: the same rate
        // whether the service thread pumps every 2 ms or the UI pumps once per frame.
        size_t budget=size_t(std::min<uint64_t>(64,(now-std::min(now,sync_budget_ms))*4));
        if(!sync_budget_ms||budget)sync_budget_ms=now;
        bool all_ready=true;
        for(const auto& m:roster_entries()) {
            if(m.local)continue;
            all_ready&=sync_ready.count(m.id)!=0;
            if(!sync_accepted.count(m.id)) {
                if(budget&&(!sync_headers.count(m.id)||now-sync_headers[m.id]>=1000)&&sync_send(m.id,SyncMessage::Begin,0,{sync_roster_key.begin(),sync_roster_key.end()})) {
                    sync_headers[m.id]=now;--budget;
                }
                continue;
            }
            auto found=sync_offsets.find(m.id);
            if(found==sync_offsets.end()) {
                found=sync_offsets.emplace(m.id,0).first;
            }
            auto& offset=found->second;
            while(budget&&offset<sync_state.size()) {
                const auto count=std::min<size_t>(1100,sync_state.size()-offset);
                if(!sync_send(m.id,SyncMessage::Data,offset,{sync_state.begin()+offset,sync_state.begin()+offset+count}))break;
                offset+=count;--budget;
            }
        }
        if(all_ready&&sync_guest_ready) {
            const auto table=seat_table();
            bool sent=true;
            for(const auto& m:roster_entries())if(!m.local&&!sync_resumed.count(m.id)) {
                if(sync_send(m.id,SyncMessage::Resume,0,table))sync_resumed[m.id]=true;else sent=false;
            }
            if(sent) {
                if(!table.empty()&&seat_sink)seat_sink(table);
                sync_finish();
            }
        }
    }
