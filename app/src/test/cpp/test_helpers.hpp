// test_helpers.hpp - host-side test utilities
#pragma once

#include <cstdio>
#include <cstdarg>
#include <cstdlib>
#include <string>

#if defined(AVIATION_HOST_BUILD)
// mktemp is a POSIX symbol; MinGW provides it via <unistd.h>.
#include <unistd.h>
#endif

// Android log shim: the production engine calls __android_log_print
// from a handful of places (Engine.cpp etc.). Under AVIATION_HOST_BUILD
// those calls need to compile and produce visible output without the
// NDK header. This shim maps them to std::fprintf(stderr) so the host
// build stays warning-free.
#if defined(AVIATION_HOST_BUILD)
#ifndef ANDROID_LOG_INFO
#define ANDROID_LOG_INFO  4
#endif
#ifndef ANDROID_LOG_WARN
#define ANDROID_LOG_WARN  5
#endif
#ifndef ANDROID_LOG_ERROR
#define ANDROID_LOG_ERROR 6
#endif
#ifndef ANDROID_LOG_DEBUG
#define ANDROID_LOG_DEBUG 3
#endif
inline void __android_log_print(int priority, const char* tag,
                                const char* fmt, ...) {
    static const char* kLevel[] = {"?", "?", "?", "D", "I", "W", "E"};
    const int p = (priority < 0 || priority > 6) ? 0 : priority;
    std::fprintf(stderr, "[%s/%s] ", kLevel[p], tag);
    std::va_list ap;
    va_start(ap, fmt);
    std::vfprintf(stderr, fmt, ap);
    va_end(ap);
    std::fputc('\n', stderr);
}
#endif // AVIATION_HOST_BUILD

namespace aviation::test {

inline std::string tempPath(const char* suffix) {
    const char* tmp = std::getenv("TMPDIR");
    std::string base = (tmp != nullptr) ? tmp : "/tmp";
    base += "/aviation_test_XXXXXX";
    base += suffix;
    if (::mktemp(base.data()) == nullptr) {
        std::perror("mktemp");
        std::abort();
    }
    return base;
}

#define AVIATION_REQUIRE(cond)                                            \
    do {                                                                  \
        if (!(cond)) {                                                    \
            std::fprintf(stderr, "REQUIRE failed: %s @ %s:%d\n",          \
                         #cond, __FILE__, __LINE__);                      \
            std::abort();                                                 \
        }                                                                 \
    } while (0)

} // namespace aviation::test
