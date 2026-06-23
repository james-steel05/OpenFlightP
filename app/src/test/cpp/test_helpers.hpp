# test_helpers.hpp — host-side test utilities
#pragma once

#include <cstdio>
#include <cstdlib>
#include <string>

namespace aviation::test {

inline std::string tempPath(const char* suffix) {
    const char* tmp = std::getenv("TMPDIR");
    std::string base = (tmp != nullptr) ? tmp : "/tmp";
    base += "/aviation_test_XXXXXX";
    base += suffix;
    if (std::mktemp(base.data()) == nullptr) {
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
