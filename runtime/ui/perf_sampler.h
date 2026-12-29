// The sampler thread of the F8 diagnostic overlay (perf_overlay.cpp): processor time of every thread of this process by
// name, the system's GPU engine load of this process, and its memory. Runs only while the overlay is on.
#pragma once
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <tlhelp32.h>
#include <intrin.h>
#endif
#include "../perf_hub.h"
#include <algorithm>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <vector>
#if defined(__linux__)
#include <dirent.h>
#include <unistd.h>
#endif

namespace gdl::perf_overlay {

struct Label { const char* key; const char* text; };
constexpr Label kThreads[] = {
    {"simulation", "Game simulation"}, {"render", "Render thread"}, {"window_ui", "Window, input, menus"}, {"scene_prepare", "Scene preparation"},
    {"scene_release", "Scene clean-up"}, {"texture_builders", "Texture builders"}, {"texture_cache", "Texture cache"}, {"arcade_renderer", "Arcade renderer"},
    {"raster_workers", "Arcade raster"}, {"hero_animation", "Hero cloth, animation"}, {"sound_board", "Sound board"}, {"sound_streams", "Music streaming"}, {"music", "Music remaster"},
    {"audio", "Audio output"}, {"hud_textures", "HD HUD textures"}, {"movies", "Movies"}, {"post_loader", "CRT shader loader"}, {"save_writer", "Save writer"},
    {"network", "Network"}, {"achievements", "Achievements"}, {"perf_sampler", "This overlay"},
};
template <size_t N> const char* label(const Label (&table)[N], const char* key) {
    for (const Label& l : table) if (!std::strcmp(l.key, key)) return l.text;
    return key;
}

template <class T, class F> void drop_if(std::vector<T>& v, F f) { v.erase(std::remove_if(v.begin(), v.end(), f), v.end()); }     // C++17

struct ThreadLoad {
    std::string name;
    unsigned count = 0;
    double busiest = 0, total = 0;  // percent of one processor core
};
struct System {
    std::vector<ThreadLoad> threads;
    double process_cores = 0;       // processor cores' worth of work
    unsigned cores = 1;
    bool gpu_valid = false;
    double gpu_all = 0, gpu_own = 0, gpu_others = 0;    // percent of the graphics card: in all, this program, every other program
    std::string gpu_other_name;     // the other program that uses it most
    unsigned gpu_mhz = 0, gpu_celsius = 0;              // 0: not known
    uint64_t memory = 0;
};

class Sampler {
public:
    void start() {
        stop();     // one that halt() left to end by itself
        stop_ = false;
        thread_ = std::thread([this] { perf::name_thread("perf_sampler"); run(); });
    }
    // Asks the thread to end without waiting: it may be inside a driver or system counter call for tens of ms.
    void halt() {
        { std::lock_guard lock(mutex_); stop_ = true; }
        wake_.notify_all();
    }
    void stop() {
        if (!thread_.joinable()) return;
        halt();
        thread_.join();
        result_ = {};
    }
    ~Sampler() { stop(); }
    System get() { std::lock_guard lock(mutex_); return result_; }

private:
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool stop_ = false;
    System result_;

    // True: stop.
    bool sleep(int ms) {
        std::unique_lock lock(mutex_);
        return wake_.wait_for(lock, std::chrono::milliseconds(ms), [&] { return stop_; });
    }
    static std::string registered_name(unsigned long id) {
        std::lock_guard lock(perf::g_thread_mutex);
        for (const perf::ThreadName& t : perf::g_thread_names) if (t.id == id) return label(kThreads, t.name);
        return {};
    }
    // Absent from two lists in a row: a thread may have registered just after the list was taken.
    static void forget_ended(const std::vector<unsigned long>& alive) {
        std::lock_guard lock(perf::g_thread_mutex);
        drop_if(perf::g_thread_names, [&](perf::ThreadName& t) {
            const bool missed = std::find(alive.begin(), alive.end(), t.id) == alive.end(), gone = missed && t.missed;
            t.missed = missed;
            return gone;
        });
    }
    static void group(System& s, const std::string& name, double percent) {
        auto it = std::find_if(s.threads.begin(), s.threads.end(), [&](const ThreadLoad& t) { return t.name == name; });
        if (it == s.threads.end()) { s.threads.push_back({name, 0, 0, 0}); it = s.threads.end() - 1; }
        ++it->count; it->total += percent; it->busiest = std::max(it->busiest, percent);
        s.process_cores += percent / 100.0;
    }

#ifdef _WIN32
    struct Thread { HANDLE handle = nullptr; uint64_t cycles = 0; std::string module; bool seen = false; };
    std::unordered_map<DWORD, Thread> threads_;

    // The module a thread without a name of its own started in: the display driver, Streamline, the system's thread pool.
    static std::string module_of(HANDLE thread) {
        using Query = LONG(WINAPI*)(HANDLE, int, void*, ULONG, ULONG*);
        static const Query query = reinterpret_cast<Query>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread")));
        void* start = nullptr;
        HMODULE module = nullptr;
        char path[MAX_PATH] = {};
        if (!query || query(thread, 9 /* ThreadQuerySetWin32StartAddress */, &start, sizeof start, nullptr) < 0 || !start ||
            !GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<const char*>(start), &module) ||
            !GetModuleFileNameA(module, path, MAX_PATH - 1)) return "Other threads";
        std::string name = path;
        name = name.substr(name.find_last_of("\\/") + 1);
        for (char& c : name) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
        const auto begins = [&](const char* prefix) { return name.rfind(prefix, 0) == 0; };
        if (begins("sl.") || begins("nvngx") || begins("libxess") || begins("ffx") || begins("amd_fidelityfx")) return "Upscaler library";
        if (begins("nv") || begins("amd") || begins("ati") || begins("igd") || begins("igc") || begins("intel")) return "Graphics driver";
        if (begins("d3d") || begins("dxgi") || begins("dxcore")) return "Direct3D";
        if (begins("ntdll")) return "Windows thread pool";
        if (begins("audioses") || begins("mmdevapi") || begins("xaudio") || begins("dsound")) return "Windows audio";
        if (begins("ucrtbase") || begins("msvc") || begins("libc++") || module == GetModuleHandleW(nullptr)) return "Other game threads";
        return name;
    }
    void enumerate() {
        const DWORD process = GetCurrentProcessId();
        const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
        if (snapshot == INVALID_HANDLE_VALUE) return;
        for (auto& t : threads_) t.second.seen = false;
        std::vector<unsigned long> alive;
        THREADENTRY32 entry{};
        entry.dwSize = sizeof entry;
        for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry)) {
            if (entry.th32OwnerProcessID != process) continue;
            alive.push_back(entry.th32ThreadID);
            Thread& t = threads_[entry.th32ThreadID];
            t.seen = true;
            if (t.handle) {
                if (WaitForSingleObject(t.handle, 0) != WAIT_OBJECT_0) continue;
                CloseHandle(t.handle);          // ended, and its id belongs to a new thread
                t = Thread{}; t.seen = true;
            }
            t.handle = OpenThread(THREAD_QUERY_INFORMATION | SYNCHRONIZE, FALSE, entry.th32ThreadID);
            if (!t.handle) continue;
            ULONG64 cycles = 0;
            if (QueryThreadCycleTime(t.handle, &cycles)) t.cycles = cycles;
            t.module = module_of(t.handle);
        }
        CloseHandle(snapshot);
        for (auto it = threads_.begin(); it != threads_.end();) {
            if (it->second.seen) { ++it; continue; }
            if (it->second.handle) CloseHandle(it->second.handle);
            it = threads_.erase(it);
        }
        if (!alive.empty()) forget_ended(alive);
    }
    // The system's GPU engine counters (the ones Task Manager shows), for cards without the library below. Loaded at run time.
    struct Pdh {
        HMODULE dll = nullptr;
        PDH_HQUERY query = nullptr;
        PDH_HCOUNTER counter = nullptr;
        decltype(&PdhOpenQueryW) open = nullptr;
        decltype(&PdhAddEnglishCounterW) add = nullptr;
        decltype(&PdhCollectQueryData) collect = nullptr;
        decltype(&PdhGetFormattedCounterArrayW) read = nullptr;
        decltype(&PdhCloseQuery) close = nullptr;
        bool reopen() {
            if (!dll) {
                dll = LoadLibraryExW(L"pdh.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
                if (!dll) return false;
                const auto get = [&](auto& f, const char* name) { f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(reinterpret_cast<void*>(GetProcAddress(dll, name))); };
                get(open, "PdhOpenQueryW"); get(add, "PdhAddEnglishCounterW"); get(collect, "PdhCollectQueryData");
                get(read, "PdhGetFormattedCounterArrayW"); get(close, "PdhCloseQuery");
            }
            if (!open || !add || !collect || !read || !close) return false;
            if (query) { close(query); query = nullptr; }
                        if (open(nullptr, 0, &query) != ERROR_SUCCESS) { query = nullptr; return false; }
            if (add(query, L"\\GPU Engine(*engtype_3D)\\Utilization Percentage", 0, &counter) != ERROR_SUCCESS) { close(query); query = nullptr; return false; }
            collect(query);
            return true;
        }
        ~Pdh() { if (query) close(query); if (dll) FreeLibrary(dll); }
    };
    static std::string program_name(DWORD pid) {
        char path[MAX_PATH] = {};
        DWORD size = MAX_PATH;
        std::string name;
        if (const HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
            if (QueryFullProcessImageNameA(process, 0, path, &size)) name = std::string(path).substr(std::string(path).find_last_of("\\/") + 1);
            CloseHandle(process);
        }
        return name.empty() ? "program " + std::to_string(pid) : name;
    }
    // Load per program -> own, others and the largest other one.
    static void split(const std::map<DWORD, double>& load, System& s) {
        DWORD other = 0;
        double most = 0;
        for (const auto& [pid, percent] : load) {
            if (pid == GetCurrentProcessId()) { s.gpu_own = percent; continue; }
            s.gpu_others += percent;
            if (percent > most) { most = percent; other = pid; }
        }
        if (other) s.gpu_other_name = program_name(other);
    }
    // NVIDIA's management library (what nvidia-smi reads). Preferred: the system's counters below jump between 0 and 98 % at
    // a steady load when two programs share the card (RTX 4090, 2026-12-17). One card only: with several the index is a guess.
    struct Nvml {
        struct Utilization { unsigned gpu, memory; };
        struct Sample { unsigned pid; unsigned long long time; unsigned sm, memory, encoder, decoder; };
        HMODULE dll = nullptr;
        void* device = nullptr;
        int (*shutdown)() = nullptr;
        int (*utilization)(void*, Utilization*) = nullptr;
        int (*processes)(void*, Sample*, unsigned*, unsigned long long) = nullptr;
        int (*clock)(void*, int, unsigned*) = nullptr;
        int (*temperature)(void*, int, unsigned*) = nullptr;
        unsigned long long seen = 0;
        Nvml() {
            dll = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!dll) return;
            const auto get = [&](auto& f, const char* name) { f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(reinterpret_cast<void*>(GetProcAddress(dll, name))); };
            int (*init)() = nullptr;
            int (*count)(unsigned*) = nullptr;
            int (*handle)(unsigned, void**) = nullptr;
            get(init, "nvmlInit_v2"); get(count, "nvmlDeviceGetCount_v2"); get(handle, "nvmlDeviceGetHandleByIndex_v2"); get(shutdown, "nvmlShutdown");
            get(utilization, "nvmlDeviceGetUtilizationRates"); get(processes, "nvmlDeviceGetProcessUtilization");
            get(clock, "nvmlDeviceGetClockInfo"); get(temperature, "nvmlDeviceGetTemperature");
            unsigned cards = 0;
            if (!init || !count || !handle || !shutdown || !utilization || init() != 0) { shutdown = nullptr; return; }
            if (count(&cards) != 0 || cards != 1 || handle(0, &device) != 0) device = nullptr;
        }
        bool read(System& s) {
            Utilization u{};
            if (!device || utilization(device, &u) != 0) return false;
            s.gpu_valid = true;
            s.gpu_all = u.gpu;
            if (clock) clock(device, 0 /* graphics */, &s.gpu_mhz);
            if (temperature) temperature(device, 0 /* the chip */, &s.gpu_celsius);
            std::vector<Sample> samples(256);
            unsigned n = static_cast<unsigned>(samples.size());
            if (!processes || processes(device, samples.data(), &n, seen) != 0) { s.gpu_own = u.gpu; return true; }
            std::map<DWORD, std::pair<double, unsigned>> sums;
            for (unsigned i = 0; i < std::min<unsigned>(n, 256); ++i) {
                seen = std::max(seen, samples[i].time);
                if (samples[i].sm > 100) continue;
                auto& sum = sums[samples[i].pid];
                sum.first += samples[i].sm; ++sum.second;
            }
            std::map<DWORD, double> load;
            for (const auto& [pid, sum] : sums) load[pid] = sum.first / sum.second;
            split(load, s);
            return true;
        }
        ~Nvml() { if (shutdown) shutdown(); if (dll) FreeLibrary(dll); }
    };
    static void read_gpu(Pdh& pdh, System& s) {
        if (!pdh.query || pdh.collect(pdh.query) != ERROR_SUCCESS) return;
        DWORD bytes = 0, count = 0;
        if (pdh.read(pdh.counter, PDH_FMT_DOUBLE, &bytes, &count, nullptr) != static_cast<PDH_STATUS>(PDH_MORE_DATA) || !bytes) return;
        std::vector<std::max_align_t> storage(bytes / sizeof(std::max_align_t) + 1);
        auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(storage.data());
        if (pdh.read(pdh.counter, PDH_FMT_DOUBLE, &bytes, &count, items) != ERROR_SUCCESS) return;
        std::map<DWORD, double> load;
        for (DWORD i = 0; i < count; ++i) {     // "pid_1234_luid_..._engtype_3D"
            if (items[i].FmtValue.CStatus != ERROR_SUCCESS || std::wcsncmp(items[i].szName, L"pid_", 4) != 0) continue;
            load[std::wcstoul(items[i].szName + 4, nullptr, 10)] += items[i].FmtValue.doubleValue;
        }
        split(load, s);
        s.gpu_all = std::min(100.0, s.gpu_own + s.gpu_others);
        s.gpu_valid = true;
    }
    static uint64_t process_memory() {
        struct Counters { DWORD cb, faults; SIZE_T peak_set, set, q0, q1, q2, q3, pagefile, peak_pagefile; } m{};     // PROCESS_MEMORY_COUNTERS
        using Memory = BOOL(WINAPI*)(HANDLE, void*, DWORD);
        static const Memory memory = reinterpret_cast<Memory>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "K32GetProcessMemoryInfo")));
        m.cb = sizeof m;
        return memory && memory(GetCurrentProcess(), &m, sizeof m) ? m.set : 0;
    }
    void run() {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        Nvml nvml;
        Pdh pdh;
        if (!nvml.device) pdh.reopen();
        SYSTEM_INFO info{};
        GetSystemInfo(&info);
        uint64_t tsc = __rdtsc();
        enumerate();
        System gpu;
        const bool log = std::getenv("GDL_PERF_OVERLAY_LOG") != nullptr;      // cost of each sample
        for (unsigned tick = 1; !sleep(500); ++tick) {
            const double began = perf::now_seconds();
            System s;
            s.cores = std::max<unsigned>(1, info.dwNumberOfProcessors);
            // Thread cycle time counts the processor's constant-rate time stamp counter, so the share of one core is the
            // ratio of the two differences (GetThreadTimes only moves in 15.6 ms steps).
            const uint64_t now = __rdtsc();
            const double span = std::max(static_cast<double>(now - tsc), 1.0);
            tsc = now;
            for (auto& [id, t] : threads_) {
                ULONG64 cycles = 0;
                if (!t.handle || !QueryThreadCycleTime(t.handle, &cycles)) continue;
                const double percent = std::clamp(100.0 * static_cast<double>(cycles - t.cycles) / span, 0.0, 100.0);
                t.cycles = cycles;
                const std::string name = registered_name(id);
                group(s, name.empty() ? t.module : name, percent);
            }
            // Once a second: the system's counters take tens of ms of this thread for each reading. Half old, half new: both
            // sources are short samples that jump.
            if (tick % 2 == 0) {
                System now_gpu;
                if (!nvml.read(now_gpu)) read_gpu(pdh, now_gpu);
                if (gpu.gpu_valid && now_gpu.gpu_valid) {
                    now_gpu.gpu_all = 0.5 * (gpu.gpu_all + now_gpu.gpu_all); now_gpu.gpu_own = 0.5 * (gpu.gpu_own + now_gpu.gpu_own);
                    now_gpu.gpu_others = 0.5 * (gpu.gpu_others + now_gpu.gpu_others);
                    if (now_gpu.gpu_other_name.empty()) now_gpu.gpu_other_name = gpu.gpu_other_name;
                }
                gpu = std::move(now_gpu);
            }
            s.gpu_valid = gpu.gpu_valid; s.gpu_all = gpu.gpu_all; s.gpu_own = gpu.gpu_own; s.gpu_others = gpu.gpu_others;
            s.gpu_other_name = gpu.gpu_other_name; s.gpu_mhz = gpu.gpu_mhz; s.gpu_celsius = gpu.gpu_celsius;
            s.memory = process_memory();
            { std::lock_guard lock(mutex_); result_ = std::move(s); }
            if (tick % 8 == 0) enumerate();                 // threads that came and went
            if (tick % 40 == 7 && !nvml.device) pdh.reopen();   // programs and engines that came since
            if (log) std::fprintf(stderr, "PERF OVERLAY sampler: %.1f ms\n", (perf::now_seconds() - began) * 1000.0);
        }
        for (auto& t : threads_) if (t.second.handle) CloseHandle(t.second.handle);
        threads_.clear();
    }
#elif defined(__linux__)
    void run() {
        std::map<unsigned long, double> before;
        const double tick = static_cast<double>(std::max(1L, sysconf(_SC_CLK_TCK)));
        double last = perf::now_seconds();
        do {
            System s;
            s.cores = std::max(1u, std::thread::hardware_concurrency());
            const double now = perf::now_seconds();
            std::map<unsigned long, double> after;
            std::vector<unsigned long> alive;
            if (DIR* dir = opendir("/proc/self/task")) {
                while (const dirent* e = readdir(dir)) {
                    const unsigned long id = std::strtoul(e->d_name, nullptr, 10);
                    if (!id) continue;
                    alive.push_back(id);
                    std::ifstream file("/proc/self/task/" + std::to_string(id) + "/stat");
                    std::string line;
                    std::getline(file, line);
                    const auto close = line.rfind(')'), open = line.find('(');
                    if (close == std::string::npos || open == std::string::npos) continue;
                    unsigned long user = 0, system = 0;
                    if (std::sscanf(line.c_str() + close + 1, " %*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu", &user, &system) != 2) continue;
                    const double used = static_cast<double>(user + system) / tick;
                    after[id] = used;
                    const auto b = before.find(id);
                    if (b == before.end()) continue;
                    const std::string name = registered_name(id);
                    group(s, name.empty() ? line.substr(open + 1, close - open - 1) : name, std::clamp(100.0 * (used - b->second) / std::max(now - last, 1e-3), 0.0, 100.0));
                }
                closedir(dir);
            }
            if (!alive.empty()) forget_ended(alive);
            before = std::move(after); last = now;
            unsigned long pages = 0, resident = 0;
            std::ifstream("/proc/self/statm") >> pages >> resident;
            s.memory = uint64_t(resident) * uint64_t(sysconf(_SC_PAGESIZE));
            std::lock_guard lock(mutex_);
            result_ = std::move(s);
        } while (!sleep(1000));     // clock ticks are 10 ms
    }
#else
    void run() {}
#endif
};

}  // namespace gdl::perf_overlay
