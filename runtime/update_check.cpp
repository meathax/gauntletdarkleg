#include "update_check.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#endif

#ifndef GDL_RELEASE_VERSION
#define GDL_RELEASE_VERSION ""
#endif

namespace gdl {
namespace {

constexpr const char *kHost="api.github.com";
constexpr const char *kPath="/repos/meathax/gauntletdarkleg/releases/latest";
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

#ifdef _WIN32
std::wstring widen(const char *s){std::wstring w;for(;*s;++s)w.push_back(wchar_t(static_cast<unsigned char>(*s)));return w;}

std::string fetch(){
    std::string body;
    HINTERNET session=WinHttpOpen(widen(kAgent).c_str(),WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0);
    if(!session)session=WinHttpOpen(widen(kAgent).c_str(),WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0);
    if(!session)return body;
    WinHttpSetTimeouts(session,5000,5000,5000,5000);
    HINTERNET connect=WinHttpConnect(session,widen(kHost).c_str(),INTERNET_DEFAULT_HTTPS_PORT,0);
    HINTERNET request=connect?WinHttpOpenRequest(connect,L"GET",widen(kPath).c_str(),nullptr,WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE):nullptr;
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
            if(body.size()>(1u<<20))break; // a release reply is a few KB
        }
    }
    if(request)WinHttpCloseHandle(request);
    if(connect)WinHttpCloseHandle(connect);
    WinHttpCloseHandle(session);
    return body;
}
#else
std::string fetch(){
    // Linux and macOS ship curl; when it is missing the command fails and nothing is shown.
    std::string body;
    const std::string command=std::string("curl -fsSL -m 8 -A ")+kAgent+" -H 'Accept: application/vnd.github+json' 'https://"+kHost+kPath+"' 2>/dev/null";
    FILE *pipe=popen(command.c_str(),"r");
    if(!pipe)return body;
    char buffer[4096];
    size_t n;
    while((n=fread(buffer,1,sizeof(buffer),pipe))>0&&body.size()<(1u<<20))body.append(buffer,n);
    if(pclose(pipe)!=0)body.clear();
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
    if(key==std::string::npos)return {};
    size_t i=json.find(':',key);
    if(i==std::string::npos)return {};
    i=json.find('"',i);
    if(i==std::string::npos)return {};
    const size_t end=json.find('"',i+1);
    if(end==std::string::npos||end-i-1>64)return {};
    return json.substr(i+1,end-i-1);
}

const char *build_release_version(){return GDL_RELEASE_VERSION;}

UpdateChecker::~UpdateChecker(){if(worker_.joinable())worker_.join();}

void UpdateChecker::start(){
    if(started_)return;
    started_=true;
    const std::string current=build_release_version();
    if(current.empty())return;
    try{
        worker_=std::thread([this,current]{
            try{
                const std::string tag=release_tag_from_json(fetch());
                if(compare_release_versions(tag,current)>0)available_.store(true,std::memory_order_release);
            }catch(...){}
        });
    }catch(...){}
}

} // namespace gdl
