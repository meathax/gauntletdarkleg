#include "update_check.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

#ifndef GDL_RELEASE_VERSION
#define GDL_RELEASE_VERSION ""
#endif

namespace gdl {
namespace {

constexpr const char *kHost="api.github.com";
// The list, not /releases/latest: GitHub orders "latest" by creation date, and this repository's
// releases were not created in version order (v0.9 was created after v1.2). The newest VERSION is picked here.
constexpr const char *kPath="/repos/meathax/gauntletdarkleg/releases?per_page=30";
constexpr const char *kReleasePage="https://github.com/meathax/gauntletdarkleg/releases/tag/";
constexpr const char *kAgent="GauntletDL-update-check";

bool parse_version(const std::string &text,std::vector<long> &parts){
    parts.clear();
    size_t i=0;
    while(i<text.size()&&!std::isdigit(static_cast<unsigned char>(text[i]))){
        if(text[i]!='v'&&text[i]!='V'&&text[i]!=' ')return false;
        ++i;
    }
    while(i<text.size()&&std::isdigit(static_cast<unsigned char>(text[i]))){
        long value=0;
        while(i<text.size()&&std::isdigit(static_cast<unsigned char>(text[i]))){
            value=value*10+(text[i]-'0');
            if(value>1000000)return false;
            ++i;
        }
        parts.push_back(value);
        if(i<text.size()&&text[i]=='.')++i;else break;
    }
    return !parts.empty();
}

// The string value that follows a key ending at `i` (`: "value"`); false when the value is not a string.
bool string_value(const std::string &json,size_t i,std::string &out,size_t *after=nullptr){
    const auto space=[&]{while(i<json.size()&&(json[i]==' '||json[i]=='\t'||json[i]=='\r'||json[i]=='\n'))++i;};
    space();
    if(i>=json.size()||json[i]!=':')return false;
    ++i;space();
    if(i>=json.size()||json[i]!='"')return false;
    const size_t end=json.find('"',i+1);
    if(end==std::string::npos)return false;
    out=json.substr(i+1,end-i-1);
    if(after)*after=end+1;
    return true;
}
// `"key": true` anywhere in `json` (quotes inside JSON strings are escaped, so a key can only match a real key
// or a whole string value, and a value is not followed by a colon).
bool flag_true(const std::string &json,const char *key){
    const std::string k=std::string("\"")+key+"\"";
    for(size_t at=0;(at=json.find(k,at))!=std::string::npos;){
        size_t i=at+=k.size();
        while(i<json.size()&&(json[i]==' '||json[i]=='\t'||json[i]=='\r'||json[i]=='\n'))++i;
        if(i>=json.size()||json[i]!=':')continue;
        ++i;
        while(i<json.size()&&(json[i]==' '||json[i]=='\t'||json[i]=='\r'||json[i]=='\n'))++i;
        return json.compare(i,4,"true")==0;
    }
    return false;
}
// A tag that is safe to show and to put in a web address: v1.6, 1.6.1, v2.0-rc1.
bool plain_tag(const std::string &tag){
    if(tag.empty()||tag.size()>32)return false;
    for(const char ch:tag)if(!(std::isalnum(static_cast<unsigned char>(ch))||ch=='.'||ch=='-'||ch=='_'))return false;
    return true;
}

#ifdef _WIN32
std::wstring widen(const char *s){std::wstring w;for(;*s;++s)w.push_back(wchar_t(static_cast<unsigned char>(*s)));return w;}

// Handles of the request in flight, so ~UpdateChecker can abort it (closing a WinHTTP handle fails the pending call on the
// worker thread at once). Every close goes through close_handles under the mutex, so no handle is closed twice.
std::mutex g_net_mutex;
HINTERNET g_session=nullptr,g_connect=nullptr,g_request=nullptr;
bool g_abort=false;
void close_handles(){
    std::lock_guard<std::mutex> lock(g_net_mutex);
    if(g_request)WinHttpCloseHandle(g_request);
    if(g_connect)WinHttpCloseHandle(g_connect);
    if(g_session)WinHttpCloseHandle(g_session);
    g_request=g_connect=g_session=nullptr;
}
void abort_fetch(){
    {std::lock_guard<std::mutex> lock(g_net_mutex);g_abort=true;}
    close_handles();
}

std::string fetch(){
    std::string body;
    HINTERNET session=WinHttpOpen(widen(kAgent).c_str(),WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0);
    if(!session)session=WinHttpOpen(widen(kAgent).c_str(),WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0);
    if(!session)return body;
    WinHttpSetTimeouts(session,5000,5000,5000,5000);
    {std::lock_guard<std::mutex> lock(g_net_mutex);if(g_abort){WinHttpCloseHandle(session);return body;}g_session=session;}
    HINTERNET connect=WinHttpConnect(session,widen(kHost).c_str(),INTERNET_DEFAULT_HTTPS_PORT,0);
    // Aborted meanwhile (the session is closed and forgotten): nothing else would close a handle made since.
    if(connect){std::lock_guard<std::mutex> lock(g_net_mutex);if(g_session)g_connect=connect;else{WinHttpCloseHandle(connect);connect=nullptr;}}
    HINTERNET request=connect?WinHttpOpenRequest(connect,L"GET",widen(kPath).c_str(),nullptr,WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE):nullptr;
    if(request){std::lock_guard<std::mutex> lock(g_net_mutex);if(g_session)g_request=request;else{WinHttpCloseHandle(request);request=nullptr;}}
    DWORD status=0,size=sizeof(status);
    if(request&&WinHttpSendRequest(request,L"Accept: application/vnd.github+json\r\n",DWORD(-1),WINHTTP_NO_REQUEST_DATA,0,0,0)&&
       WinHttpReceiveResponse(request,nullptr)&&
       WinHttpQueryHeaders(request,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,WINHTTP_HEADER_NAME_BY_INDEX,&status,&size,WINHTTP_NO_HEADER_INDEX)&&
       status==200){
        for(;;){
            DWORD avail=0;
            if(!WinHttpQueryDataAvailable(request,&avail)||avail==0)break;
            const size_t at=body.size();
            body.resize(at+avail);
            DWORD read=0;
            if(!WinHttpReadData(request,&body[at],avail,&read)){body.resize(at);break;}
            body.resize(at+read);
            if(body.size()>(4u<<20))break; // the list is some tens of KB
        }
    }
    close_handles();   // no-op for any handle the destructor already closed
    return body;
}
#else
// Linux and macOS ship curl; when it is missing nothing is shown. The child is started directly (no shell), so that
// ~UpdateChecker can end it at once instead of waiting for the time limit of a dead network.
std::mutex g_net_mutex;
pid_t g_child=-1;      // the running curl, not reaped yet (so the id cannot belong to another process)
bool g_abort=false;
void abort_fetch(){
    std::lock_guard<std::mutex> lock(g_net_mutex);
    g_abort=true;
    if(g_child>0)kill(g_child,SIGKILL);
}

std::string fetch(){
    std::string body;
    int ends[2];
    if(pipe(ends)!=0)return body;
    fcntl(ends[0],F_SETFD,FD_CLOEXEC);fcntl(ends[1],F_SETFD,FD_CLOEXEC);
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions,0,"/dev/null",O_RDONLY,0);
    posix_spawn_file_actions_adddup2(&actions,ends[1],1);
    posix_spawn_file_actions_addopen(&actions,2,"/dev/null",O_WRONLY,0);
    std::string url=std::string("https://")+kHost+kPath;
    std::string words[]={"curl","-fsSL","--connect-timeout","5","-m","8","-A",kAgent,"-H","Accept: application/vnd.github+json",url};
    std::vector<char*> argv;
    for(auto &w:words)argv.push_back(w.data());
    argv.push_back(nullptr);
    pid_t child=-1;
    {
        std::lock_guard<std::mutex> lock(g_net_mutex);
        if(!g_abort&&posix_spawnp(&child,"curl",&actions,nullptr,argv.data(),environ)==0)g_child=child;
        else child=-1;
    }
    posix_spawn_file_actions_destroy(&actions);
    close(ends[1]);
    if(child>0){
        char buffer[4096];
        while(body.size()<(4u<<20)){
            const ssize_t n=read(ends[0],buffer,sizeof(buffer));
            if(n<0&&errno==EINTR)continue;
            if(n<=0)break;
            body.append(buffer,size_t(n));
        }
    }
    close(ends[0]);
    if(child>0){
        siginfo_t info{};
        while(waitid(P_PID,id_t(child),&info,WEXITED|WNOWAIT)!=0&&errno==EINTR){}
        std::lock_guard<std::mutex> lock(g_net_mutex);   // reaped and forgotten together: abort_fetch never signals a reused id
        int status=0;
        while(waitpid(child,&status,0)<0&&errno==EINTR){}
        g_child=-1;
        if(!WIFEXITED(status)||WEXITSTATUS(status)!=0)body.clear();
    }
    return body;
}
#endif

} // namespace

int compare_release_versions(const std::string &latest,const std::string &current){
    std::vector<long> a,b;
    if(!parse_version(latest,a)||!parse_version(current,b))return 0;
    const size_t n=std::max(a.size(),b.size());
    for(size_t i=0;i<n;++i){
        const long x=i<a.size()?a[i]:0,y=i<b.size()?b[i]:0;
        if(x!=y)return x>y?1:-1;
    }
    return 0;
}

std::string release_tag_from_json(const std::string &json){
    const size_t key=json.find("\"tag_name\"");
    std::string tag;
    if(key==std::string::npos||!string_value(json,key+10,tag)||tag.size()>64)return {};
    return tag;
}

std::string newest_release_from_json(const std::string &json,const std::string &current,const std::string &token){
    static const std::string kKey="\"tag_name\"";
    std::string best;
    // One release = from its tag_name to the next one: its draft/prerelease flags and its assets follow the tag,
    // and what precedes the next tag (that release's url, id, author) has no "name", "draft" or "prerelease" key.
    for(size_t at=json.find(kKey);at!=std::string::npos;){
        const size_t next=json.find(kKey,at+kKey.size());
        const std::string one=json.substr(at,next==std::string::npos?std::string::npos:next-at);
        at=next;
        const std::string tag=release_tag_from_json(one);
        if(!plain_tag(tag)||flag_true(one,"draft")||flag_true(one,"prerelease"))continue;
        if(compare_release_versions(tag,current)<=0)continue;
        if(!best.empty()&&compare_release_versions(tag,best)<=0)continue;
        if(!release_has_platform_asset(one,token))continue;
        best=tag;
    }
    return best;
}

std::string release_page_url(const std::string &tag){return plain_tag(tag)?std::string(kReleasePage)+tag:std::string();}

const char *build_release_version(){return GDL_RELEASE_VERSION;}

const char *build_platform_token(){
#if defined(_WIN32)
    return "windows";
#elif defined(__APPLE__)
    return "macos";
#elif defined(__linux__)
    return "linux";
#else
    return "";
#endif
}

bool release_has_platform_asset(const std::string &json,const std::string &token){
    if(token.empty())return false;
    const auto lower=[](std::string t){for(char &ch:t)ch=char(std::tolower(static_cast<unsigned char>(ch)));return t;};
    const auto ends=[](const std::string &t,const char *tail){const std::string e(tail);return t.size()>=e.size()&&t.compare(t.size()-e.size(),e.size(),e)==0;};
    const std::string want=lower(token);
    for(size_t at=0;(at=json.find("\"name\"",at))!=std::string::npos;){
        at+=6;
        std::string name;
        if(!string_value(json,at,name,&at))continue;
        name=lower(name);
        // a downloadable package of this system: GauntletDarkLegacy-v1.5-Windows-x64.zip, ...-Linux-x64.tar.gz
        if(name.find(want)==std::string::npos||!(ends(name,".zip")||ends(name,".tar.gz")||ends(name,".appimage")))continue;
        // ... whose upload has finished: GitHub lists an asset that is still arriving with another state.
        const size_t state=json.find("\"state\"",at),next_name=json.find("\"name\"",at);
        std::string value;
        if(state!=std::string::npos&&(next_name==std::string::npos||state<next_name)&&string_value(json,state+7,value)&&value!="uploaded")continue;
        return true;
    }
    return false;
}

UpdateChecker::~UpdateChecker(){
    if(worker_.joinable())abort_fetch();   // quitting must not wait for a dead network
    if(worker_.joinable())worker_.join();
}

void UpdateChecker::start(){
    if(started_)return;
    started_=true;
    const std::string current=build_release_version();
    if(current.empty())return;
    try{
        worker_=std::thread([this,current]{
            try{
                // The highest published version that is newer than this build AND has a finished package
                // for this system; drafts, pre-releases and releases without a download for this OS show nothing.
                const std::string tag=newest_release_from_json(fetch(),current,build_platform_token());
                if(!tag.empty()){
                    latest_=tag;   // written before available_ is published, read only after it
                    available_.store(true,std::memory_order_release);
                }
            }catch(...){}
        });
    }catch(...){}
}

} // namespace gdl
