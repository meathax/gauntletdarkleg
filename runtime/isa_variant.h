#pragma once
// x86-64-v3 player variant (docs/linux_portability.md, "Linux player performance build"; Windows since 2026-12-11).
// The packages carry the baseline x86-64 player and, beside it, "<player>-x86-64-v3" (Windows:
// "<player>-x86-64-v3.exe") built with -march=x86-64-v3 (AVX2, FMA, BMI1/2, MOVBE, F16C, LZCNT) and floating-point
// contraction off, so both compute identical results. The baseline player calls maybe_exec_isa_variant() first
// thing: on a CPU (and OS) with every x86-64-v3 feature it hands over to the variant, with the same arguments and
// environment. Linux replaces the process (execv). Windows has no exec: the baseline player starts the variant as
// a child with the same command line, environment, working directory, standard handles, show state and priority
// class, waits for it and exits with its exit code; a kill-on-close job ties the child's life to the waiting
// parent, so ending the process a launcher started also ends the game.
// GDL_ISA_VARIANT=baseline keeps the baseline player. Anything missing or failing keeps the baseline player.
#if defined(__linux__) && defined(__x86_64__) && !defined(GDL_ISA_VARIANT_BUILD)
#include <climits>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>

namespace gdl {
inline void maybe_exec_isa_variant(char **argv) {
    const char *choice = std::getenv("GDL_ISA_VARIANT");
    if (choice && std::strcmp(choice, "baseline") == 0) return;
    if (std::getenv("GDL_ISA_VARIANT_ACTIVE")) return;   // never loop if the variant was not built as one
    __builtin_cpu_init();
    if (!__builtin_cpu_supports("x86-64-v3")) return;    // includes the OS (XSAVE) check for AVX state
    char self[PATH_MAX];
    const ssize_t length = ::readlink("/proc/self/exe", self, sizeof(self) - 1);
    if (length <= 0) return;
    const std::string variant = std::string(self, size_t(length)) + "-x86-64-v3";
    if (::access(variant.c_str(), X_OK) != 0) return;
    ::setenv("GDL_ISA_VARIANT_ACTIVE", "x86-64-v3", 1);
    ::execv(variant.c_str(), argv);
    ::unsetenv("GDL_ISA_VARIANT_ACTIVE");                // exec failed: carry on as the baseline player
}
}
#elif defined(_WIN32) && defined(__x86_64__) && !defined(GDL_ISA_VARIANT_BUILD) && (defined(__clang__) || defined(__GNUC__))
#include <cpuid.h>
#include <cstdlib>
#include <cstring>
#include <string>

// The few Win32 calls needed, under private names bound to the real symbols: this header is included by a file
// that declares Win32 functions by hand instead of including <windows.h>, and must not clash with either.
extern "C" {
unsigned long gdl_isa_GetModuleFileNameW(void *, wchar_t *, unsigned long) __asm__("GetModuleFileNameW");
unsigned long gdl_isa_GetFileAttributesW(const wchar_t *) __asm__("GetFileAttributesW");
wchar_t *gdl_isa_GetCommandLineW(void) __asm__("GetCommandLineW");
void gdl_isa_GetStartupInfoW(void *) __asm__("GetStartupInfoW");
int gdl_isa_SetEnvironmentVariableW(const wchar_t *, const wchar_t *) __asm__("SetEnvironmentVariableW");
int gdl_isa_CreateProcessW(const wchar_t *, wchar_t *, void *, void *, int, unsigned long, void *, const wchar_t *,
                           void *, void *) __asm__("CreateProcessW");
unsigned long gdl_isa_WaitForSingleObject(void *, unsigned long) __asm__("WaitForSingleObject");
int gdl_isa_GetExitCodeProcess(void *, unsigned long *) __asm__("GetExitCodeProcess");
[[noreturn]] void gdl_isa_ExitProcess(unsigned) __asm__("ExitProcess");
int gdl_isa_TerminateProcess(void *, unsigned) __asm__("TerminateProcess");
int gdl_isa_CloseHandle(void *) __asm__("CloseHandle");
void *gdl_isa_GetStdHandle(unsigned long) __asm__("GetStdHandle");
int gdl_isa_SetHandleInformation(void *, unsigned long, unsigned long) __asm__("SetHandleInformation");
void *gdl_isa_CreateJobObjectW(void *, const wchar_t *) __asm__("CreateJobObjectW");
int gdl_isa_SetInformationJobObject(void *, int, void *, unsigned long) __asm__("SetInformationJobObject");
int gdl_isa_AssignProcessToJobObject(void *, void *) __asm__("AssignProcessToJobObject");
unsigned long gdl_isa_ResumeThread(void *) __asm__("ResumeThread");
unsigned long gdl_isa_GetPriorityClass(void *) __asm__("GetPriorityClass");
void *gdl_isa_GetCurrentProcess(void) __asm__("GetCurrentProcess");
int gdl_isa_AllowSetForegroundWindow(unsigned long) __asm__("AllowSetForegroundWindow");
}

namespace gdl {
namespace isa_variant_detail {
struct StartupInfo {            // STARTUPINFOW
    unsigned long cb;
    wchar_t *reserved, *desktop, *title;
    unsigned long x, y, x_size, y_size, x_chars, y_chars, fill, flags;
    unsigned short show_window, reserved2_size;
    unsigned char *reserved2;
    void *std_input, *std_output, *std_error;
};
struct ProcessInfo { void *process, *thread; unsigned long process_id, thread_id; };   // PROCESS_INFORMATION
static_assert(sizeof(StartupInfo) == 104 && sizeof(ProcessInfo) == 24, "Win64 layouts");

// Every x86-64-v3 feature (and the v2 ones below it), and the OS saving the AVX register state.
inline bool cpu_has_x86_64_v3() {
    unsigned a = 0, b = 0, c = 0, d = 0;
    if (!__get_cpuid(1, &a, &b, &c, &d)) return false;
    const unsigned leaf1 = (1u << 0) /*SSE3*/ | (1u << 9) /*SSSE3*/ | (1u << 12) /*FMA*/ | (1u << 13) /*CMPXCHG16B*/ |
                           (1u << 19) /*SSE4.1*/ | (1u << 20) /*SSE4.2*/ | (1u << 22) /*MOVBE*/ | (1u << 23) /*POPCNT*/ |
                           (1u << 26) /*XSAVE*/ | (1u << 27) /*OSXSAVE*/ | (1u << 28) /*AVX*/ | (1u << 29) /*F16C*/;
    if ((c & leaf1) != leaf1) return false;
    unsigned xcr0_low = 0, xcr0_high = 0;
    __asm__ volatile(".byte 0x0f, 0x01, 0xd0" /*xgetbv*/ : "=a"(xcr0_low), "=d"(xcr0_high) : "c"(0u));
    if ((xcr0_low & 6u) != 6u) return false;             // XMM and YMM state enabled by the OS
    if (!__get_cpuid_count(7, 0, &a, &b, &c, &d)) return false;
    const unsigned leaf7 = (1u << 3) /*BMI1*/ | (1u << 5) /*AVX2*/ | (1u << 8) /*BMI2*/;
    if ((b & leaf7) != leaf7) return false;
    if (!__get_cpuid(0x80000001u, &a, &b, &c, &d)) return false;
    const unsigned extended = (1u << 0) /*LAHF/SAHF*/ | (1u << 5) /*LZCNT*/;
    return (c & extended) == extended;
}
}

inline void maybe_exec_isa_variant(char **) {
    using namespace isa_variant_detail;
    const char *choice = std::getenv("GDL_ISA_VARIANT");
    if (choice && std::strcmp(choice, "baseline") == 0) return;
    if (std::getenv("GDL_ISA_VARIANT_ACTIVE")) return;   // never loop if the variant was not built as one
    if (!cpu_has_x86_64_v3()) return;
    std::wstring variant(32768, L'\0');
    const unsigned long length = gdl_isa_GetModuleFileNameW(nullptr, variant.data(), (unsigned long)variant.size());
    if (!length || length >= variant.size()) return;
    variant.resize(length);
    if (variant.size() > 4 && (variant.compare(variant.size() - 4, 4, L".exe") == 0 ||
                               variant.compare(variant.size() - 4, 4, L".EXE") == 0))
        variant.resize(variant.size() - 4);
    variant += L"-x86-64-v3.exe";
    const unsigned long attributes = gdl_isa_GetFileAttributesW(variant.c_str());
    if (attributes == 0xFFFFFFFFul || (attributes & 0x10ul /*directory*/)) return;

    StartupInfo startup;                                  // the show state, desktop and title this player was given
    std::memset(&startup, 0, sizeof startup);
    gdl_isa_GetStartupInfoW(&startup);
    startup.cb = sizeof startup;
    startup.reserved = nullptr;
    startup.reserved2_size = 0;
    startup.reserved2 = nullptr;
    void *const std_handles[3] = {gdl_isa_GetStdHandle((unsigned long)-10), gdl_isa_GetStdHandle((unsigned long)-11),
                                  gdl_isa_GetStdHandle((unsigned long)-12)};
    bool any_handle = false;
    for (void *handle : std_handles)
        if (handle && handle != (void *)(long long)-1) {
            any_handle = true;
            gdl_isa_SetHandleInformation(handle, 1 /*HANDLE_FLAG_INHERIT*/, 1);   // redirected logs reach the variant
        }
    if (any_handle) {
        startup.flags |= 0x100;                           // STARTF_USESTDHANDLES
        startup.std_input = std_handles[0];
        startup.std_output = std_handles[1];
        startup.std_error = std_handles[2];
    }
    std::wstring command(gdl_isa_GetCommandLineW());      // CreateProcessW may write to its command line
    unsigned long flags = 0x4 /*CREATE_SUSPENDED*/ | gdl_isa_GetPriorityClass(gdl_isa_GetCurrentProcess());

    // The variant dies with this process (Task Manager or a launcher ending the process it started). Processes the
    // game starts itself stay outside the job, exactly as they are without a variant (castle_refresh.cpp).
    void *const job = gdl_isa_CreateJobObjectW(nullptr, nullptr);
    if (job) {
        alignas(8) unsigned char limits[144] = {};        // JOBOBJECT_EXTENDED_LIMIT_INFORMATION
        const unsigned long limit_flags = 0x2000 /*KILL_ON_JOB_CLOSE*/ | 0x1000 /*SILENT_BREAKAWAY_OK*/ | 0x800 /*BREAKAWAY_OK*/;
        std::memcpy(limits + 16, &limit_flags, sizeof limit_flags);   // BasicLimitInformation.LimitFlags
        gdl_isa_SetInformationJobObject(job, 9 /*JobObjectExtendedLimitInformation*/, limits, sizeof limits);
    }
    gdl_isa_SetEnvironmentVariableW(L"GDL_ISA_VARIANT_ACTIVE", L"x86-64-v3");
    ProcessInfo child{};
    if (!gdl_isa_CreateProcessW(variant.c_str(), command.data(), nullptr, nullptr, 1 /*inherit handles*/, flags, nullptr,
                                nullptr, &startup, &child)) {
        gdl_isa_SetEnvironmentVariableW(L"GDL_ISA_VARIANT_ACTIVE", nullptr);   // carry on as the baseline player
        if (job) gdl_isa_CloseHandle(job);
        return;
    }
    if (job) gdl_isa_AssignProcessToJobObject(job, child.process);   // refused inside some launcher jobs: harmless
    gdl_isa_AllowSetForegroundWindow(child.process_id);   // the game window may take the focus this process was given
    if (gdl_isa_ResumeThread(child.thread) == 0xFFFFFFFFul) {
        gdl_isa_TerminateProcess(child.process, 1);       // never started: nothing ran, carry on as the baseline player
        gdl_isa_CloseHandle(child.thread);
        gdl_isa_CloseHandle(child.process);
        if (job) gdl_isa_CloseHandle(job);
        gdl_isa_SetEnvironmentVariableW(L"GDL_ISA_VARIANT_ACTIVE", nullptr);
        return;
    }
    gdl_isa_CloseHandle(child.thread);
    gdl_isa_WaitForSingleObject(child.process, 0xFFFFFFFFul);
    unsigned long code = 1;
    gdl_isa_GetExitCodeProcess(child.process, &code);
    gdl_isa_ExitProcess((unsigned)code);                  // the job handle closes with this process
}
}
#else
namespace gdl { inline void maybe_exec_isa_variant(char **) {} }
#endif
