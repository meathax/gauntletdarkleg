#include "eos_multiplayer.h"

#include <eos_connect.h>
#include <eos_lobby.h>
#include <eos_p2p.h>
#include <eos_sdk.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <deque>
#include <fstream>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>

#ifdef GDL_EOS_EMBEDDED
#include "gdl_eos_embedded.h"
#endif

namespace gdl::net {
namespace {

constexpr char kBucket[]="GauntletDarkLegacy-v1";
constexpr char kBuildAttribute[]="GDL_BUILD";
constexpr char kNameAttribute[]="GDL_NAME";
constexpr char kProtocolAttribute[]="GDL_PROTOCOL";
constexpr char kStateAttribute[]="GDL_STATE"; // "lobby" or "playing"
constexpr char kReservedAttribute[]="GDL_RESERVED"; // 0..15 bitmask of host/party local-guest seats
constexpr char kMemberNameAttribute[]="GDL_PLAYER";
constexpr char kMemberSlotAttribute[]="GDL_SLOT";
// 3: in-session state samples ("GDLH" in the input channel), deterministic online stick vector, arcade screen rules online.
// 4: no AI companions in a party: a pad's companion hero bits are refused (decode_pad), companion orders no longer ride
//    above the arcade's nine buttons, and byte 7 of the checkpoint's "GDLP" trailer carries the host's AI heroes
//    still leaving its game.
constexpr char kProtocol[]="4";
constexpr std::uint8_t kControlChannel=0,kInputChannel=1;
constexpr std::size_t kMaxQueuedPackets=1024;
// Browser ping: a separate P2P socket and channel, so probes from players who are not in the
// lobby never reach the game traffic. 'G','P', kind (0 probe, 1 echo), the prober's u32 stamp.
constexpr std::uint8_t kPingChannel=2;
constexpr std::uint64_t kPingIntervalMs=1500;
constexpr unsigned kPingRepliesPerSecond=64,kPingRooms=24,kPingSamples=4;

std::string product_id(EOS_ProductUserId id) {
    if(!id)return {};
    std::array<char,EOS_PRODUCTUSERID_MAX_LENGTH+1> text{};
    int length=int(text.size());
    if(EOS_ProductUserId_ToString(id,text.data(),&length)!=EOS_EResult::EOS_Success)return {};
    return std::string(text.data());
}

bool success(EOS_EResult result) {
    return result==EOS_EResult::EOS_Success;
}

std::string result_status(const char* operation,EOS_EResult result) {
    return std::string(operation)+": "+EOS_EResult_ToString(result);
}

bool transient(EOS_EResult result) {
    switch(result) {
    case EOS_EResult::EOS_TooManyRequests:
    case EOS_EResult::EOS_TimedOut:
    case EOS_EResult::EOS_UnexpectedError:
    case EOS_EResult::EOS_ServiceFailure:
    case EOS_EResult::EOS_NotFound:
    case EOS_EResult::EOS_NoConnection:
    case EOS_EResult::EOS_NetworkDisconnected:
        return true;
    default:
        return false;
    }
}

struct Runtime {
    EOS_EResult result;
    bool platform_left_open=false;   // ~Impl: a sign-in was still on its way

    Runtime() {
        EOS_InitializeOptions options{EOS_INITIALIZE_API_LATEST};
        options.ProductName="Gauntlet Dark Legacy";
        options.ProductVersion="1";
        result=EOS_Initialize(&options);
    }

    ~Runtime() {
        if(success(result)&&!platform_left_open)EOS_Shutdown();
    }
};

struct SearchRoom {
    EosRoom value;
    EOS_HLobbyDetails details=nullptr;
    EOS_ProductUserId owner=nullptr;
};

struct PingProbe {
    EOS_ProductUserId owner=nullptr;
    std::uint64_t next_ms=0;
    std::deque<int> samples; // the lowest recent round trip is the ping (no handshake spikes)
};

std::string attribute(EOS_HLobbyDetails details,const char* key) {
    EOS_LobbyDetails_CopyAttributeByKeyOptions options{
        EOS_LOBBYDETAILS_COPYATTRIBUTEBYKEY_API_LATEST,key};
    EOS_Lobby_Attribute* result=nullptr;
    if(!success(EOS_LobbyDetails_CopyAttributeByKey(details,&options,&result))||!result)return {};
    std::string value;
    if(result->Data&&result->Data->ValueType==EOS_ELobbyAttributeType::EOS_AT_STRING&&
       result->Data->Value.AsUtf8)
        value=result->Data->Value.AsUtf8;
    EOS_Lobby_Attribute_Release(result);
    return value;
}

std::string member_attribute(EOS_HLobbyDetails details,EOS_ProductUserId user,const char* key) {
    EOS_LobbyDetails_CopyMemberAttributeByKeyOptions options{
        EOS_LOBBYDETAILS_COPYMEMBERATTRIBUTEBYKEY_API_LATEST,user,key};
    EOS_Lobby_Attribute* result=nullptr;
    if(!success(EOS_LobbyDetails_CopyMemberAttributeByKey(details,&options,&result))||!result)
        return {};
    std::string value;
    if(result->Data&&result->Data->ValueType==EOS_ELobbyAttributeType::EOS_AT_STRING&&
       result->Data->Value.AsUtf8)
        value=result->Data->Value.AsUtf8;
    EOS_Lobby_Attribute_Release(result);
    return value;
}

bool member_slot(EOS_HLobbyDetails details,EOS_ProductUserId user,unsigned& slot) {
    const auto value=member_attribute(details,user,kMemberSlotAttribute);
    if(value.size()!=1||value[0]<'0'||value[0]>'3')return false;
    slot=unsigned(value[0]-'0');
    return true;
}

bool same_socket(const EOS_P2P_SocketId* socket,const EOS_P2P_SocketId& expected) {
    return socket&&std::strcmp(socket->SocketName,expected.SocketName)==0;
}

} // namespace

struct EosMultiplayer::Impl {
    // EOS_Initialize succeeds once per process and cannot follow EOS_Shutdown,
    // so a retried open() after a failed one shares one process-lifetime runtime.
    Runtime* runtime=nullptr;
    EOS_HPlatform platform=nullptr;
    EOS_HConnect connect=nullptr;
    EOS_HLobby lobby=nullptr;
    EOS_HP2P p2p=nullptr;
    EOS_HLobbySearch search=nullptr;
    EOS_ProductUserId local=nullptr;
    EOS_P2P_SocketId socket{EOS_P2P_SOCKETID_API_LATEST,"GDLNet4"};
    EOS_P2P_SocketId ping_socket{EOS_P2P_SOCKETID_API_LATEST,"GDLPing"};
    EOS_NotificationId incoming=EOS_INVALID_NOTIFICATIONID;
    EOS_NotificationId ping_incoming=EOS_INVALID_NOTIFICATIONID;
    std::map<std::string,PingProbe> ping_probes; // lobby id -> probe of its owner
    std::uint64_t ping_budget_ms=0;unsigned ping_replies=0;
    unsigned search_generation=0;
    EOS_NotificationId expiration=EOS_INVALID_NOTIFICATIONID;
    EOS_NotificationId member_status=EOS_INVALID_NOTIFICATIONID;
    EOS_NotificationId member_update=EOS_INVALID_NOTIFICATIONID;
    EOS_NotificationId lobby_update=EOS_INVALID_NOTIFICATIONID;
    bool opened=false,logged_in=false,authenticating=false;
    bool host_role=false,pending=false,failed=false,searching=false;
    bool leave_requested=false,leaving=false,roster_dirty=false,search_cancel_requested=false;
    bool member_update_pending=false,member_slot_dirty=false;
    bool lobby_attr_pending=false,lobby_attr_dirty=false;
    bool refreshing_auth=false;
    bool device_id_created=false;
    bool in_game=false;
    unsigned local_slot=0;
    std::uint16_t reserved_players=0;     // local guests' seats (EosMultiplayer::set_reserved_players)
    std::uint64_t next_lobby_attr_ms=0;
    std::vector<std::string> overflow;    // members without a seat (the party is full)
    std::uint64_t last_tick_ms=0,next_login_retry_ms=0,login_backoff_ms=500;
    std::uint64_t next_roster_refresh_ms=0;
    std::string player_name,build_id,current_lobby,status,error_text,room_name;
    std::vector<SearchRoom> search_rooms;
    std::vector<EosRoom> public_rooms;
    std::vector<EosMember> roster;
    std::map<std::string,EOS_ProductUserId> current_members;
    std::vector<EosPacket> packets;
    enum class PendingOperation {None,Host,Search};
    PendingOperation pending_operation=PendingOperation::None;

    ~Impl() {
        clear_search();
        remove_notifications();
        if(!platform)return;
        // EOS_Platform_Release reads a null pointer inside the SDK while a device or Connect sign-in is unanswered: a
        // game closed within about a second of its start crashed there (2026-12-29). The handle is then left to the end
        // of the process. Its callbacks only run from EOS_Platform_Tick, which nobody calls any more.
        if(authenticating&&runtime)runtime->platform_left_open=true;
        else EOS_Platform_Release(platform);
    }

    void remove_notifications() {
        if(incoming!=EOS_INVALID_NOTIFICATIONID&&p2p)
            EOS_P2P_RemoveNotifyPeerConnectionRequest(p2p,incoming);
        if(ping_incoming!=EOS_INVALID_NOTIFICATIONID&&p2p)
            EOS_P2P_RemoveNotifyPeerConnectionRequest(p2p,ping_incoming);
        ping_incoming=EOS_INVALID_NOTIFICATIONID;
        if(expiration!=EOS_INVALID_NOTIFICATIONID&&connect)
            EOS_Connect_RemoveNotifyAuthExpiration(connect,expiration);
        if(member_status!=EOS_INVALID_NOTIFICATIONID&&lobby)
            EOS_Lobby_RemoveNotifyLobbyMemberStatusReceived(lobby,member_status);
        if(member_update!=EOS_INVALID_NOTIFICATIONID&&lobby)
            EOS_Lobby_RemoveNotifyLobbyMemberUpdateReceived(lobby,member_update);
        if(lobby_update!=EOS_INVALID_NOTIFICATIONID&&lobby)
            EOS_Lobby_RemoveNotifyLobbyUpdateReceived(lobby,lobby_update);
        incoming=expiration=member_status=member_update=lobby_update=EOS_INVALID_NOTIFICATIONID;
    }

    void report(const char* operation,EOS_EResult result,bool fatal) {
        error_text=result_status(operation,result);
        status=error_text;
        if(fatal)failed=true;
    }

    void fail(const char* operation,EOS_EResult result) {
        report(operation,result,true);
        pending=false;
    }

    void clear_search() {
        clear_search_rooms_only();
        if(search) {
            EOS_LobbySearch_Release(search);
            search=nullptr;
        }
        searching=false;
        search_cancel_requested=false;
    }

    void clear_search_rooms_only() {
        for(auto& room:search_rooms)
            if(room.details)EOS_LobbyDetails_Release(room.details);
        search_rooms.clear();
        public_rooms.clear();
    }

    bool initialize(const std::filesystem::path& path,std::string& error) {
        std::ifstream file;
        std::istringstream embedded;
        std::istream* source=&file;
        std::string origin=path.string();
        if(path.empty()) {
#ifdef GDL_EOS_EMBEDDED
            embedded.str(GDL_EOS_EMBEDDED_CONFIG);
            source=&embedded;
            origin="the built-in EOS configuration";
#else
            error="This build has no built-in EOS configuration";
            return false;
#endif
        } else {
            file.open(path);
            if(!file) {
                error="Cannot open EOS configuration "+origin;
                return false;
            }
        }
        std::istream& in=*source;
        std::map<std::string,std::string> config;
        for(std::string line;std::getline(in,line);) {
            if(!line.empty()&&line.back()=='\r')line.pop_back();
            const auto split=line.find('=');
            if(split!=std::string::npos)config[line.substr(0,split)]=line.substr(split+1);
        }
        for(const char* key:{"ProductId","SandboxId","DeploymentId","ClientId","ClientSecret"})
            if(config[key].empty()) {
                error=std::string("Missing ")+key+" in "+origin;
                return false;
            }

        if(!runtime){static Runtime shared;runtime=&shared;}
        if(!success(runtime->result)) {
            error=EOS_EResult_ToString(runtime->result);
            return false;
        }
        EOS_Platform_Options options{EOS_PLATFORM_OPTIONS_API_LATEST};
        options.ProductId=config["ProductId"].c_str();
        options.SandboxId=config["SandboxId"].c_str();
        options.DeploymentId=config["DeploymentId"].c_str();
        options.ClientCredentials={config["ClientId"].c_str(),config["ClientSecret"].c_str()};
        options.Flags=EOS_PF_DISABLE_OVERLAY;
        options.TickBudgetInMilliseconds=2;
        platform=EOS_Platform_Create(&options);
        if(!platform) {
            error="EOS could not open the configured deployment";
            return false;
        }
        connect=EOS_Platform_GetConnectInterface(platform);
        lobby=EOS_Platform_GetLobbyInterface(platform);
        p2p=EOS_Platform_GetP2PInterface(platform);
        if(!connect||!lobby||!p2p) {
            error="EOS did not provide the required Connect, Lobby and P2P interfaces";
            EOS_Platform_Release(platform);
            platform=nullptr;
            return false;
        }
        opened=true;
        status="Signing in to Epic Online Services...";
        return true;
    }

    bool is_lobby_member(EOS_ProductUserId user) const {
        const auto id=product_id(user);
        if(id.empty()||current_lobby.empty()||!local)return false;
        if(current_members.find(id)!=current_members.end())return true;

        EOS_HLobbyDetails details=nullptr;
        EOS_Lobby_CopyLobbyDetailsHandleOptions copy{
            EOS_LOBBY_COPYLOBBYDETAILSHANDLE_API_LATEST,current_lobby.c_str(),local};
        if(!success(EOS_Lobby_CopyLobbyDetailsHandle(lobby,&copy,&details))||!details)return false;
        EOS_LobbyDetails_GetMemberCountOptions count_options{
            EOS_LOBBYDETAILS_GETMEMBERCOUNT_API_LATEST};
        const auto count=EOS_LobbyDetails_GetMemberCount(details,&count_options);
        bool found=false;
        for(std::uint32_t index=0;index<count&&!found;++index) {
            EOS_LobbyDetails_GetMemberByIndexOptions member_options{
                EOS_LOBBYDETAILS_GETMEMBERBYINDEX_API_LATEST,index};
            found=product_id(EOS_LobbyDetails_GetMemberByIndex(details,&member_options))==id;
        }
        EOS_LobbyDetails_Release(details);
        return found;
    }

    std::uint32_t lobby_member_count() const {
        if(current_lobby.empty()||!local)return 0;
        EOS_HLobbyDetails details=nullptr;
        EOS_Lobby_CopyLobbyDetailsHandleOptions copy{
            EOS_LOBBY_COPYLOBBYDETAILSHANDLE_API_LATEST,current_lobby.c_str(),local};
        if(!success(EOS_Lobby_CopyLobbyDetailsHandle(lobby,&copy,&details))||!details)return 0;
        EOS_LobbyDetails_GetMemberCountOptions count_options{
            EOS_LOBBYDETAILS_GETMEMBERCOUNT_API_LATEST};
        const auto count=EOS_LobbyDetails_GetMemberCount(details,&count_options);
        EOS_LobbyDetails_Release(details);
        return count;
    }

    void register_notifications() {
        if(incoming==EOS_INVALID_NOTIFICATIONID&&p2p&&local) {
            EOS_P2P_AddNotifyPeerConnectionRequestOptions options{
                EOS_P2P_ADDNOTIFYPEERCONNECTIONREQUEST_API_LATEST,local,&socket};
            incoming=EOS_P2P_AddNotifyPeerConnectionRequest(
                p2p,&options,this,[](const EOS_P2P_OnIncomingConnectionRequestInfo* data) {
                    if(!data||!data->ClientData)return;
                    auto& self=*static_cast<Impl*>(data->ClientData);
                    if(self.leaving||data->LocalUserId!=self.local||
                       !same_socket(data->SocketId,self.socket)||
                       !self.is_lobby_member(data->RemoteUserId))
                        return;
                    EOS_P2P_AcceptConnectionOptions accept{
                        EOS_P2P_ACCEPTCONNECTION_API_LATEST,self.local,
                        data->RemoteUserId,&self.socket};
                    const auto result=EOS_P2P_AcceptConnection(self.p2p,&accept);
                    if(!success(result))self.report("Accept P2P connection",result,false);
                });
        }
        if(ping_incoming==EOS_INVALID_NOTIFICATIONID&&p2p&&local) {
            EOS_P2P_AddNotifyPeerConnectionRequestOptions options{
                EOS_P2P_ADDNOTIFYPEERCONNECTIONREQUEST_API_LATEST,local,&ping_socket};
            // Anyone may ping a public host: the socket only ever echoes a 7-byte stamp.
            ping_incoming=EOS_P2P_AddNotifyPeerConnectionRequest(
                p2p,&options,this,[](const EOS_P2P_OnIncomingConnectionRequestInfo* data) {
                    if(!data||!data->ClientData)return;
                    auto& self=*static_cast<Impl*>(data->ClientData);
                    if(self.leaving||!self.host_role||self.current_lobby.empty()||data->LocalUserId!=self.local||
                       !same_socket(data->SocketId,self.ping_socket))
                        return;
                    EOS_P2P_AcceptConnectionOptions accept{
                        EOS_P2P_ACCEPTCONNECTION_API_LATEST,self.local,data->RemoteUserId,&self.ping_socket};
                    EOS_P2P_AcceptConnection(self.p2p,&accept);
                });
        }
        if(expiration==EOS_INVALID_NOTIFICATIONID&&connect) {
            EOS_Connect_AddNotifyAuthExpirationOptions options{
                EOS_CONNECT_ADDNOTIFYAUTHEXPIRATION_API_LATEST};
            expiration=EOS_Connect_AddNotifyAuthExpiration(
                connect,&options,this,[](const EOS_Connect_AuthExpirationCallbackInfo* data) {
                    if(!data||!data->ClientData)return;
                    auto& self=*static_cast<Impl*>(data->ClientData);
                    if(data->LocalUserId==self.local) {
                        // EOS fires AuthExpiration ~10 min before actual expiry so we can refresh seamlessly;
                        // keep logged_in=true so active P2P lockstep traffic continues uninterrupted during refresh.
                        self.failed=false;
                        self.login_backoff_ms=500;
                        self.next_login_retry_ms=0;
                        self.status="Refreshing Epic Online Services sign-in...";
                        if(!self.authenticating)self.login(true);
                    }
                });
        }
        if(member_status==EOS_INVALID_NOTIFICATIONID&&lobby) {
            EOS_Lobby_AddNotifyLobbyMemberStatusReceivedOptions options{
                EOS_LOBBY_ADDNOTIFYLOBBYMEMBERSTATUSRECEIVED_API_LATEST};
            member_status=EOS_Lobby_AddNotifyLobbyMemberStatusReceived(
                lobby,&options,this,[](const EOS_Lobby_LobbyMemberStatusReceivedCallbackInfo* data) {
                    if(!data||!data->ClientData||!data->LobbyId)return;
                    auto& self=*static_cast<Impl*>(data->ClientData);
                    if(self.current_lobby!=data->LobbyId)return;
                    self.roster_dirty=true;
                    if(data->TargetUserId==self.local&&
                       (data->CurrentStatus==EOS_ELobbyMemberStatus::EOS_LMS_KICKED||
                        data->CurrentStatus==EOS_ELobbyMemberStatus::EOS_LMS_CLOSED))
                        self.finish_leave("Removed from public lobby");
                });
        }
        if(member_update==EOS_INVALID_NOTIFICATIONID&&lobby) {
            EOS_Lobby_AddNotifyLobbyMemberUpdateReceivedOptions options{
                EOS_LOBBY_ADDNOTIFYLOBBYMEMBERUPDATERECEIVED_API_LATEST};
            member_update=EOS_Lobby_AddNotifyLobbyMemberUpdateReceived(
                lobby,&options,this,[](const EOS_Lobby_LobbyMemberUpdateReceivedCallbackInfo* data) {
                    if(data&&data->ClientData&&data->LobbyId) {
                        auto& self=*static_cast<Impl*>(data->ClientData);
                        if(self.current_lobby==data->LobbyId)self.roster_dirty=true;
                    }
                });
        }
        if(lobby_update==EOS_INVALID_NOTIFICATIONID&&lobby) {
            EOS_Lobby_AddNotifyLobbyUpdateReceivedOptions options{
                EOS_LOBBY_ADDNOTIFYLOBBYUPDATERECEIVED_API_LATEST};
            lobby_update=EOS_Lobby_AddNotifyLobbyUpdateReceived(
                lobby,&options,this,[](const EOS_Lobby_LobbyUpdateReceivedCallbackInfo* data) {
                    if(data&&data->ClientData&&data->LobbyId) {
                        auto& self=*static_cast<Impl*>(data->ClientData);
                        if(self.current_lobby==data->LobbyId)self.roster_dirty=true;
                    }
                });
        }
    }

    void retry_login(EOS_EResult result) {
        const bool was_refresh=refreshing_auth;
        authenticating=false;
        refreshing_auth=false;
        // During proactive AuthExpiration refresh (~10 min early), keep logged_in=true on transient errors
        // so active P2P lockstep traffic is not torn down while we retry.
        if(!(was_refresh&&transient(result)))logged_in=false;
        report("EOS login",result,!transient(result));
        if(transient(result)) {
            next_login_retry_ms=last_tick_ms+
                std::min<std::uint64_t>(login_backoff_ms,30000);
            login_backoff_ms=std::min<std::uint64_t>(login_backoff_ms*2,30000);
        } else {
            next_login_retry_ms=0;
        }
    }

    void signed_in(EOS_ProductUserId user) {
        authenticating=false;
        refreshing_auth=false;
        logged_in=true;
        local=user;
        failed=false;
        error_text.clear();
        next_login_retry_ms=0;
        login_backoff_ms=500;
        status="Epic Online Services ready";
        register_notifications();
        if(pending_operation==PendingOperation::Host) {
            pending_operation=PendingOperation::None;
            create_lobby();
        } else if(pending_operation==PendingOperation::Search) {
            pending_operation=PendingOperation::None;
            find_lobbies();
        }
    }

    // refresh: sign in again while signed in (auth expiration); logged_in stays set until the answer.
    void login(bool refresh=false) {
        if(!connect||authenticating||(logged_in&&!refresh))return;
        authenticating=true;
        refreshing_auth=refresh;
        failed=false;
        status=local?"Refreshing Epic Online Services sign-in...":
                    "Signing in to Epic Online Services...";
        EOS_Connect_Credentials credentials{
            EOS_CONNECT_CREDENTIALS_API_LATEST,nullptr,
            EOS_EExternalCredentialType::EOS_ECT_DEVICEID_ACCESS_TOKEN};
        EOS_Connect_UserLoginInfo user{
            EOS_CONNECT_USERLOGININFO_API_LATEST,player_name.c_str()};
        EOS_Connect_LoginOptions options{EOS_CONNECT_LOGIN_API_LATEST,&credentials,&user};
        EOS_Connect_Login(connect,&options,this,[](const EOS_Connect_LoginCallbackInfo* data) {
            if(!data||!data->ClientData)return;
            auto& self=*static_cast<Impl*>(data->ClientData);
            if(success(data->ResultCode)) {
                self.signed_in(data->LocalUserId);
                return;
            }
            if(data->ResultCode==EOS_EResult::EOS_InvalidUser&&data->ContinuanceToken) {
                EOS_Connect_CreateUserOptions create{
                    EOS_CONNECT_CREATEUSER_API_LATEST,data->ContinuanceToken};
                EOS_Connect_CreateUser(self.connect,&create,&self,
                    [](const EOS_Connect_CreateUserCallbackInfo* result) {
                        if(!result||!result->ClientData)return;
                        auto& owner=*static_cast<Impl*>(result->ClientData);
                        if(success(result->ResultCode))owner.signed_in(result->LocalUserId);
                        else owner.retry_login(result->ResultCode);
                    });
                return;
            }
            self.retry_login(data->ResultCode);
        });
    }

    void device_login() {
        if(!connect||authenticating||logged_in)return;
        if(device_id_created) {
            login();
            return;
        }
        authenticating=true;
        EOS_Connect_CreateDeviceIdOptions options{
            EOS_CONNECT_CREATEDEVICEID_API_LATEST,"Windows PC"};
        EOS_Connect_CreateDeviceId(connect,&options,this,
            [](const EOS_Connect_CreateDeviceIdCallbackInfo* data) {
                if(!data||!data->ClientData)return;
                auto& self=*static_cast<Impl*>(data->ClientData);
                self.authenticating=false;
                if(success(data->ResultCode)||
                   data->ResultCode==EOS_EResult::EOS_DuplicateNotAllowed) {
                    self.device_id_created=true;
                    self.login();
                } else {
                    self.report("EOS device sign-in",data->ResultCode,!transient(data->ResultCode));
                    if(transient(data->ResultCode))
                        self.next_login_retry_ms=self.last_tick_ms+self.login_backoff_ms;
                }
            });
    }

    void update_member_name() {
        if(!local||current_lobby.empty()||leaving||member_update_pending)
            return;
        EOS_Lobby_UpdateLobbyModificationOptions modification{
            EOS_LOBBY_UPDATELOBBYMODIFICATION_API_LATEST,local,current_lobby.c_str()};
        EOS_HLobbyModification change=nullptr;
        const auto make_result=EOS_Lobby_UpdateLobbyModification(lobby,&modification,&change);
        if(!success(make_result)) {
            report("Update lobby member",make_result,false);
            member_slot_dirty=true;
            return;
        }
        const auto add=[&](const char* key,const std::string& value) {
            EOS_Lobby_AttributeData attribute_data{EOS_LOBBY_ATTRIBUTEDATA_API_LATEST,key};
            attribute_data.ValueType=EOS_ELobbyAttributeType::EOS_AT_STRING;
            attribute_data.Value.AsUtf8=value.c_str();
            EOS_LobbyModification_AddMemberAttributeOptions attribute_options{
                EOS_LOBBYMODIFICATION_ADDMEMBERATTRIBUTE_API_LATEST,&attribute_data};
            attribute_options.Visibility=EOS_ELobbyAttributeVisibility::EOS_LAT_PUBLIC;
            return EOS_LobbyModification_AddMemberAttribute(change,&attribute_options);
        };
        auto update_result=add(kMemberNameAttribute,player_name);
        if(success(update_result)) {
            const std::string slot(1,char('0'+local_slot));
            update_result=add(kMemberSlotAttribute,slot);
        }
        if(!success(update_result)) {
            EOS_LobbyModification_Release(change);
            report("Set lobby member attributes",update_result,false);
            member_slot_dirty=true;
            return;
        }
        member_update_pending=true;
        EOS_Lobby_UpdateLobbyOptions update{EOS_LOBBY_UPDATELOBBY_API_LATEST,change};
        EOS_Lobby_UpdateLobby(lobby,&update,this,[](const EOS_Lobby_UpdateLobbyCallbackInfo* data) {
            if(!data||!data->ClientData)return;
            auto& self=*static_cast<Impl*>(data->ClientData);
            self.member_update_pending=false;
            if(!data->LobbyId||self.current_lobby!=data->LobbyId)return;
            if(success(data->ResultCode)) {
                self.member_slot_dirty=false;
                self.roster_dirty=true;
            } else {
                self.member_slot_dirty=true;
                self.report("Publish lobby member attributes",data->ResultCode,false);
                self.next_roster_refresh_ms=self.last_tick_ms+500;
            }
        });
        EOS_LobbyModification_Release(change);
    }

    static std::uint16_t parse_reserved_mask(const std::string& text) {
        if(text.empty()||text.size()>2)return 0;
        unsigned v=0;
        for(char c:text){if(c<'0'||c>'9')return 0;v=v*10u+unsigned(c-'0');}
        return std::uint16_t(v&0xFu);
    }

    static unsigned popcount16(std::uint16_t mask) {
        unsigned n=0;
        while(mask){mask=std::uint16_t(mask&(mask-1u));++n;}
        return n;
    }

    void update_lobby_attributes() {
        if(!local||current_lobby.empty()||!host_role||leaving)return;
        if(lobby_attr_pending){lobby_attr_dirty=true;return;}
        EOS_Lobby_UpdateLobbyModificationOptions modification{
            EOS_LOBBY_UPDATELOBBYMODIFICATION_API_LATEST,local,current_lobby.c_str()};
        EOS_HLobbyModification change=nullptr;
        const auto make_result=EOS_Lobby_UpdateLobbyModification(lobby,&modification,&change);
        if(!success(make_result)) {
            lobby_attr_dirty=true;next_lobby_attr_ms=last_tick_ms+500;
            report("Update lobby attributes",make_result,false);
            return;
        }
        auto add=[&](const char* key,const std::string& value) {
            EOS_Lobby_AttributeData attribute_data{EOS_LOBBY_ATTRIBUTEDATA_API_LATEST,key};
            attribute_data.ValueType=EOS_ELobbyAttributeType::EOS_AT_STRING;
            attribute_data.Value.AsUtf8=value.c_str();
            EOS_LobbyModification_AddAttributeOptions add_options{
                EOS_LOBBYMODIFICATION_ADDATTRIBUTE_API_LATEST,&attribute_data};
            add_options.Visibility=EOS_ELobbyAttributeVisibility::EOS_LAT_PUBLIC;
            return EOS_LobbyModification_AddAttribute(change,&add_options);
        };
        EOS_EResult update_result=add(kNameAttribute,room_name.empty()?player_name+"'s game":room_name);
        if(success(update_result))update_result=add(kBuildAttribute,build_id);
        if(success(update_result))update_result=add(kProtocolAttribute,kProtocol);
        if(success(update_result))update_result=add(kStateAttribute,in_game?"playing":"lobby");
        if(success(update_result))update_result=add(kReservedAttribute,std::to_string(reserved_players&0xFu));
        if(!success(update_result)) {
            EOS_LobbyModification_Release(change);
            lobby_attr_dirty=true;next_lobby_attr_ms=last_tick_ms+500;
            report("Set lobby attributes",update_result,false);
            return;
        }
        lobby_attr_pending=true;
        lobby_attr_dirty=false;
        EOS_Lobby_UpdateLobbyOptions update{EOS_LOBBY_UPDATELOBBY_API_LATEST,change};
        EOS_Lobby_UpdateLobby(lobby,&update,this,
            [](const EOS_Lobby_UpdateLobbyCallbackInfo* data) {
                if(!data||!data->ClientData)return;
                auto& self=*static_cast<Impl*>(data->ClientData);
                self.lobby_attr_pending=false;
                if(!data->LobbyId||self.current_lobby!=data->LobbyId)return;
                if(success(data->ResultCode)) {
                    if(!self.error_text.empty())self.error_text.clear();
                    self.status="Public lobby online";
                    self.roster_dirty=true;
                } else {
                    self.lobby_attr_dirty=true;
                    self.next_lobby_attr_ms=self.last_tick_ms+500;
                    self.report("Publish lobby attributes",data->ResultCode,false);
                }
            });
        EOS_LobbyModification_Release(change);
    }

    void create_lobby() {
        if(!logged_in) {
            pending_operation=PendingOperation::Host;
            device_login();
            return;
        }
        if(!current_lobby.empty()||leaving||pending)return;
        pending=true;
        failed=false;
        host_role=true;
        local_slot=0;
        status="Creating public lobby...";
        EOS_Lobby_CreateLobbyOptions options{EOS_LOBBY_CREATELOBBY_API_LATEST};
        options.LocalUserId=local;
        options.MaxLobbyMembers=4;
        options.PermissionLevel=EOS_ELobbyPermissionLevel::EOS_LPL_PUBLICADVERTISED;
        options.BucketId=kBucket;
        options.bDisableHostMigration=EOS_FALSE;
        EOS_Lobby_CreateLobby(lobby,&options,this,
            [](const EOS_Lobby_CreateLobbyCallbackInfo* data) {
                if(!data||!data->ClientData)return;
                auto& self=*static_cast<Impl*>(data->ClientData);
                self.pending=false;
                if(!success(data->ResultCode)) {
                    self.host_role=false;
                    self.fail("Create public lobby",data->ResultCode);
                    self.leave_requested=false;
                    return;
                }
                self.current_lobby=data->LobbyId?data->LobbyId:"";
                self.roster_dirty=true;
                self.member_slot_dirty=true;
                if(self.leave_requested) {
                    self.leave_requested=false;
                    self.begin_leave();
                } else {
                    self.update_lobby_attributes();
                    self.update_member_name();
                }
            });
    }

    void find_lobbies() {
        if(!logged_in) {
            pending_operation=PendingOperation::Search;
            device_login();
            return;
        }
        if(searching)return;
        // Keep the current results on screen until the new ones arrive (the callback
        // replaces them): the browser refreshes every 10 s and must not blank meanwhile.
        if(search){EOS_LobbySearch_Release(search);search=nullptr;}
        search_cancel_requested=false;
        EOS_Lobby_CreateLobbySearchOptions create{
            EOS_LOBBY_CREATELOBBYSEARCH_API_LATEST,EOS_LOBBY_MAX_SEARCH_RESULTS};
        const auto create_result=EOS_Lobby_CreateLobbySearch(lobby,&create,&search);
        if(!success(create_result)) {
            report("Create lobby search",create_result,true);
            return;
        }
        EOS_Lobby_AttributeData bucket{EOS_LOBBY_ATTRIBUTEDATA_API_LATEST};
        bucket.Key=EOS_LOBBY_SEARCH_BUCKET_ID;
        bucket.ValueType=EOS_ELobbyAttributeType::EOS_AT_STRING;
        bucket.Value.AsUtf8=kBucket;
        EOS_LobbySearch_SetParameterOptions parameter{
            EOS_LOBBYSEARCH_SETPARAMETER_API_LATEST,&bucket,EOS_EComparisonOp::EOS_CO_EQUAL};
        const auto parameter_result=EOS_LobbySearch_SetParameter(search,&parameter);
        if(!success(parameter_result)) {
            report("Filter lobby search",parameter_result,true);
            clear_search();
            return;
        }
        searching=true;
        status="Searching public lobbies...";
        EOS_LobbySearch_FindOptions find{EOS_LOBBYSEARCH_FIND_API_LATEST,local};
        EOS_LobbySearch_Find(search,&find,this,
            [](const EOS_LobbySearch_FindCallbackInfo* data) {
                if(!data||!data->ClientData)return;
                auto& self=*static_cast<Impl*>(data->ClientData);
                self.searching=false;
                if(!self.search) return;
                if(self.search_cancel_requested) {
                    self.clear_search();
                    self.status="Lobby search cancelled";
                    return;
                }
                if(!success(data->ResultCode)) {
                    self.report("Search public lobbies",data->ResultCode,true);
                    self.clear_search();
                    return;
                }
                self.clear_search_rooms_only();
                EOS_LobbySearch_GetSearchResultCountOptions count_options{
                    EOS_LOBBYSEARCH_GETSEARCHRESULTCOUNT_API_LATEST};
                const auto count=EOS_LobbySearch_GetSearchResultCount(self.search,&count_options);
                for(std::uint32_t index=0;index<count;++index) {
                    EOS_HLobbyDetails details=nullptr;
                    EOS_LobbySearch_CopySearchResultByIndexOptions copy{
                        EOS_LOBBYSEARCH_COPYSEARCHRESULTBYINDEX_API_LATEST,index};
                    if(!success(EOS_LobbySearch_CopySearchResultByIndex(
                           self.search,&copy,&details))||!details)
                        continue;
                    EOS_LobbyDetails_CopyInfoOptions info_options{
                        EOS_LOBBYDETAILS_COPYINFO_API_LATEST};
                    EOS_LobbyDetails_Info* info=nullptr;
                    if(!success(EOS_LobbyDetails_CopyInfo(details,&info_options,&info))||!info) {
                        EOS_LobbyDetails_Release(details);
                        continue;
                    }
                    SearchRoom room;
                    room.details=details;
                    room.value.id=info->LobbyId?info->LobbyId:"";
                    room.value.name=attribute(details,kNameAttribute);
                    const unsigned eos_members=info->AvailableSlots<info->MaxMembers?info->MaxMembers-info->AvailableSlots:0;
                    const unsigned local_guests=popcount16(parse_reserved_mask(attribute(details,kReservedAttribute)));
                    room.value.members=std::min<unsigned>(info->MaxMembers,eos_members+local_guests);
                    room.value.max_members=info->MaxMembers;
                    room.value.compatible=
                        attribute(details,kBuildAttribute)==self.build_id&&
                        attribute(details,kProtocolAttribute)==kProtocol;
                    room.value.in_progress=attribute(details,kStateAttribute)=="playing";
                    EOS_LobbyDetails_GetLobbyOwnerOptions owner_options{EOS_LOBBYDETAILS_GETLOBBYOWNER_API_LATEST};
                    room.owner=EOS_LobbyDetails_GetLobbyOwner(details,&owner_options);
                    if(const auto probe=self.ping_probes.find(room.value.id);probe!=self.ping_probes.end()&&!probe->second.samples.empty())
                        room.value.ping_ms=*std::min_element(probe->second.samples.begin(),probe->second.samples.end());
                    EOS_LobbyDetails_Info_Release(info);
                    self.search_rooms.push_back(room);
                    self.public_rooms.push_back(room.value);
                }
                self.status=self.public_rooms.empty()?
                    "No public lobbies found":"Public lobbies found";
                ++self.search_generation;
                self.retarget_pings();
                EOS_LobbySearch_Release(self.search);
                self.search=nullptr;
            });
    }

    void refresh_roster() {
        if(current_lobby.empty()||!local||leaving)return;
        EOS_HLobbyDetails details=nullptr;
        EOS_Lobby_CopyLobbyDetailsHandleOptions copy{
            EOS_LOBBY_COPYLOBBYDETAILSHANDLE_API_LATEST,current_lobby.c_str(),local};
        const auto copy_result=EOS_Lobby_CopyLobbyDetailsHandle(lobby,&copy,&details);
        if(!success(copy_result)||!details) {
            if(copy_result==EOS_EResult::EOS_NotFound)finish_leave("Public lobby closed");
            else report("Read public lobby",copy_result,false);
            return;
        }

        EOS_LobbyDetails_GetLobbyOwnerOptions owner_options{
            EOS_LOBBYDETAILS_GETLOBBYOWNER_API_LATEST};
        const auto owner=EOS_LobbyDetails_GetLobbyOwner(details,&owner_options);
        EOS_LobbyDetails_GetMemberCountOptions count_options{
            EOS_LOBBYDETAILS_GETMEMBERCOUNT_API_LATEST};
        const auto count=EOS_LobbyDetails_GetMemberCount(details,&count_options);
        struct Candidate {
            EosMember member;
            EOS_ProductUserId id;
            bool has_slot=false;
            unsigned requested_slot=0;
            bool assigned=false;
        };
        std::vector<Candidate> candidates;
        current_members.clear();
        for(std::uint32_t index=0;index<count;++index) {
            EOS_LobbyDetails_GetMemberByIndexOptions member_options{
                EOS_LOBBYDETAILS_GETMEMBERBYINDEX_API_LATEST,index};
            const auto id=EOS_LobbyDetails_GetMemberByIndex(details,&member_options);
            const auto text=product_id(id);
            if(text.empty())continue;
            Candidate candidate;
            candidate.id=id;
            candidate.member={text,member_attribute(details,id,kMemberNameAttribute),
                              0,id==local,id==owner};
            if(!candidate.member.local) {   // peer-published text: bounded, no control characters
                if(candidate.member.name.size()>63)candidate.member.name.resize(63);
                for(auto& c:candidate.member.name)if(static_cast<unsigned char>(c)<32)c=' ';
            }
            if(candidate.member.name.empty())
                candidate.member.name=candidate.member.id.substr(
                    0,std::min<std::size_t>(8,candidate.member.id.size()));
            candidate.has_slot=member_slot(details,id,candidate.requested_slot);
            candidates.push_back(std::move(candidate));
            current_members.emplace(text,id);
        }
        std::sort(candidates.begin(),candidates.end(),
            [](const Candidate& a,const Candidate& b) {
                if(a.member.owner!=b.member.owner)return a.member.owner>b.member.owner;
                return a.member.id<b.member.id;
            });

        const std::uint16_t effective_reserved=local==owner
            ? std::uint16_t(reserved_players&0xFu)
            : std::uint16_t(reserved_players|parse_reserved_mask(attribute(details,kReservedAttribute)));
        std::array<bool,4> used{};
        for(auto& candidate:candidates) {
            if(candidate.assigned||!candidate.has_slot||
               candidate.requested_slot>=used.size()||
               used[candidate.requested_slot]||
               (effective_reserved&(1u<<candidate.requested_slot)))
                continue;
            candidate.member.player=candidate.requested_slot;
            candidate.assigned=true;
            used[candidate.requested_slot]=true;
        }
        for(auto& candidate:candidates) {
            if(candidate.assigned)continue;
            for(unsigned slot=0;slot<used.size();++slot)
                if(!used[slot]&&!(effective_reserved&(1u<<slot))) {   // local guests' seats are taken (set_reserved_players / GDL_RESERVED)
                    candidate.member.player=slot;
                    candidate.assigned=true;
                    used[slot]=true;
                    break;
                }
        }

        // no seat left for a member (local guests hold the rest): the host lets it go (tick() kicks it)
        overflow.clear();
        for(const auto& candidate:candidates)if(!candidate.assigned&&!candidate.member.local)overflow.push_back(candidate.member.id);
        const bool was_host=host_role;
        host_role=false;
        std::vector<EosMember> members;
        for(const auto& candidate:candidates) {
            if(!candidate.assigned)continue;
            if(candidate.member.local) {
                host_role=candidate.member.owner;
                if(local_slot!=candidate.member.player)member_slot_dirty=true;
                local_slot=candidate.member.player;
                member_slot_dirty=member_slot_dirty||
                    !candidate.has_slot||candidate.requested_slot!=candidate.member.player||
                    candidate.member.name!=player_name;
            }
            members.push_back(candidate.member);
        }
        std::sort(members.begin(),members.end(),
            [](const EosMember& a,const EosMember& b) {return a.player<b.player;});
        roster=std::move(members);
        roster_dirty=false;
        next_roster_refresh_ms=last_tick_ms+500;
        EOS_LobbyDetails_Release(details);
        if(host_role&&!was_host)update_lobby_attributes();
        if(member_slot_dirty&&!member_update_pending)update_member_name();
    }

    void drain_packets() {
        EOS_P2P_ReceivePacketOptions options{
            EOS_P2P_RECEIVEPACKET_API_LATEST,local,EOS_P2P_MAX_PACKET_SIZE,nullptr};
        for(unsigned channel=0;channel<2;++channel) {
            const auto selected=std::uint8_t(channel);
            options.RequestedChannel=&selected;
            for(unsigned count=0;count<256;++count) {
                // A full queue leaves the rest with EOS for the next tick: a reliable packet taken and then dropped
                // here would be lost for good (a broken checkpoint stream or a lockstep that never gets its tick).
                if(packets.size()>=kMaxQueuedPackets){status="P2P packet queue full; catching up";break;}
                std::array<std::uint8_t,EOS_P2P_MAX_PACKET_SIZE> bytes{};
                EOS_ProductUserId from=nullptr;
                EOS_P2P_SocketId source{};
                std::uint8_t received=0;
                std::uint32_t size=0;
                const auto result=EOS_P2P_ReceivePacket(
                    p2p,&options,&from,&source,&received,bytes.data(),&size);
                if(result==EOS_EResult::EOS_NotFound)break;
                if(!success(result)) {
                    report("Receive P2P packet",result,false);
                    break;
                }
                if(size>bytes.size()||received>=2) {
                    report("Receive P2P packet",EOS_EResult::EOS_InvalidParameters,false);
                    continue;
                }
                const auto sender=product_id(from);
                if(!same_socket(&source,socket)||
                   current_members.find(sender)==current_members.end())
                    continue;
                packets.push_back({sender,{bytes.begin(),bytes.begin()+std::ptrdiff_t(size)},received==kControlChannel});
            }
        }
    }

    // Searcher: keep one probe per listed compatible lobby, forget the rest.
    void retarget_pings() {
        std::map<std::string,PingProbe> next;
        unsigned count=0;
        for(const auto& room:search_rooms) {
            if(!room.owner||room.owner==local||!room.value.compatible||count>=kPingRooms)continue;
            auto probe=ping_probes.find(room.value.id);
            PingProbe value=probe!=ping_probes.end()&&probe->second.owner==room.owner?std::move(probe->second):PingProbe{room.owner};
            next.emplace(room.value.id,std::move(value));
            ++count;
        }
        ping_probes=std::move(next);
    }
    void send_ping(EOS_ProductUserId to,std::uint8_t kind,std::uint32_t stamp) {
        const std::array<std::uint8_t,7> bytes{std::uint8_t('G'),std::uint8_t('P'),kind,std::uint8_t(stamp),
                                              std::uint8_t(stamp>>8),std::uint8_t(stamp>>16),std::uint8_t(stamp>>24)};
        EOS_P2P_SendPacketOptions options{
            EOS_P2P_SENDPACKET_API_LATEST,local,to,&ping_socket,kPingChannel,
            std::uint32_t(bytes.size()),bytes.data(),EOS_TRUE,
            EOS_EPacketReliability::EOS_PR_UnreliableUnordered,EOS_FALSE};
        EOS_P2P_SendPacket(p2p,&options);
    }
    void service_pings(std::uint64_t now_ms) {
        if(!p2p||!local||!logged_in)return;
        // Probe the browser's lobbies only while browsing (not while in a lobby of our own).
        if(current_lobby.empty()&&!pending&&!leaving)
            for(auto& [id,probe]:ping_probes) {
                if(now_ms<probe.next_ms)continue;
                probe.next_ms=now_ms+kPingIntervalMs;
                send_ping(probe.owner,0,std::uint32_t(now_ms));
            }
        EOS_P2P_ReceivePacketOptions options{
            EOS_P2P_RECEIVEPACKET_API_LATEST,local,EOS_P2P_MAX_PACKET_SIZE,&kPingChannel};
        for(unsigned count=0;count<128;++count) {
            std::array<std::uint8_t,EOS_P2P_MAX_PACKET_SIZE> bytes{};
            EOS_ProductUserId from=nullptr;EOS_P2P_SocketId source{};std::uint8_t channel=0;std::uint32_t size=0;
            const auto result=EOS_P2P_ReceivePacket(p2p,&options,&from,&source,&channel,bytes.data(),&size);
            if(result!=EOS_EResult::EOS_Success)break;
            if(size!=7||bytes[0]!='G'||bytes[1]!='P'||!same_socket(&source,ping_socket))continue;
            const std::uint32_t stamp=std::uint32_t(bytes[3])|std::uint32_t(bytes[4])<<8|
                                      std::uint32_t(bytes[5])<<16|std::uint32_t(bytes[6])<<24;
            if(bytes[2]==0) {
                if(!host_role||current_lobby.empty()||leaving)continue;
                if(now_ms>=ping_budget_ms+1000){ping_budget_ms=now_ms;ping_replies=0;}
                if(ping_replies++<kPingRepliesPerSecond)send_ping(from,1,stamp);
            } else if(bytes[2]==1) {
                const std::uint32_t rtt=std::uint32_t(now_ms)-stamp;
                if(rtt>=5000u)continue;
                for(auto& [id,probe]:ping_probes) {
                    if(probe.owner!=from)continue;
                    probe.samples.push_back(int(rtt));
                    while(probe.samples.size()>kPingSamples)probe.samples.pop_front();
                    const int best=*std::min_element(probe.samples.begin(),probe.samples.end());
                    for(auto& room:public_rooms)if(room.id==id)room.ping_ms=best;
                    for(auto& room:search_rooms)if(room.value.id==id)room.value.ping_ms=best;
                }
            }
        }
    }

    void finish_leave(const char* message) {
        if(local&&p2p) {
            if(!current_lobby.empty()) {
                EOS_P2P_CloseConnectionsOptions close{
                    EOS_P2P_CLOSECONNECTIONS_API_LATEST,local,&socket};
                EOS_P2P_CloseConnections(p2p,&close);
            }
            EOS_P2P_CloseConnectionsOptions close_ping{
                EOS_P2P_CLOSECONNECTIONS_API_LATEST,local,&ping_socket};
            EOS_P2P_CloseConnections(p2p,&close_ping);
        }
        current_lobby.clear();
        current_members.clear();
        roster.clear();
        packets.clear();
        ping_probes.clear();
        reserved_players=0;
        host_role=false;
        pending=false;
        leaving=false;
        leave_requested=false;
        member_update_pending=false;
        member_slot_dirty=false;
        lobby_attr_pending=false;
        lobby_attr_dirty=false;
        next_lobby_attr_ms=0;
        roster_dirty=false;
        next_roster_refresh_ms=0;
        status=message;
        pending_operation=PendingOperation::None;
    }

    void begin_leave() {
        if(leaving)return;
        if(pending||current_lobby.empty()) {
            if(pending||current_lobby.empty())leave_requested=true;
            if(!pending&&current_lobby.empty())finish_leave("Left public lobby");
            return;
        }
        const bool destroy_only_member=host_role&&lobby_member_count()==1;
        leaving=true;
        pending=true;
        packets.clear();
        status="Leaving public lobby...";
        if(local&&p2p) {
            EOS_P2P_CloseConnectionsOptions close{
                EOS_P2P_CLOSECONNECTIONS_API_LATEST,local,&socket};
            EOS_P2P_CloseConnections(p2p,&close);
            EOS_P2P_CloseConnectionsOptions close_ping{
                EOS_P2P_CLOSECONNECTIONS_API_LATEST,local,&ping_socket};
            EOS_P2P_CloseConnections(p2p,&close_ping);
        }
        if(destroy_only_member) {
            EOS_Lobby_DestroyLobbyOptions destroy{
                EOS_LOBBY_DESTROYLOBBY_API_LATEST,local,current_lobby.c_str()};
            EOS_Lobby_DestroyLobby(lobby,&destroy,this,
                [](const EOS_Lobby_DestroyLobbyCallbackInfo* data) {
                    if(!data||!data->ClientData)return;
                    auto& self=*static_cast<Impl*>(data->ClientData);
                    if(success(data->ResultCode)||
                       data->ResultCode==EOS_EResult::EOS_NotFound)
                        self.finish_leave("Left public lobby");
                    else {
                        self.report("Destroy public lobby",data->ResultCode,false);
                        self.finish_leave("Left public lobby");
                    }
                });
        } else {
            EOS_Lobby_LeaveLobbyOptions options{
                EOS_LOBBY_LEAVELOBBY_API_LATEST,local,current_lobby.c_str()};
            EOS_Lobby_LeaveLobby(lobby,&options,this,
                [](const EOS_Lobby_LeaveLobbyCallbackInfo* data) {
                    if(!data||!data->ClientData)return;
                    auto& self=*static_cast<Impl*>(data->ClientData);
                    if(success(data->ResultCode)||
                       data->ResultCode==EOS_EResult::EOS_NotFound)
                        self.finish_leave("Left public lobby");
                    else {
                        self.report("Leave public lobby",data->ResultCode,false);
                        self.finish_leave("Left public lobby");
                    }
                });
        }
    }
};

bool EosMultiplayer::has_builtin_config() {
#ifdef GDL_EOS_EMBEDDED
    return true;
#else
    return false;
#endif
}

EosMultiplayer::EosMultiplayer():impl_(std::make_unique<Impl>()) {}
EosMultiplayer::~EosMultiplayer()=default;

bool EosMultiplayer::open(const std::filesystem::path& config,const std::string& player_name,
                          const std::string& build_id,std::string& error) {
    if(impl_->opened) {
        error="EOS is already open";
        return false;
    }
    impl_->player_name=player_name;
    impl_->build_id=build_id;
    if(!impl_->initialize(config,error))return false;
    impl_->device_login();
    return true;
}

bool EosMultiplayer::host(const std::string& room_name) {
    if(!impl_->opened||impl_->pending||impl_->leaving||
       !impl_->current_lobby.empty()||impl_->searching) {
        impl_->status=!impl_->opened?"EOS is not open":
            !impl_->current_lobby.empty()?"Leave the current lobby before hosting":
            "An EOS operation is still in progress";
        return false;
    }
    impl_->failed=false;
    impl_->error_text.clear();
    impl_->leave_requested=false;
    impl_->room_name=room_name.substr(0,63);
    impl_->create_lobby();
    return true;
}

bool EosMultiplayer::busy() const {
    return impl_->pending||impl_->leaving||impl_->searching||impl_->authenticating;
}

bool EosMultiplayer::search() {
    // The title's presence refresh may already be searching: the same results serve the browser.
    if(impl_->opened&&impl_->searching&&!impl_->search_cancel_requested)return true;
    if(!impl_->opened||impl_->pending||impl_->leaving||impl_->searching) {
        impl_->status=!impl_->opened?"EOS is not open":"An EOS operation is still in progress";
        return false;
    }
    impl_->failed=false;
    impl_->error_text.clear();
    impl_->find_lobbies();
    return true;
}

bool EosMultiplayer::join(const std::string& lobby_id) {
    auto& self=*impl_;
    auto found=std::find_if(self.search_rooms.begin(),self.search_rooms.end(),
        [&](const SearchRoom& room) {return room.value.id==lobby_id;});
    if(found==self.search_rooms.end()||!found->value.compatible||found->value.members>=found->value.max_members||
       !self.logged_in||self.pending||self.searching||self.leaving||
       !self.current_lobby.empty()) {
        self.status=found==self.search_rooms.end()?"Lobby is no longer in search results":
            !found->value.compatible?"Lobby is incompatible with this build":
            found->value.members>=found->value.max_members?"Lobby is full; refresh the browser":
            "Cannot join lobby while another EOS operation is active";
        return false;
    }

    self.pending=true;
    self.failed=false;
    self.host_role=false;
    self.status="Joining public lobby...";
    EOS_Lobby_JoinLobbyOptions options{
        EOS_LOBBY_JOINLOBBY_API_LATEST,found->details,self.local};
    EOS_Lobby_JoinLobby(self.lobby,&options,&self,
        [](const EOS_Lobby_JoinLobbyCallbackInfo* data) {
            if(!data||!data->ClientData)return;
            auto& self=*static_cast<Impl*>(data->ClientData);
            self.pending=false;
            if(!success(data->ResultCode)) {
                self.fail("Join public lobby",data->ResultCode);
                self.leave_requested=false;
                return;
            }
            self.current_lobby=data->LobbyId?data->LobbyId:"";
            self.roster_dirty=true;
            self.status="Joined public lobby";
            self.member_slot_dirty=true;
            if(self.leave_requested) {
                self.leave_requested=false;
                self.begin_leave();
            }
        });
    return true;
}

void EosMultiplayer::leave() {
    impl_->begin_leave();
}

void EosMultiplayer::set_player_name(const std::string& name) {
    if(!name.empty())impl_->player_name=name;
}
void EosMultiplayer::close() {
    if(impl_->searching)impl_->search_cancel_requested=true;
    else impl_->clear_search();
    leave();
}

void EosMultiplayer::tick(std::uint64_t now_ms) {
    auto& self=*impl_;
    self.last_tick_ms=now_ms;
    if(!self.platform)return;
    EOS_Platform_Tick(self.platform);
    if(!self.overflow.empty()) {   // members the full party has no seat for
        const auto overflow=std::move(self.overflow);self.overflow.clear();
        if(hosting())for(const auto& id:overflow)remove_member(id);
    }
    if(!self.authenticating&&self.next_login_retry_ms&&
       now_ms>=self.next_login_retry_ms) {
        self.next_login_retry_ms=0;
        if(self.logged_in)self.login(true);
        else self.device_login();
    }
    if(self.lobby_attr_dirty&&!self.lobby_attr_pending&&now_ms>=self.next_lobby_attr_ms&&hosting())
        self.update_lobby_attributes();
    if((self.roster_dirty||
        (self.next_roster_refresh_ms&&now_ms>=self.next_roster_refresh_ms))&&
       !self.current_lobby.empty()&&!self.leaving)
        self.refresh_roster();
    if(self.local&&self.logged_in&&!self.current_lobby.empty()&&!self.leaving)
        self.drain_packets();
    self.service_pings(now_ms);
}

unsigned EosMultiplayer::search_generation() const {return impl_->search_generation;}

bool EosMultiplayer::ready() const {
    return impl_->logged_in&&!impl_->pending&&!impl_->failed&&!impl_->leaving;
}

bool EosMultiplayer::hosting() const {
    return impl_->host_role&&!impl_->current_lobby.empty()&&!impl_->leaving;
}
void EosMultiplayer::set_in_game(bool in_game) {
    auto& self=*impl_;
    if(self.in_game==in_game)return;
    self.in_game=in_game;
    if(hosting())self.update_lobby_attributes();
}

void EosMultiplayer::set_reserved_players(std::uint16_t mask) {
    const std::uint16_t next=std::uint16_t(mask&0xFu);
    if(impl_->reserved_players==next)return;
    impl_->reserved_players=next;impl_->roster_dirty=true;
    if(hosting())impl_->update_lobby_attributes();
}

bool EosMultiplayer::remove_member(const std::string& peer) {
    auto& self=*impl_;
    if(!hosting())return false;
    const auto found=self.current_members.find(peer);
    if(found==self.current_members.end()||found->second==self.local)return false;
    EOS_Lobby_KickMemberOptions options{EOS_LOBBY_KICKMEMBER_API_LATEST,self.current_lobby.c_str(),self.local,found->second};
    EOS_Lobby_KickMember(self.lobby,&options,&self,[](const EOS_Lobby_KickMemberCallbackInfo* data){
        if(!data||!data->ClientData)return;
        auto& self=*static_cast<Impl*>(data->ClientData);
        if(!success(data->ResultCode))self.report("Remove unsynchronized player",data->ResultCode,false);
        self.roster_dirty=true;
    });
    return true;
}

const std::string& EosMultiplayer::status() const {return impl_->status;}
const std::string& EosMultiplayer::lobby_id() const {return impl_->current_lobby;}
const std::vector<EosRoom>& EosMultiplayer::rooms() const {return impl_->public_rooms;}
const std::vector<EosMember>& EosMultiplayer::members() const {return impl_->roster;}

unsigned EosMultiplayer::local_player() const {
    const auto found=std::find_if(impl_->roster.begin(),impl_->roster.end(),
        [](const EosMember& member) {return member.local;});
    return found==impl_->roster.end()?0:found->player;
}

bool EosMultiplayer::bulk_ready() const {
    constexpr std::uint64_t kBulkQueueBytes=2u<<20;
    if(!impl_->p2p)return true;
    const EOS_P2P_GetPacketQueueInfoOptions options{EOS_P2P_GETPACKETQUEUEINFO_API_LATEST};
    EOS_P2P_PacketQueueInfo info{};
    return !success(EOS_P2P_GetPacketQueueInfo(impl_->p2p,&options,&info))||
        info.OutgoingPacketQueueCurrentSizeBytes<kBulkQueueBytes;
}

bool EosMultiplayer::send(const std::string& peer,
                          const std::vector<std::uint8_t>& bytes,bool reliable) {
    auto& self=*impl_;
    if(!self.logged_in||self.leaving||self.current_lobby.empty()) {
        self.status="No active EOS lobby";
        return false;
    }
    if(bytes.empty()||bytes.size()>EOS_P2P_MAX_PACKET_SIZE) {
        self.status="P2P packet must contain 1.."+std::to_string(EOS_P2P_MAX_PACKET_SIZE)+" bytes";
        return false;
    }
    const auto found=self.current_members.find(peer);
    if(found==self.current_members.end()||peer==product_id(self.local)) {
        self.status="P2P peer is not a lobby member";
        return false;
    }
    const auto channel=reliable?kControlChannel:kInputChannel;
    EOS_P2P_SendPacketOptions options{
        EOS_P2P_SENDPACKET_API_LATEST,self.local,found->second,&self.socket,channel,
        std::uint32_t(bytes.size()),bytes.data(),EOS_TRUE,
        reliable?EOS_EPacketReliability::EOS_PR_ReliableOrdered:
                 EOS_EPacketReliability::EOS_PR_UnreliableUnordered,
        EOS_FALSE};
    const auto result=EOS_P2P_SendPacket(self.p2p,&options);
    if(!success(result))self.report("Send P2P packet",result,false);
    return success(result);
}

bool EosMultiplayer::broadcast(const std::vector<std::uint8_t>& bytes,bool reliable) {
    bool sent=true;
    const auto local=product_id(impl_->local);
    for(const auto& member:impl_->current_members)
        if(member.first!=local)
            sent=send(member.first,bytes,reliable)&&sent;
    return sent;
}

std::vector<EosPacket> EosMultiplayer::take_packets() {
    std::vector<EosPacket> packets;
    packets.swap(impl_->packets);
    return packets;
}

} // namespace gdl::net
