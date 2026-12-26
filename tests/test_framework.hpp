#pragma once

#include <chrono>
#include <exception>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace atlas::test {

struct TestCase {
    std::string name;
    std::function<void()> fn;
};

class TestRegistry {
public:
    static TestRegistry& instance() {
        static TestRegistry reg;
        return reg;
    }

    void add(std::string name, std::function<void()> fn) {
        cases_.push_back(TestCase{std::move(name), std::move(fn)});
    }

    int run_all() {
        int passed = 0;
        int failed = 0;
        for (const auto& tc : cases_) {
            auto start = std::chrono::steady_clock::now();
            try {
                tc.fn();
                auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                              std::chrono::steady_clock::now() - start)
                              .count();
                std::cout << "[PASS] " << tc.name << " (" << ms << " ms)\n";
                ++passed;
            } catch (const std::exception& ex) {
                std::cerr << "[FAIL] " << tc.name << " -> " << ex.what() << "\n";
                ++failed;
            } catch (...) {
                std::cerr << "[FAIL] " << tc.name << " -> unknown exception\n";
                ++failed;
            }
        }
        std::cout << "Summary: " << passed << " passed, " << failed << " failed, "
                  << cases_.size() << " total\n";
        return failed == 0 ? 0 : 1;
    }

private:
    std::vector<TestCase> cases_;
};

struct TestRegistrar {
    TestRegistrar(const char* name, std::function<void()> fn) {
        TestRegistry::instance().add(name, std::move(fn));
    }
};

inline void fail_assert(const char* expr, const char* file, int line, const std::string& detail = "") {
    std::ostringstream oss;
    oss << file << ":" << line << ": assertion failed: " << expr;
    if (!detail.empty()) {
        oss << " (" << detail << ")";
    }
    throw std::runtime_error(oss.str());
}

}  // namespace atlas::test

#define ATLAS_TEST(Name)                                                  \
    static void test_fn_##Name();                                         \
    static ::atlas::test::TestRegistrar test_reg_##Name(#Name, test_fn_##Name); \
    static void test_fn_##Name()

#define ASSERT_TRUE(expr)                                                 \
    do {                                                                  \
        if (!(expr)) {                                                    \
            ::atlas::test::fail_assert(#expr, __FILE__, __LINE__);        \
        }                                                                 \
    } while (0)

#define ASSERT_FALSE(expr) ASSERT_TRUE(!(expr))

#define ASSERT_EQ(a, b)                                                   \
    do {                                                                  \
        auto _va = (a);                                                   \
        auto _vb = (b);                                                   \
        if (!(_va == _vb)) {                                              \
            std::ostringstream _oss;                                      \
            _oss << "expected equal";                                     \
            ::atlas::test::fail_assert(#a " == " #b, __FILE__, __LINE__, _oss.str()); \
        }                                                                 \
    } while (0)

#define ASSERT_NE(a, b)                                                   \
    do {                                                                  \
        auto _va = (a);                                                   \
        auto _vb = (b);                                                   \
        if (_va == _vb) {                                                 \
            ::atlas::test::fail_assert(#a " != " #b, __FILE__, __LINE__); \
        }                                                                 \
    } while (0)

#define ATLAS_TEST_MAIN()                                                 \
    int main() { return ::atlas::test::TestRegistry::instance().run_all(); }
