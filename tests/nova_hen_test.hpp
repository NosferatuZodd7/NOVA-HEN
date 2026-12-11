// SPDX-License-Identifier: GPL-3.0-or-later
// Minimal test harness: TEST(name) { CHECK(cond); }, one executable per file.
#pragma once

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace nht {
struct Case {
    const char* name;
    std::function<void()> fn;
};
inline std::vector<Case>& cases() {
    static std::vector<Case> c;
    return c;
}
inline int& failures() {
    static int f = 0;
    return f;
}
struct Reg {
    Reg(const char* n, std::function<void()> f) { cases().push_back({n, std::move(f)}); }
};
}  // namespace nht

#define NHT_CAT2(a, b) a##b
#define NHT_CAT(a, b) NHT_CAT2(a, b)
#define TEST(name)                                                    \
    static void name();                                               \
    static nht::Reg NHT_CAT(reg_, name)(#name, name);                 \
    static void name()
#define CHECK(cond)                                                                    \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            std::fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
            ++nht::failures();                                                         \
        }                                                                              \
    } while (0)
#define REQUIRE(cond)                                                                  \
    do {                                                                               \
        if (!(cond)) {                                                                 \
            std::fprintf(stderr, "  FATAL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
            ++nht::failures();                                                         \
            return;                                                                    \
        }                                                                              \
    } while (0)
#define CHECK_EQ(a, b) CHECK((a) == (b))

#define NHT_MAIN()                                                          \
    int main() {                                                            \
        int failed_cases = 0;                                               \
        for (auto& c : nht::cases()) {                                      \
            int before = nht::failures();                                   \
            c.fn();                                                         \
            bool ok = nht::failures() == before;                            \
            failed_cases += !ok;                                            \
            std::printf("[%s] %s\n", ok ? " OK " : "FAIL", c.name);         \
        }                                                                   \
        std::printf("%zu cases, %d failed\n", nht::cases().size(), failed_cases); \
        return failed_cases ? 1 : 0;                                        \
    }
