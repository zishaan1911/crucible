#pragma once

#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace cppc_test {

struct TestCase {
    std::string name;
    void (*fn)();
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> r;
    return r;
}

struct Registrar {
    Registrar(const char* name, void (*fn)()) {
        registry().push_back(TestCase{name, fn});
    }
};

#define CPPC_TEST(name)                                          \
    static void test_##name();                                   \
    static ::cppc_test::Registrar reg_##name(#name, test_##name); \
    static void test_##name()

#define CPPC_ASSERT(cond)                                                        \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::ostringstream ss;                                               \
            ss << __FILE__ << ":" << __LINE__ << ": assertion failed: " << #cond; \
            throw std::runtime_error(ss.str());                                  \
        }                                                                        \
    } while (0)

#define CPPC_ASSERT_EQ(a, b)                                                     \
    do {                                                                         \
        auto va = (a);                                                           \
        auto vb = (b);                                                           \
        if (!(va == vb)) {                                                       \
            std::ostringstream ss;                                               \
            ss << __FILE__ << ":" << __LINE__ << ": expected " << #a << " == "   \
               << #b << " (" << va << " vs " << vb << ")";                       \
            throw std::runtime_error(ss.str());                                  \
        }                                                                        \
    } while (0)

inline int run_all_tests() {
    int passed = 0;
    int failed = 0;
    for (const auto& tc : registry()) {
        try {
            tc.fn();
            std::cout << "[PASS] " << tc.name << "\n";
            ++passed;
        } catch (const std::exception& ex) {
            std::cerr << "[FAIL] " << tc.name << ": " << ex.what() << "\n";
            ++failed;
        }
    }
    std::cout << "\nSummary: " << passed << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}

}  // namespace cppc_test
