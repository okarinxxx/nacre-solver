#ifndef RADEN_VERSION_H
#define RADEN_VERSION_H

#include <string>

#include "raden/definition.h"

namespace raden {

namespace detail {

inline std::string DescribeCompiler() {
#if defined(_MSC_VER)
    return "MSVC " + std::to_string(_MSC_VER / 100) + "." + std::to_string(_MSC_VER % 100);
#elif defined(__clang__)
    return "Clang " + std::to_string(__clang_major__) + "." + std::to_string(__clang_minor__);
#elif defined(__GNUC__)
    return "GCC " + std::to_string(__GNUC__) + "." + std::to_string(__GNUC_MINOR__);
#else
    return "unknown compiler";
#endif
}

inline std::string DescribePlatform() {
#if defined(_WIN32)
    const std::string os = "Windows";
#elif defined(__linux__)
    const std::string os = "Linux";
#elif defined(__APPLE__)
    const std::string os = "macOS";
#else
    const std::string os = "unknown OS";
#endif

#if defined(_M_X64) || defined(__x86_64__)
    const std::string arch = "x64";
#elif defined(_M_ARM64) || defined(__aarch64__)
    const std::string arch = "arm64";
#elif defined(_M_IX86) || defined(__i386__)
    const std::string arch = "x86";
#else
    const std::string arch = "unknown arch";
#endif

    return os + " " + arch;
}

}  // namespace detail

/**
 * @brief 実行中のライブラリのビルドの構成 (Debug か Release か・コンパイラ・プラットフォーム) を 1 行で返す。
 * @return 例: "raden (Release, MSVC 19.44, Windows x64)"。
 * @note ソースの版は含まない。どのソースで得た結果かは、呼び出し側が記録するリビジョン (git のコミット) で特定する。
 */
inline std::string DescribeBuild() {
    return std::string("raden (") + (kIsDebug ? "Debug" : "Release") + ", " + detail::DescribeCompiler() + ", " +
           detail::DescribePlatform() + ")";
}

}  // namespace raden

#endif  // RADEN_VERSION_H
