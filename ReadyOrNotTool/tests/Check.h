// Minimal assertion helpers. No external test dependency: these tests must be
// buildable anywhere, including on a machine with no MSVC.
#pragma once

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace check {

inline int g_failures = 0;
inline int g_checks = 0;

inline void Report(bool ok, const char* expression, const char* file, int line,
                   const std::string& detail) {
    ++g_checks;
    if (ok) return;
    ++g_failures;
    std::printf("  FAIL %s:%d\n       %s\n", file, line, expression);
    if (!detail.empty()) std::printf("       %s\n", detail.c_str());
}

inline std::string Near(double got, double want, double tolerance) {
    char buffer[192];
    std::snprintf(buffer, sizeof(buffer), "got %.9g, want %.9g (tolerance %.3g, diff %.3g)", got, want,
                  tolerance, std::fabs(got - want));
    return buffer;
}

inline int Finish(const char* suite) {
    std::printf("%s: %d checks, %d failures\n", suite, g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}

}  // namespace check

#define CHECK(expr) ::check::Report((expr), #expr, __FILE__, __LINE__, "")
#define CHECK_MSG(expr, detail) ::check::Report((expr), #expr, __FILE__, __LINE__, (detail))
#define CHECK_NEAR(got, want, tol)                                                       \
    ::check::Report(std::fabs(static_cast<double>(got) - static_cast<double>(want)) <= (tol), \
                    #got " ~= " #want, __FILE__, __LINE__,                                \
                    ::check::Near(static_cast<double>(got), static_cast<double>(want), (tol)))
