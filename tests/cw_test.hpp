// CarrierWave - dependency-free test harness
//
// Deliberately self-contained: the test suite must build on an air-gapped
// build agent with nothing but a compiler, which rules out fetching a
// third-party framework at configure time.
#pragma once

#include <cmath>
#include <cstdio>
#include <exception>
#include <functional>
#include <string>
#include <vector>

namespace cwtest {

struct TestCase {
    std::string name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> cases;
    return cases;
}

struct Registrar {
    Registrar(const char* name, std::function<void()> fn) {
        registry().push_back(TestCase{ name, std::move(fn) });
    }
};

class AssertionFailure : public std::exception {
public:
    explicit AssertionFailure(std::string message) : message_(std::move(message)) {}
    [[nodiscard]] const char* what() const noexcept override { return message_.c_str(); }
private:
    std::string message_;
};

inline void fail(const char* file, int line, const std::string& detail) {
    throw AssertionFailure(std::string(file) + ":" + std::to_string(line) + "  " + detail);
}

inline int run(const char* filter = nullptr) {
    int passed = 0, failed = 0;
    for (const auto& test : registry()) {
        if (filter != nullptr && test.name.find(filter) == std::string::npos) continue;
        try {
            test.fn();
            std::printf("  [ ok ] %s\n", test.name.c_str());
            ++passed;
        } catch (const std::exception& e) {
            std::printf("  [FAIL] %s\n         %s\n", test.name.c_str(), e.what());
            ++failed;
        }
    }
    std::printf("\n%d passed, %d failed\n", passed, failed);
    return failed == 0 ? 0 : 1;
}

} // namespace cwtest

#define CW_TEST(name)                                                             \
    static void name();                                                           \
    static ::cwtest::Registrar cw_registrar_##name(#name, &name);                 \
    static void name()

#define CW_CHECK(cond)                                                            \
    do { if (!(cond)) ::cwtest::fail(__FILE__, __LINE__, "expected: " #cond); } while (false)

#define CW_CHECK_MSG(cond, msg)                                                   \
    do { if (!(cond)) ::cwtest::fail(__FILE__, __LINE__, std::string(msg)); } while (false)

#define CW_CHECK_EQ(a, b)                                                         \
    do { if (!((a) == (b)))                                                       \
        ::cwtest::fail(__FILE__, __LINE__, "expected " #a " == " #b); } while (false)

#define CW_CHECK_NEAR(a, b, tol)                                                  \
    do {                                                                          \
        const double cw_a = static_cast<double>(a);                               \
        const double cw_b = static_cast<double>(b);                               \
        if (std::fabs(cw_a - cw_b) > (tol))                                       \
            ::cwtest::fail(__FILE__, __LINE__,                                    \
                std::string(#a " = ") + std::to_string(cw_a) +                    \
                ", expected " + std::to_string(cw_b) +                            \
                " +/- " + std::to_string(static_cast<double>(tol)));               \
    } while (false)
