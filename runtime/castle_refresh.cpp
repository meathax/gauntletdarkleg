// Background castle checkpoint refresh (runtime/castle_boot_cache.h).
#include "castle_boot_cache.h"
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <csignal>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
#endif

namespace gdl {
namespace {
unsigned long current_pid() {
#ifdef _WIN32
    return GetCurrentProcessId();
#else
    return static_cast<unsigned long>(getpid());
#endif
}
std::filesystem::path pending_path(const std::filesystem::path& cache) {auto p=cache;p+=".pending";return p;}
}

void castle_pending_mark(const std::filesystem::path& cache,const std::string& key,unsigned long pid) {
    std::ofstream out(pending_path(cache),std::ios::binary|std::ios::trunc);
    out<<key<<'\n'<<(pid?pid:current_pid())<<'\n';
}
void castle_pending_clear(const std::filesystem::path& cache) {
    const auto p=pending_path(cache);
    std::ifstream in(p,std::ios::binary);std::string key;unsigned long pid=0;in>>key>>pid;in.close();
    std::error_code ec;
    if(pid==current_pid())std::filesystem::remove(p,ec);
}

namespace {
// 0: no preparer for this key, 1: it finished within the timeout, 2: it is still running.
int pending_state(const std::filesystem::path& cache,const std::string& key,unsigned timeout_ms) {
    const auto p=pending_path(cache);
    std::ifstream in(p,std::ios::binary);std::string stored;unsigned long pid=0;
    if(!(in>>stored>>pid)||stored!=key||!pid||pid==current_pid())return 0;
    in.close();
#ifdef _WIN32
    HANDLE process=OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION|PROCESS_SET_INFORMATION,FALSE,DWORD(pid));
    if(!process)process=OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,DWORD(pid));
    if(!process)return 0;
    // Only a preparer started from this same program (a reused process id is never waited for).
    wchar_t mine[32768],theirs[32768];DWORD n=DWORD(std::size(theirs));
    const DWORD m=GetModuleFileNameW(nullptr,mine,DWORD(std::size(mine)));
    int state=0;
    if(m&&m<std::size(mine)&&QueryFullProcessImageNameW(process,0,theirs,&n)&&lstrcmpiW(mine,theirs)==0) {
        // A player is now waiting on it: the background preparer no longer runs below normal priority.
        if(timeout_ms)SetPriorityClass(process,NORMAL_PRIORITY_CLASS);
        state=WaitForSingleObject(process,timeout_ms)==WAIT_OBJECT_0?1:2;
    }
    CloseHandle(process);
    return state;
#else
    const auto end=std::chrono::steady_clock::now()+std::chrono::milliseconds(timeout_ms);
    while(kill(pid_t(pid),0)==0) {
        std::error_code ec;
        if(!std::filesystem::exists(p,ec))return 1;
        if(std::chrono::steady_clock::now()>=end)return 2;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return 1;
#endif
}
#ifdef _WIN32
// One argument in the quoting CommandLineToArgvW reads back.
void append_quoted(std::wstring& line,const std::wstring& arg) {
    if(!line.empty())line+=L' ';
    if(!arg.empty()&&arg.find_first_of(L" \t\"")==std::wstring::npos){line+=arg;return;}
    line+=L'"';size_t slashes=0;
    for(const wchar_t c:arg) {
        if(c==L'\\'){++slashes;continue;}
        if(c==L'"')line.append(slashes*2+1,L'\\');else line.append(slashes,L'\\');
        slashes=0;line+=c;
    }
    line.append(slashes*2,L'\\');line+=L'"';
}
#endif
}
bool castle_pending_wait(const std::filesystem::path& cache,const std::string& key,unsigned timeout_ms) {
    return pending_state(cache,key,timeout_ms)==1;
}
bool castle_pending_active(const std::filesystem::path& cache,const std::string& key) {
    return pending_state(cache,key,0)==2;
}

namespace {
int spawn_self(const std::vector<std::string>& args,bool wait,unsigned timeout_ms,unsigned long *child);
// The detached children this process started (wait=false), for background_children_stop().
std::mutex g_children_mutex;
#ifdef _WIN32
std::vector<HANDLE> g_children;
#else
std::vector<pid_t> g_children;
#endif
}
void background_children_stop() {
    std::lock_guard<std::mutex> lock(g_children_mutex);
#ifdef _WIN32
    for(HANDLE h:g_children){TerminateProcess(h,1);CloseHandle(h);}   // fails harmlessly on one that already ended
#else
    for(pid_t pid:g_children){int status=0;if(waitpid(pid,&status,WNOHANG)==0)kill(pid,SIGTERM);}
#endif
    g_children.clear();
}
int castle_refresh_spawn(const std::vector<std::string>& args,bool wait,unsigned timeout_ms,unsigned long *child) {
    // This program, without a window: it boots unseen to the castle, writes the checkpoint for the current
    // saves, and exits without writing saves. args empty: this process's own command line.
    // Only the child gets the two switches: this process (a running player) must keep its own environment,
    // otherwise GDL_NO_MESSAGE_BOX would stay set here and silence its later error boxes.
    static const char *const names[2]={"GDL_PREPARE_CASTLE_CACHE","GDL_NO_MESSAGE_BOX"};
    static const char *const values[2]={"background","1"};
    std::pair<bool,std::string> saved[2];
    for(int i=0;i<2;++i){const char* old=std::getenv(names[i]);saved[i]={old!=nullptr,old?old:""};}
    const auto set_env=[](const char* name,const char* value,bool present)->bool {
#ifdef _WIN32
        return _putenv_s(name,present?value:"")==0;
#else
        return (present?setenv(name,value,1):unsetenv(name))==0;
#endif
    };
    int r=-1;
    if(set_env(names[0],values[0],true)&&set_env(names[1],values[1],true))r=spawn_self(args,wait,timeout_ms,child);
    for(int i=0;i<2;++i)set_env(names[i],saved[i].second.c_str(),saved[i].first);
    return r;
}
int background_spawn(const std::vector<std::string>& args,const std::vector<std::pair<std::string,std::string>>& env,
                     bool wait,unsigned timeout_ms,unsigned long *child) {
    // The child gets `env` (and never the castle preparer's switch); this process keeps its own environment.
    std::vector<std::pair<std::string,std::string>> all=env;all.push_back({"GDL_PREPARE_CASTLE_CACHE",""});all.push_back({"GDL_NO_MESSAGE_BOX","1"});
    std::vector<std::pair<std::string,std::pair<bool,std::string>>> saved;
    for(const auto& [k,v]:all) {
        const char* old=std::getenv(k.c_str());saved.push_back({k,{old!=nullptr,old?old:""}});
#ifdef _WIN32
        _putenv_s(k.c_str(),v.c_str());
#else
        if(v.empty())unsetenv(k.c_str());else setenv(k.c_str(),v.c_str(),1);
#endif
    }
    const int r=spawn_self(args,wait,timeout_ms,child);
    for(const auto& [k,old]:saved) {
#ifdef _WIN32
        _putenv_s(k.c_str(),old.first?old.second.c_str():"");
#else
        if(old.first)setenv(k.c_str(),old.second.c_str(),1);else unsetenv(k.c_str());
#endif
    }
    return r;
}
namespace {
int spawn_self(const std::vector<std::string>& args,bool wait,unsigned timeout_ms,unsigned long *child) {
#ifdef _WIN32
    wchar_t program[32768];const DWORD m=GetModuleFileNameW(nullptr,program,DWORD(std::size(program)));
    if(!m||m>=std::size(program))return -1;
    std::wstring command;
    if(args.empty())command=GetCommandLineW();
    else {
        append_quoted(command,program);
        for(const auto& a:args)append_quoted(command,std::filesystem::u8path(a).wstring());
    }
    append_quoted(command,L"--headless");
    STARTUPINFOW startup{};startup.cb=sizeof startup;
    PROCESS_INFORMATION info{};
    const DWORD flags=CREATE_NO_WINDOW|CREATE_UNICODE_ENVIRONMENT|(wait?0:BELOW_NORMAL_PRIORITY_CLASS);
    // Leave the launcher's job when allowed, so closing the launcher does not cut a background refresh short.
    BOOL ok=!wait&&CreateProcessW(program,command.data(),nullptr,nullptr,FALSE,flags|CREATE_BREAKAWAY_FROM_JOB,nullptr,nullptr,&startup,&info);
    if(!ok)ok=CreateProcessW(program,command.data(),nullptr,nullptr,FALSE,flags,nullptr,nullptr,&startup,&info);
    if(!ok)return -1;
    if(child)*child=info.dwProcessId;
    int result=0;
    if(wait) {
        DWORD code=1;
        if(WaitForSingleObject(info.hProcess,timeout_ms)!=WAIT_OBJECT_0)result=-2;      // still running: it finishes alone
        else if(GetExitCodeProcess(info.hProcess,&code))result=int(code);
    }
    CloseHandle(info.hThread);
    if(wait)CloseHandle(info.hProcess);
    else{std::lock_guard<std::mutex> lock(g_children_mutex);g_children.push_back(info.hProcess);}
    return result;
#else
    std::error_code ec;const auto self=std::filesystem::read_symlink("/proc/self/exe",ec);
    if(ec)return -1;
    std::vector<std::string> all;
    if(args.empty()) {
        std::ifstream cmd("/proc/self/cmdline",std::ios::binary);std::string arg;
        while(std::getline(cmd,arg,'\0'))all.push_back(arg);
        if(all.empty())return -1;
    } else {all.push_back(self.string());all.insert(all.end(),args.begin(),args.end());}
    all.push_back("--headless");
    std::vector<char*> argv;for(auto& a:all)argv.push_back(a.data());argv.push_back(nullptr);
    posix_spawnattr_t attr;posix_spawnattr_init(&attr);
#ifdef POSIX_SPAWN_SETSID
    if(!wait)posix_spawnattr_setflags(&attr,POSIX_SPAWN_SETSID);
#endif
    pid_t pid=0;const std::string path=self.string();
    const int r=posix_spawn(&pid,path.c_str(),nullptr,&attr,argv.data(),environ);
    posix_spawnattr_destroy(&attr);
    if(r!=0)return -1;
    if(child)*child=static_cast<unsigned long>(pid);
    if(!wait){std::lock_guard<std::mutex> lock(g_children_mutex);g_children.push_back(pid);return 0;}
    const auto end=std::chrono::steady_clock::now()+std::chrono::milliseconds(timeout_ms);
    for(;;) {
        int status=0;const pid_t done=waitpid(pid,&status,WNOHANG);
        if(done==pid)return WIFEXITED(status)?WEXITSTATUS(status):1;
        if(done<0)return -1;
        if(std::chrono::steady_clock::now()>=end)return -2;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
#endif
}
}
}
