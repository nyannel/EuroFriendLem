#pragma once
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>

namespace voxtest {
inline int g_failures = 0;
inline int g_checks = 0;
}

#define CHECK(cond) do { \
    ++voxtest::g_checks; \
    if (!(cond)) { \
        ++voxtest::g_failures; \
        std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << ": " << #cond << "\n"; \
    } \
} while (0)

#define CHECK_MSG(cond, msg) do { \
    ++voxtest::g_checks; \
    if (!(cond)) { \
        ++voxtest::g_failures; \
        std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << ": " << #cond << " — " << msg << "\n"; \
    } \
} while (0)

#define CHECK_NEAR(a, b, eps) do { \
    ++voxtest::g_checks; \
    const double va_ = static_cast<double>(a); \
    const double vb_ = static_cast<double>(b); \
    if (std::fabs(va_ - vb_) > (eps)) { \
        ++voxtest::g_failures; \
        std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << ": " << #a << "=" << va_ \
                  << " vs " << #b << "=" << vb_ << " (eps " << (eps) << ")\n"; \
    } \
} while (0)

#define TEST_MAIN() \
    int main() { \
        runTests(); \
        std::cout << (voxtest::g_failures == 0 ? "PASS" : "FAIL") << " (" \
                  << (voxtest::g_checks - voxtest::g_failures) << "/" << voxtest::g_checks \
                  << " checks)\n"; \
        return voxtest::g_failures == 0 ? 0 : 1; \
    }
