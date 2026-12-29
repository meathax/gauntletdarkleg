// Background castle checkpoint refresh (runtime/castle_boot_cache.h).
#include "castle_boot_cache.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cwchar>
#include <string_view>
#include <fstream>
#include <iterator>
#include <mutex>
#include <sstream>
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
#include <cerrno>
#include <csignal>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <cstdint>
#include <crt_externs.h>
#include <libproc.h>
#include <mach/mach_time.h>
#include <mach-o/dyld.h>
#endif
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
    const auto p=pending_path(cache);
    const std::string text=key+'\n'+std::to_string(pid?pid:current_pid())+'\n';
    const auto write=[&](const std::filesystem::path& to){std::ofstream out(to,std::ios::binary|std::ios::trunc);out<<text;out.close();return bool(out);};
    // Whole or not at all: the preparer marks the file again while the game that started it polls it every 50 ms, and a
    // moment with an empty file read as "no preparer", which made the game boot a second time itself.
    auto staged=p;staged+="."+std::to_string(current_pid());
    if(write(staged)) {
        std::error_code ec;
        for(int attempt=0;attempt<50;++attempt) {   // on Windows the rename waits for a reader to close the file
            std::filesystem::rename(staged,p,ec);
            if(!ec)return;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        std::filesystem::remove(staged,ec);
    }
    write(p);
}
void castle_pending_heartbeat(const std::filesystem::path& cache) {
    const auto p=pending_path(cache);
    std::ifstream in(p,std::ios::binary);std::string key;unsigned long pid=0;in>>key>>pid;in.close();
    std::error_code ec;
    if(pid==current_pid())std::filesystem::last_write_time(p,std::filesystem::file_time_type::clock::now(),ec);
}
namespace {
// CPU time a process has used so far in seconds, or -1 when it cannot be read.
double process_cpu_seconds(unsigned long pid) {
#ifdef _WIN32
    HANDLE process=OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION,FALSE,DWORD(pid));
    if(!process)return -1;
    FILETIME created,ended,kernel,user;double seconds=-1;
    const auto ticks=[](const FILETIME& t){return double((uint64_t(t.dwHighDateTime)<<32)|t.dwLowDateTime);};
    if(GetProcessTimes(process,&created,&ended,&kernel,&user))seconds=(ticks(kernel)+ticks(user))*1e-7;
    CloseHandle(process);
    return seconds;
#elif defined(__linux__)
    std::ifstream in("/proc/"+std::to_string(pid)+"/stat");
    const std::string stat((std::istreambuf_iterator<char>(in)),std::istreambuf_iterator<char>());
    const auto close=stat.rfind(')');   // the program name can hold spaces and parentheses
    if(close==std::string::npos||close+2>stat.size())return -1;
    std::istringstream fields(stat.substr(close+2));std::string field;unsigned long long user=0,kernel=0;
    for(int i=3;i<=15&&(fields>>field);++i){if(i==14)user=std::strtoull(field.c_str(),nullptr,10);if(i==15)kernel=std::strtoull(field.c_str(),nullptr,10);}
    const long hz=sysconf(_SC_CLK_TCK);
    return hz>0?double(user+kernel)/double(hz):-1;
#elif defined(__APPLE__)
    proc_taskinfo info{};
    if(proc_pidinfo(int(pid),PROC_PIDTASKINFO,0,&info,int(sizeof info))==int(sizeof info)) {
        mach_timebase_info_data_t tb{};
        if(mach_timebase_info(&tb)!=KERN_SUCCESS||tb.denom==0)return -1;
        return double(info.pti_total_user+info.pti_total_system)*(double(tb.numer)/double(tb.denom))*1e-9;
    }
    return -1;
#else
    (void)pid;return -1;
#endif
}
}
double castle_pending_quiet_seconds(const std::filesystem::path& cache) {
    const auto p=pending_path(cache);
    std::error_code ec;
    const auto written=std::filesystem::last_write_time(p,ec);
    if(ec)return 1e9;
    const double file_quiet=std::chrono::duration<double>(std::filesystem::file_time_type::clock::now()-written).count();
    std::ifstream in(p,std::ios::binary);std::string key;unsigned long pid=0;in>>key>>pid;in.close();
    const double cpu=pid&&pid!=current_pid()?process_cpu_seconds(pid):-1;
    if(cpu<0)return file_quiet;
    // The preparer's CPU time as last seen; a change (or a different preparer) is progress.
    static std::mutex m;static unsigned long seen_pid=0;static double seen_cpu=-1;static std::chrono::steady_clock::time_point seen_at;
    std::lock_guard<std::mutex> lock(m);
    const auto now=std::chrono::steady_clock::now();
    if(pid!=seen_pid||cpu!=seen_cpu){seen_pid=pid;seen_cpu=cpu;seen_at=now;}
    return std::min(file_quiet,std::chrono::duration<double>(now-seen_at).count());
}
void castle_pending_clear(const std::filesystem::path& cache) {
    const auto p=pending_path(cache);
    std::ifstream in(p,std::ios::binary);std::string key;unsigned long pid=0;in>>key>>pid;in.close();
    std::error_code ec;
    if(pid==current_pid())std::filesystem::remove(p,ec);
}

namespace {
#ifndef _WIN32
// File name of a process's program, empty when it cannot be read (ended or zombie process, another user's, or a
// system without the query).
std::string program_name(pid_t pid) {
    std::string path;
#if defined(__APPLE__)
    char buf[PROC_PIDPATHINFO_MAXSIZE];
    const int n=proc_pidpath(int(pid),buf,sizeof buf);
    if(n>0)path.assign(buf,size_t(n));
#elif defined(__linux__)
    std::error_code ec;
    const auto exe=std::filesystem::read_symlink("/proc/"+std::to_string(static_cast<long long>(pid))+"/exe",ec);
    if(!ec)path=exe.string();
    // The link of a program replaced on disk while it runs (an update) carries this suffix.
    const std::string gone=" (deleted)";
    if(path.size()>gone.size()&&path.compare(path.size()-gone.size(),gone.size(),gone)==0)path.resize(path.size()-gone.size());
#else
    (void)pid;
#endif
    const auto slash=path.find_last_of('/');
    return slash==std::string::npos?path:path.substr(slash+1);
}
#endif
// 0: no preparer for this key, 1: it finished within the timeout, 2: it is still running.
int pending_state(const std::filesystem::path& cache,const std::string& key,unsigned timeout_ms) {
    const auto p=pending_path(cache);
    std::string stored;unsigned long pid=0;
    for(int attempt=0;;++attempt) {
        stored.clear();pid=0;
        {std::ifstream in(p,std::ios::binary);if(in>>stored>>pid)break;}
        // A file that cannot be read whole is being written or replaced: look again before saying "none". In the middle of
        // a replacement it can even be missing for an instant, or refuse the question (then `ec` is set).
        std::error_code ec;const bool there=std::filesystem::exists(p,ec);
        if(attempt>=(there||ec?9:1))return 0;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if(stored!=key||!pid||pid==current_pid())return 0;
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
    // Only a preparer started from this same program: a stale file whose process id now belongs to something else
    // is never waited for. The file name is compared, not the whole path (an AppImage mounts at a new path on each
    // start); a name that cannot be read (a zombie child, reaped below) is not grounds to refuse.
    {
        const std::string mine=program_name(getpid()),theirs=program_name(pid_t(pid));
        if(!mine.empty()&&!theirs.empty()&&mine!=theirs)return 0;
    }
    if(kill(pid_t(pid),0)!=0)return 0;
    const auto end=std::chrono::steady_clock::now()+std::chrono::milliseconds(timeout_ms);
    while(kill(pid_t(pid),0)==0) {
        // A preparer this process started and that has ended stays a zombie until reaped, and kill() still
        // succeeds on a zombie: reap it here (no effect on a process that is not our child).
        int status=0;
        if(waitpid(pid_t(pid),&status,WNOHANG)==pid_t(pid))return 1;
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
// What a child gets on top of this process's environment: name, value ("" removes the variable).
using EnvChanges=std::vector<std::pair<std::string,std::string>>;
int spawn_self(const std::vector<std::string>& args,const EnvChanges& env,bool wait,unsigned timeout_ms,unsigned long *child);
// The detached children this process started (wait=false), for background_children_stop().
std::mutex g_children_mutex;
#ifdef _WIN32
std::vector<HANDLE> g_children;
#else
std::vector<pid_t> g_children;
#endif

// Variables that only configure the presented picture. A child started here never presents one (it runs --headless),
// but a player's process has already put its renderer settings into its own environment (main.cpp
// bridge_renderer_settings, GDL_STREAMLINE_ALWAYS) before it starts one, and the child inherited all of them
// (2026-12-17 audit c_boot-2/s_boot-2): upscaler, Streamline, frame generation, Reflex, HDR, CRT and the scene
// renderer's picture options are dropped. None of them reaches guest state: the Voodoo renderer (GDL_RENDER*), the
// widescreen gameplay rules (GDL_WIDE_*, GDL_SCENE_ASPECT) and everything else stay as the parent has them, so a
// child's checkpoint is the one the parent's own start-up would make (a launcher --prepare child, started without
// any of these, always made them so).
// GDL_SCENE_SOURCE stays: with it the scene source takes the picture over from the Voodoo GPU backend (source A,
// live_renderer.cpp b_suppresses_a), which a headless child then never creates. Measured 2026-12-17 (castle-only
// child, gpu renderer): kept, peak working set 300-304 MB and 14.6-16.7 s CPU; dropped, 736-741 MB and 16.6-20.1 s.
bool presentation_only(std::string_view name) {
    const auto upper=[](char c){return c>='a'&&c<='z'?char(c-'a'+'A'):c;};
    const auto starts=[&](std::string_view prefix) {
        if(name.size()<prefix.size())return false;
        for(size_t i=0;i<prefix.size();++i)if(upper(name[i])!=prefix[i])return false;
        return true;
    };
    const auto is=[&](std::string_view whole){return name.size()==whole.size()&&starts(whole);};
    if(starts("GDL_SCENE_"))return !is("GDL_SCENE_ASPECT")&&!is("GDL_SCENE_SOURCE");
    for(const std::string_view prefix:{"GDL_UPSCALER","GDL_DLSS_","GDL_STREAMLINE","GDL_FRAMEGEN","GDL_REFLEX","GDL_HDR","GDL_CRT"})
        if(starts(prefix))return true;
    return false;
}
bool same_name(std::string_view a,std::string_view b) {
    if(a.size()!=b.size())return false;
#ifdef _WIN32
    // Windows environment names ignore case.
    for(size_t i=0;i<a.size();++i){const char x=a[i]>='a'&&a[i]<='z'?char(a[i]-32):a[i],y=b[i]>='a'&&b[i]<='z'?char(b[i]-32):b[i];if(x!=y)return false;}
    return true;
#else
    return a==b;
#endif
}
// The child's whole environment, built here and handed to the process creation. This process's own environment is
// never changed for a child: it used to be set and restored around the spawn with _putenv_s, which raced every other
// thread (the attract-demo scan spawns from a worker; an option preview child started meanwhile inherited the job
// variables, GDL_NO_MESSAGE_BOX silenced this process's error boxes, and a getenv pointer held elsewhere was freed).
std::vector<std::string> child_environment(const EnvChanges& changes) {
    std::vector<std::string> entries;
    const auto keep=[&](std::string entry) {
        // A Windows drive-directory entry ("=C:=C:\dir") starts with '=': its name runs to the second '='.
        const size_t eq=entry.find('=',1);
        const std::string_view name(entry.data(),eq==std::string::npos?entry.size():eq);
        if(name.empty()||presentation_only(name))return;
        for(const auto& [k,v]:changes)if(same_name(name,k))return;
        entries.push_back(std::move(entry));
    };
#ifdef _WIN32
    if(wchar_t* block=GetEnvironmentStringsW()) {
        for(const wchar_t* p=block;*p;p+=wcslen(p)+1) {
            const std::wstring wide(p);
            const int n=WideCharToMultiByte(CP_UTF8,0,wide.data(),int(wide.size()),nullptr,0,nullptr,nullptr);
            std::string entry(size_t(n>0?n:0),'\0');
            if(n>0)WideCharToMultiByte(CP_UTF8,0,wide.data(),int(wide.size()),entry.data(),n,nullptr,nullptr);
            keep(std::move(entry));
        }
        FreeEnvironmentStringsW(block);
    }
#else
    for(char** p=environ;p&&*p;++p)keep(*p);
#endif
    for(const auto& [k,v]:changes)if(!v.empty())entries.push_back(k+'='+v);
#ifdef _WIN32
    // CreateProcessW wants the block sorted by name, case-insensitively.
    const auto key=[](const std::string& e){const size_t eq=e.find('=',1);std::string n=e.substr(0,eq);for(char& c:n)if(c>='a'&&c<='z')c=char(c-32);return n;};
    std::stable_sort(entries.begin(),entries.end(),[&](const std::string& a,const std::string& b){return key(a)<key(b);});
#endif
    return entries;
}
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
int castle_refresh_spawn(const std::vector<std::string>& args,bool wait,unsigned timeout_ms,unsigned long *child,bool flyovers) {
    // This program, without a window: it boots unseen to the castle, writes the checkpoint for the current
    // saves, and exits without writing saves. args empty: this process's own command line.
    // Only the child gets the switches (child_environment). The sound design map is the player's: a castle or
    // fly-over checkpoint is taken on the title and in the attract, where the map never arms its DCS filter
    // (sound_engine.cpp: armed only in play), so the child does not load its 858 MB (main.cpp turns it off there).
    EnvChanges env={{"GDL_PREPARE_CASTLE_CACHE","background"},{"GDL_NO_MESSAGE_BOX","1"},{"GDL_SOUND_MAP",""}};
    if(!flyovers)env.push_back({"GDL_NO_FLYOVER_BOOT","1"});
    return spawn_self(args,env,wait,timeout_ms,child);
}
int background_spawn(const std::vector<std::string>& args,const std::vector<std::pair<std::string,std::string>>& env,
                     bool wait,unsigned timeout_ms,unsigned long *child) {
    // The child gets `env` (and never the castle preparer's switch); this process keeps its own environment.
    EnvChanges all=env;all.push_back({"GDL_PREPARE_CASTLE_CACHE",""});all.push_back({"GDL_NO_MESSAGE_BOX","1"});
    return spawn_self(args,all,wait,timeout_ms,child);
}
namespace {
int spawn_self(const std::vector<std::string>& args,const EnvChanges& env,bool wait,unsigned timeout_ms,unsigned long *child) {
    const std::vector<std::string> environment=child_environment(env);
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
    std::wstring block;
    for(const auto& e:environment) {
        const int n=MultiByteToWideChar(CP_UTF8,0,e.data(),int(e.size()),nullptr,0);
        if(n<=0)continue;
        const size_t at=block.size();block.resize(at+size_t(n));
        MultiByteToWideChar(CP_UTF8,0,e.data(),int(e.size()),block.data()+at,n);
        block+=L'\0';
    }
    if(block.empty())block+=L'\0';   // an empty block is still two terminating zeros
    block+=L'\0';
    STARTUPINFOW startup{};startup.cb=sizeof startup;
    PROCESS_INFORMATION info{};
    const DWORD flags=CREATE_NO_WINDOW|CREATE_UNICODE_ENVIRONMENT|(wait?0:BELOW_NORMAL_PRIORITY_CLASS);
    // Leave the launcher's job when allowed, so closing the launcher does not cut a background refresh short.
    BOOL ok=!wait&&CreateProcessW(program,command.data(),nullptr,nullptr,FALSE,flags|CREATE_BREAKAWAY_FROM_JOB,block.data(),nullptr,&startup,&info);
    if(!ok)ok=CreateProcessW(program,command.data(),nullptr,nullptr,FALSE,flags,block.data(),nullptr,&startup,&info);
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
    else{
        std::lock_guard<std::mutex> lock(g_children_mutex);
        g_children.erase(std::remove_if(g_children.begin(),g_children.end(),[](HANDLE h){
            if(WaitForSingleObject(h,0)==WAIT_OBJECT_0){CloseHandle(h);return true;}
            return false;
        }),g_children.end());
        g_children.push_back(info.hProcess);
    }
    return result;
#else
    std::string path;
    std::vector<std::string> all;
#ifdef __APPLE__
    // macOS has no /proc: the program path and the original arguments come from dyld and the C runtime.
    {
        std::string buf(4096,'\0');
        uint32_t size=uint32_t(buf.size());
        if(_NSGetExecutablePath(buf.data(),&size)!=0) {       // too small: size now holds what is needed
            buf.assign(size_t(size)+1,'\0');
            size=uint32_t(buf.size());
            if(_NSGetExecutablePath(buf.data(),&size)!=0)return -1;
        }
        path=buf.c_str();
    }
    if(path.empty())return -1;
    if(args.empty()) {
        char ***const argvp=_NSGetArgv();
        int *const argcp=_NSGetArgc();
        if(argvp&&*argvp&&argcp)for(int i=0;i<*argcp&&(*argvp)[i];++i)all.emplace_back((*argvp)[i]);
        if(all.empty())return -1;
    }
#else
    {
        std::error_code ec;const auto self=std::filesystem::read_symlink("/proc/self/exe",ec);
        if(ec)return -1;
        path=self.string();
    }
    if(args.empty()) {
        std::ifstream cmd("/proc/self/cmdline",std::ios::binary);std::string arg;
        while(std::getline(cmd,arg,'\0'))all.push_back(arg);
        if(all.empty())return -1;
    }
#endif
    if(!args.empty()){all.push_back(path);all.insert(all.end(),args.begin(),args.end());}
    all.push_back("--headless");
    std::vector<char*> argv;for(auto& a:all)argv.push_back(a.data());argv.push_back(nullptr);
    posix_spawnattr_t attr;posix_spawnattr_init(&attr);
#ifdef POSIX_SPAWN_SETSID
    if(!wait)posix_spawnattr_setflags(&attr,POSIX_SPAWN_SETSID);
#endif
    std::vector<std::string> env_strings=environment;
    std::vector<char*> envp;for(auto& e:env_strings)envp.push_back(e.data());envp.push_back(nullptr);
    pid_t pid=0;
    const int r=posix_spawn(&pid,path.c_str(),nullptr,&attr,argv.data(),envp.data());
    posix_spawnattr_destroy(&attr);
    if(r!=0)return -1;
    if(child)*child=static_cast<unsigned long>(pid);
    auto record_child=[](pid_t p){
        std::lock_guard<std::mutex> lock(g_children_mutex);
        g_children.erase(std::remove_if(g_children.begin(),g_children.end(),[](pid_t existing){
            int st=0;
            const pid_t w=waitpid(existing,&st,WNOHANG);
            return w==existing||(w<0&&errno==ECHILD);
        }),g_children.end());
        g_children.push_back(p);
    };
    if(!wait){record_child(pid);return 0;}
    const auto end=std::chrono::steady_clock::now()+std::chrono::milliseconds(timeout_ms);
    for(;;) {
        int status=0;const pid_t done=waitpid(pid,&status,WNOHANG);
        if(done==pid)return WIFEXITED(status)?WEXITSTATUS(status):1;
        if(done<0)return -1;
        if(std::chrono::steady_clock::now()>=end){record_child(pid);return -2;}
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
#endif
}
}
}
