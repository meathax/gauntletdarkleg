#include "update_check.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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

// Skip a JSON string starting at opening quote `i`, returning index of closing quote or npos.
size_t find_string_end(const std::string &json,size_t open_quote){
    for(size_t i=open_quote+1;i<json.size();++i){
        if(json[i]=='\\'){++i;continue;}
        if(json[i]=='"')return i;
    }
    return std::string::npos;
}

// Find a top-level JSON key `"key":` outside string values, optionally restricted to a specific brace depth (-1 = any).
size_t find_json_key(const std::string &json,const char *key,size_t from,int want_depth=-1){
    const size_t klen=std::strlen(key);
    int depth=0;
    for(size_t i=0;i<json.size();++i){
        const char ch=json[i];
        if(ch=='"'){
            const size_t end=find_string_end(json,i);
            if(end==std::string::npos)return std::string::npos;
            if(i>=from&&(want_depth<0||depth==want_depth)&&end-i-1==klen&&json.compare(i+1,klen,key)==0){
                size_t j=end+1;
                while(j<json.size()&&(json[j]==' '||json[j]=='\t'||json[j]=='\r'||json[j]=='\n'))++j;
                if(j<json.size()&&json[j]==':')return i;
            }
            i=end;
        }else if(ch=='{')++depth;
        else if(ch=='}'&&depth>0)--depth;
    }
    return std::string::npos;
}

// The string value that follows a key ending at `i` (`: "value"`); false when the value is not a string.
bool string_value(const std::string &json,size_t i,std::string &out,size_t *after=nullptr){
    const auto space=[&]{while(i<json.size()&&(json[i]==' '||json[i]=='\t'||json[i]=='\r'||json[i]=='\n'))++i;};
    space();
    if(i>=json.size()||json[i]!=':')return false;
    ++i;space();
    if(i>=json.size()||json[i]!='"')return false;
    const size_t end=find_string_end(json,i);
    if(end==std::string::npos)return false;
    out.clear();
    for(size_t k=i+1;k<end;++k){
        if(json[k]=='\\'&&k+1<end){
            const char esc=json[++k];
            if(esc=='"'||esc=='\\'||esc=='/')out.push_back(esc);
            else if(esc=='n')out.push_back('\n');
            else if(esc=='r')out.push_back('\r');
            else if(esc=='t')out.push_back('\t');
            else{out.push_back('\\');out.push_back(esc);}
        }else out.push_back(json[k]);
    }
    if(after)*after=end+1;
    return true;
}
// `"key": true` in `json` outside string values (optional brace depth).
bool flag_true(const std::string &json,const char *key,int want_depth=-1){
    const size_t klen=std::strlen(key);
    for(size_t at=0;(at=find_json_key(json,key,at,want_depth))!=std::string::npos;){
        size_t i=at+klen+2;
        while(i<json.size()&&(json[i]==' '||json[i]=='\t'||json[i]=='\r'||json[i]=='\n'))++i;
        if(i>=json.size()||json[i]!=':'){at+=klen+2;continue;}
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
#endif

} // namespace

struct UpdateChecker::FetchState {
    std::mutex mutex;
    bool abort=false;
#ifdef _WIN32
    HANDLE cancel_event=nullptr;
    FetchState():cancel_event(CreateEventW(nullptr,TRUE,FALSE,nullptr)){}
    ~FetchState(){if(cancel_event)CloseHandle(cancel_event);}
    void cancel(){
        {
            std::lock_guard<std::mutex> lock(mutex);
            abort=true;
        }
        if(cancel_event)SetEvent(cancel_event);
    }
    struct AsyncCtx {
        std::atomic<int> refs{2};
        HINTERNET request=nullptr;
        HANDLE io_event=nullptr;
        std::atomic<bool> failed{false};
        DWORD avail=0,read=0;
        char read_buf[16384]{};
        ~AsyncCtx(){if(io_event)CloseHandle(io_event);}
        void release(){if(refs.fetch_sub(1,std::memory_order_acq_rel)==1)delete this;}
    };
    static void CALLBACK async_callback(HINTERNET hInternet,DWORD_PTR dwContext,DWORD dwInternetStatus,
                                        LPVOID lpvStatusInformation,DWORD dwStatusInformationLength){
        auto *ctx=reinterpret_cast<AsyncCtx*>(dwContext);
        if(!ctx)return;
        switch(dwInternetStatus){
        case WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE:
        case WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE:
            SetEvent(ctx->io_event);
            break;
        case WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE:
            ctx->avail=lpvStatusInformation?*static_cast<const DWORD*>(lpvStatusInformation):0;
            SetEvent(ctx->io_event);
            break;
        case WINHTTP_CALLBACK_STATUS_READ_COMPLETE:
            ctx->read=dwStatusInformationLength;
            SetEvent(ctx->io_event);
            break;
        case WINHTTP_CALLBACK_STATUS_REQUEST_ERROR:
            ctx->failed.store(true,std::memory_order_release);
            SetEvent(ctx->io_event);
            break;
        case WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING:
            if(hInternet==ctx->request)ctx->release();
            break;
        default:
            break;
        }
    }
    static std::string fetch(const std::shared_ptr<FetchState> &st){
        std::string body;
        auto aborted=[&]{std::lock_guard<std::mutex> lock(st->mutex);return st->abort;};
        if(!st->cancel_event||aborted())return body;
        // Async WinHTTP keeps every handle strictly owned and closed on this thread; cancel() only signals cancel_event.
        HINTERNET session=WinHttpOpen(widen(kAgent).c_str(),WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,WINHTTP_FLAG_ASYNC);
        if(!session)session=WinHttpOpen(widen(kAgent).c_str(),WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,WINHTTP_FLAG_ASYNC);
        if(!session)return body;
        WinHttpSetTimeouts(session,5000,5000,5000,5000);
        HINTERNET connect=aborted()?nullptr:WinHttpConnect(session,widen(kHost).c_str(),INTERNET_DEFAULT_HTTPS_PORT,0);
        HINTERNET request=(connect&&!aborted())?WinHttpOpenRequest(connect,L"GET",widen(kPath).c_str(),nullptr,WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE):nullptr;
        if(request){
            auto *ctx=new AsyncCtx();
            ctx->request=request;
            ctx->io_event=CreateEventW(nullptr,FALSE,FALSE,nullptr);
            DWORD_PTR ctx_val=reinterpret_cast<DWORD_PTR>(ctx);
            const bool installed=ctx->io_event&&
                WinHttpSetOption(request,WINHTTP_OPTION_CONTEXT_VALUE,&ctx_val,sizeof(ctx_val))&&
                WinHttpSetStatusCallback(request,&async_callback,WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS|WINHTTP_CALLBACK_FLAG_HANDLES,0)!=WINHTTP_INVALID_STATUS_CALLBACK;
            if(!installed){
                delete ctx;
                WinHttpCloseHandle(request);
            }else{
                auto wait_io=[&]{
                    HANDLE waits[2]={ctx->io_event,st->cancel_event};
                    const DWORD r=WaitForMultipleObjects(2,waits,FALSE,10000);
                    return r==WAIT_OBJECT_0&&!ctx->failed.load(std::memory_order_acquire)&&!aborted();
                };
                static constexpr wchar_t kHeaders[]=L"Accept: application/vnd.github+json\r\n";
                DWORD status=0,size=sizeof(status);
                ResetEvent(ctx->io_event);
                if(!aborted()&&
                   WinHttpSendRequest(request,kHeaders,DWORD(-1),WINHTTP_NO_REQUEST_DATA,0,0,ctx_val)&&wait_io()&&
                   (ResetEvent(ctx->io_event),WinHttpReceiveResponse(request,nullptr))&&wait_io()&&
                   WinHttpQueryHeaders(request,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,WINHTTP_HEADER_NAME_BY_INDEX,&status,&size,WINHTTP_NO_HEADER_INDEX)&&
                   status==200){
                    for(;;){
                        if(aborted()){body.clear();break;}
                        ctx->avail=0;
                        ResetEvent(ctx->io_event);
                        if(!WinHttpQueryDataAvailable(request,nullptr)||!wait_io()||ctx->avail==0)break;
                        const DWORD chunk=std::min<DWORD>(ctx->avail,DWORD(sizeof(ctx->read_buf)));
                        ctx->read=0;
                        ResetEvent(ctx->io_event);
                        if(!WinHttpReadData(request,ctx->read_buf,chunk,nullptr)||!wait_io()){body.clear();break;}
                        if(ctx->read==0)break;
                        body.append(ctx->read_buf,size_t(ctx->read));
                        if(body.size()>(4u<<20))break; // the list is some tens of KB
                    }
                    if(aborted())body.clear();
                }
                WinHttpCloseHandle(request);
                ctx->release();
            }
        }
        if(connect)WinHttpCloseHandle(connect);
        WinHttpCloseHandle(session);
        return body;
    }
#else
    pid_t child=-1;
    void cancel(){
        std::lock_guard<std::mutex> lock(mutex);
        abort=true;
        if(child>0)kill(child,SIGKILL);
    }
    static std::string fetch(const std::shared_ptr<FetchState> &st){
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
            std::lock_guard<std::mutex> lock(st->mutex);
            if(!st->abort&&posix_spawnp(&child,"curl",&actions,nullptr,argv.data(),environ)==0)st->child=child;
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
            std::lock_guard<std::mutex> lock(st->mutex);   // reaped and forgotten together: cancel never signals a reused id
            int status=0;
            while(waitpid(child,&status,0)<0&&errno==EINTR){}
            st->child=-1;
            if(!WIFEXITED(status)||WEXITSTATUS(status)!=0)body.clear();
        }
        return body;
    }
#endif
};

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
    const size_t key=find_json_key(json,"tag_name",0);
    std::string tag;
    if(key==std::string::npos||!string_value(json,key+10,tag)||tag.size()>64)return {};
    return tag;
}

std::string newest_release_from_json(const std::string &json,const std::string &current,const std::string &token){
    std::string best;
    // Walk top-level JSON objects (depth 1 inside an array `[ {...}, {...} ]` or a single `{...}` release object)
    // so keys mentioned inside release-notes `"body"` strings can never split or spoof a release record.
    int depth=0;
    size_t obj_start=std::string::npos;
    for(size_t i=0;i<json.size();++i){
        const char ch=json[i];
        if(ch=='"'){
            const size_t end=find_string_end(json,i);
            if(end==std::string::npos)break;
            i=end;
            continue;
        }
        if(ch=='{'){
            if(++depth==1)obj_start=i;
        }else if(ch=='}'&&depth>0){
            if(--depth==0&&obj_start!=std::string::npos){
                const std::string one=json.substr(obj_start,i-obj_start+1);
                obj_start=std::string::npos;
                const size_t key=find_json_key(one,"tag_name",0,1);
                std::string tag;
                if(key==std::string::npos||!string_value(one,key+10,tag)||tag.size()>64)continue;
                if(!plain_tag(tag)||flag_true(one,"draft",1)||flag_true(one,"prerelease",1))continue;
                if(compare_release_versions(tag,current)<=0)continue;
                if(!best.empty()&&compare_release_versions(tag,best)<=0)continue;
                if(!release_has_platform_asset(one,token))continue;
                best=tag;
            }
        }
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
    const size_t assets_key=find_json_key(json,"assets",0,1);
    if(assets_key==std::string::npos)return false;
    size_t i=assets_key+8;
    const auto skip_ws=[&]{while(i<json.size()&&(json[i]==' '||json[i]=='\t'||json[i]=='\r'||json[i]=='\n'))++i;};
    skip_ws();
    if(i>=json.size()||json[i]!=':')return false;
    ++i;skip_ws();
    if(i>=json.size()||json[i]!='[')return false;
    ++i;
    // Walk `"assets"` array entries incrementally in O(N), reading `"name"` and `"state"` only at asset object depth (depth 2).
    int arr_depth=1,obj_depth=0;
    bool matched=false,uploaded=true;
    for(;i<json.size()&&arr_depth>0;++i){
        const char ch=json[i];
        if(ch=='"'){
            const size_t end=find_string_end(json,i);
            if(end==std::string::npos)return false;
            if(arr_depth==1&&obj_depth==1){
                const size_t key_len=end-i-1;
                const bool is_name=key_len==4&&json.compare(i+1,4,"name")==0;
                const bool is_state=key_len==5&&json.compare(i+1,5,"state")==0;
                if(is_name||is_state){
                    size_t after=end+1;
                    std::string value;
                    if(string_value(json,end+1,value,&after)){
                        if(is_name){
                            value=lower(std::move(value));
                            // a downloadable package of this system: GauntletDarkLegacy-v1.5-Windows-x64.zip, ...-Linux-x64.tar.gz
                            if(value.find(want)!=std::string::npos&&(ends(value,".zip")||ends(value,".tar.gz")||ends(value,".appimage")))
                                matched=true;
                        }else if(value!="uploaded"){
                            // GitHub lists an asset that is still arriving with a non-"uploaded" state.
                            uploaded=false;
                        }
                        i=after-1;
                        continue;
                    }
                }
            }
            i=end;
        }else if(ch=='{'){
            if(++obj_depth==1&&arr_depth==1){matched=false;uploaded=true;}
        }else if(ch=='}'){
            if(obj_depth==1&&arr_depth==1&&matched&&uploaded)return true;
            if(obj_depth>0)--obj_depth;
        }else if(ch=='['){
            ++arr_depth;
        }else if(ch==']'){
            --arr_depth;
        }
    }
    return false;
}

UpdateChecker::~UpdateChecker(){
    if(fetch_)fetch_->cancel();   // quitting must not wait for a dead network
    if(worker_.joinable())worker_.join();
}

void UpdateChecker::start(){
    if(started_)return;
    started_=true;
    const std::string current=build_release_version();
    if(current.empty())return;
    fetch_=std::make_shared<FetchState>();
    auto state=fetch_;
    try{
        worker_=std::thread([this,current,state]{
            try{
                // The highest published version that is newer than this build AND has a finished package
                // for this system; drafts, pre-releases and releases without a download for this OS show nothing.
                const std::string tag=newest_release_from_json(FetchState::fetch(state),current,build_platform_token());
                if(!tag.empty()){
                    latest_=tag;   // written before available_ is published, read only after it
                    available_.store(true,std::memory_order_release);
                }
            }catch(...){}
        });
    }catch(...){}
}

} // namespace gdl
