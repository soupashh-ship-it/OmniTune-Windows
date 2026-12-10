// Minimal assertion harness so every CTest is a plain console program that returns non-zero on failure
// (no external test framework: static CRT, no vcpkg, one self-contained tree).
#pragma once

#include <cstdio>
#include <string>

namespace ottest {

inline int& failures() {
    static int count = 0;
    return count;
}

inline void expect(bool ok, const char* expr, const char* file, int line) {
    if (ok) return;
    ++failures();
    std::fprintf(stderr, "FAIL %s:%d: %s\n", file, line, expr);
}

template <class A, class B>
inline void expectEq(const A& a, const B& b, const char* expr, const char* file, int line) {
    if (a == b) return;
    ++failures();
    std::fprintf(stderr, "FAIL %s:%d: %s\n", file, line, expr);
}

inline int report(const char* name) {
    if (failures() == 0) {
        std::printf("PASS %s\n", name);
        return 0;
    }
    std::printf("FAILED %s (%d assertion(s))\n", name, failures());
    return 1;
}

} // namespace ottest

#define EXPECT(cond) ::ottest::expect((cond), #cond, __FILE__, __LINE__)
#define EXPECT_EQ(a, b) ::ottest::expectEq((a), (b), #a " == " #b, __FILE__, __LINE__)
