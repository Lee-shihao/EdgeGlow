#pragma once

#include <cmath>
#include <cstring>
#include <cwchar>
#include <iostream>
#include <sstream>
#include <string>
#include <type_traits>
#include <vector>

namespace egtest {

struct TestCase {
    const char* name;
    const char* file;
    void (*func)();
};

inline std::vector<TestCase>& Registry()
{
    static std::vector<TestCase> registry;
    return registry;
}

inline int RegisterTest(const char* name, const char* file, void (*func)())
{
    Registry().push_back(TestCase{name, file, func});
    return static_cast<int>(Registry().size());
}

inline int& CurrentTestFailures()
{
    static int failures = 0;
    return failures;
}

inline std::string Truncate(std::string value)
{
    const size_t limit = 300;
    if (value.size() > limit) {
        value.resize(limit);
        value += "...";
    }
    return value;
}

template <typename T>
std::string Stringify(const T& value)
{
    using D = std::decay_t<T>;
    if constexpr (std::is_same_v<D, bool>) {
        return value ? "true" : "false";
    } else if constexpr (std::is_pointer_v<D> &&
                         std::is_same_v<std::remove_cv_t<std::remove_pointer_t<D>>, wchar_t>) {
        const wchar_t* text = value;
        if (text == nullptr) {
            return "null";
        }
        std::string out;
        for (; *text != L'\0' && out.size() < 300; ++text) {
            const wchar_t ch = *text;
            if (ch >= 32 && ch < 127) {
                out.push_back(static_cast<char>(ch));
            } else {
                out.push_back('?');
            }
        }
        return "\"" + out + "\"";
    } else if constexpr (std::is_same_v<D, std::string>) {
        return "\"" + Truncate(value) + "\"";
    } else if constexpr (std::is_enum_v<D>) {
        return std::to_string(static_cast<long long>(value));
    } else if constexpr (std::is_integral_v<D> || std::is_floating_point_v<D>) {
        std::ostringstream stream;
        stream << value;
        return stream.str();
    } else {
        return "<value>";
    }
}

inline bool ReportFailure(const char* file, int line, const std::string& message)
{
    std::cout << "        FAIL " << file << ":" << line << "  " << message << "\n";
    ++CurrentTestFailures();
    return false;
}

} // namespace egtest

#define TEST_CASE(name)                                                              \
    static void egtest_##name();                                                     \
    [[maybe_unused]] static const int egtest_reg_##name =                            \
        egtest::RegisterTest(#name, __FILE__, egtest_##name);                        \
    static void egtest_##name()

#define CHECK(expr)                                                                  \
    do {                                                                             \
        if (!(expr)) {                                                               \
            egtest::ReportFailure(__FILE__, __LINE__,                                \
                                  std::string("CHECK(") + #expr + ")");              \
        }                                                                            \
    } while (0)

#define CHECK_TRUE(expr) CHECK((expr))
#define CHECK_FALSE(expr) CHECK(!(expr))

#define REQUIRE(expr)                                                                \
    do {                                                                             \
        if (!(expr)) {                                                               \
            egtest::ReportFailure(__FILE__, __LINE__,                                \
                                  std::string("REQUIRE(") + #expr + ")");            \
            return;                                                                  \
        }                                                                            \
    } while (0)

#define CHECK_EQ(a, b)                                                               \
    do {                                                                             \
        auto&& eg_a = (a);                                                           \
        auto&& eg_b = (b);                                                           \
        if (!(eg_a == eg_b)) {                                                       \
            egtest::ReportFailure(__FILE__, __LINE__,                                \
                std::string("CHECK_EQ(" #a ", " #b ") got ") +                       \
                    egtest::Stringify(eg_a) + " vs " + egtest::Stringify(eg_b));     \
        }                                                                            \
    } while (0)

#define CHECK_NE(a, b)                                                               \
    do {                                                                             \
        auto&& eg_a = (a);                                                           \
        auto&& eg_b = (b);                                                           \
        if (eg_a == eg_b) {                                                          \
            egtest::ReportFailure(__FILE__, __LINE__,                                \
                std::string("CHECK_NE(" #a ", " #b ") both ") +                      \
                    egtest::Stringify(eg_a));                                        \
        }                                                                            \
    } while (0)

#define CHECK_NEAR(a, b, eps)                                                        \
    do {                                                                             \
        const double eg_a = static_cast<double>(a);                                  \
        const double eg_b = static_cast<double>(b);                                  \
        const double eg_eps = static_cast<double>(eps);                              \
        if (std::fabs(eg_a - eg_b) > eg_eps) {                                       \
            egtest::ReportFailure(__FILE__, __LINE__,                                \
                std::string("CHECK_NEAR(" #a ", " #b ") got ") +                     \
                    egtest::Stringify(eg_a) + " vs " + egtest::Stringify(eg_b));     \
        }                                                                            \
    } while (0)

#define CHECK_WSTREQ(a, b)                                                           \
    do {                                                                             \
        const wchar_t* eg_a = (a);                                                   \
        const wchar_t* eg_b = (b);                                                   \
        const bool eg_eq = (eg_a == nullptr || eg_b == nullptr)                      \
                               ? (eg_a == eg_b)                                      \
                               : (wcscmp(eg_a, eg_b) == 0);                          \
        if (!eg_eq) {                                                                \
            egtest::ReportFailure(__FILE__, __LINE__,                                \
                std::string("CHECK_WSTREQ(" #a ", " #b ") got ") +                   \
                    egtest::Stringify(eg_a) + " vs " + egtest::Stringify(eg_b));     \
        }                                                                            \
    } while (0)

#define CHECK_WSCONTAINS(haystack, needle)                                           \
    do {                                                                             \
        const wchar_t* eg_h = (haystack);                                            \
        const wchar_t* eg_n = (needle);                                              \
        if (eg_h == nullptr || eg_n == nullptr || wcsstr(eg_h, eg_n) == nullptr) {   \
            egtest::ReportFailure(__FILE__, __LINE__,                                \
                std::string("CHECK_WSCONTAINS missing ") + egtest::Stringify(eg_n) + \
                    " in " + egtest::Stringify(eg_h));                               \
        }                                                                            \
    } while (0)

#define CHECK_SCONTAINS(haystack, needle)                                            \
    do {                                                                             \
        const std::string eg_h = (haystack);                                         \
        const std::string eg_n = (needle);                                           \
        if (eg_h.find(eg_n) == std::string::npos) {                                  \
            egtest::ReportFailure(__FILE__, __LINE__,                                \
                std::string("CHECK_SCONTAINS missing ") + egtest::Stringify(eg_n) +  \
                    " in " + egtest::Stringify(eg_h));                               \
        }                                                                            \
    } while (0)
