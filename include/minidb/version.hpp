// ============================================================================
//  MiniDB — версия и сведения о сборке
//
//  Константы версии и version_string(), а также имя/версия компилятора
//  и стандарт C++, с которым собран бинарник (используется в --version).
// ============================================================================

#pragma once

#include <format>
#include <string>
#include <string_view>

namespace minidb {

inline constexpr int kVersionMajor = 0;
inline constexpr int kVersionMinor = 1;
inline constexpr int kVersionPatch = 0;

inline constexpr std::string_view kProjectName = "MiniDB";
inline constexpr std::string_view kVersionString = "0.1.0";

inline constexpr std::string_view kBuildType =
#if defined(NDEBUG)
    "Release";
#else
    "Debug";
#endif

/// Версия в формате "0.1.0".
[[nodiscard]] inline std::string version_string() {
    return std::format("{}.{}.{}", kVersionMajor, kVersionMinor, kVersionPatch);
}

/// Имя компилятора, которым собран бинарник.
[[nodiscard]] constexpr std::string_view compiler_name() noexcept {
#if defined(__clang__)
    return "Clang";
#elif defined(__GNUC__)
    return "GCC";
#elif defined(_MSC_VER)
    return "MSVC";
#else
    return "unknown";
#endif
}

/// Версия компилятора.
[[nodiscard]] inline std::string compiler_version_string() {
#if defined(__clang__)
    return std::format("{}.{}.{}", __clang_major__, __clang_minor__, __clang_patchlevel__);
#elif defined(__GNUC__)
    return std::format("{}.{}.{}", __GNUC__, __GNUC_MINOR__, __GNUC_PATCHLEVEL__);
#elif defined(_MSC_VER)
    return std::format("{}", _MSC_VER);
#else
    return "unknown";
#endif
}

/// Стандарт C++, в котором собран бинарник ("C++20").
[[nodiscard]] constexpr std::string_view cpp_standard_string() noexcept {
#if defined(_MSVC_LANG)
    constexpr long kLang = _MSVC_LANG;
#else
    constexpr long kLang = __cplusplus;
#endif
    if constexpr (kLang >= 202302L) {
        return "C++23";
    } else if constexpr (kLang >= 202002L) {
        return "C++20";
    } else if constexpr (kLang >= 201703L) {
        return "C++17";
    } else {
        return "C++14 или ниже";
    }
}

}  // namespace minidb
