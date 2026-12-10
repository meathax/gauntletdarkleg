#pragma once
// Linux x86-64-v3 player variant (docs/linux_portability.md, "Linux player performance build").
// The Linux packages carry the baseline x86-64 player and, beside it, "<player>-x86-64-v3" built with
// -march=x86-64-v3 (AVX2, FMA, BMI1/2, MOVBE, F16C, LZCNT) and floating-point contraction off, so both compute
// identical results. The baseline player calls maybe_exec_isa_variant() first thing: on a CPU (and kernel) with
// every x86-64-v3 feature it replaces itself with the variant, with the same arguments and environment.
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
#else
namespace gdl { inline void maybe_exec_isa_variant(char **) {} }
#endif
