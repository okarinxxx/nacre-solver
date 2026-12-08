#ifndef RADEN_UTIL_STREAM_OPERATORS_H
#define RADEN_UTIL_STREAM_OPERATORS_H

#include <array>
#include <chrono>
#include <cstddef>
#include <map>
#include <optional>
#include <ostream>
#include <set>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace raden {

// `os << element` は 2 段階の名前探索で定義の時点の宣言しか見ないので、全 `operator<<` を先に宣言する
template <typename CharT, typename Traits, class T>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const std::optional<T>& o);
template <typename CharT, typename Traits, class T1, class T2>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const std::pair<T1, T2>& v);
template <typename CharT, typename Traits, class T1, class T2, class... Rest>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os,
                                              const std::map<T1, T2, Rest...>& v);
template <typename CharT, typename Traits, class T, class... Rest>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const std::set<T, Rest...>& v);
template <typename CharT, typename Traits, class T1, class T2, class... Rest>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os,
                                              const std::unordered_map<T1, T2, Rest...>& v);
template <typename CharT, typename Traits, class T, class... Rest>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os,
                                              const std::unordered_set<T, Rest...>& v);
template <typename CharT, typename Traits, class T, class... Rest>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const std::vector<T, Rest...>& v);
template <typename CharT, typename Traits, class T, std::size_t N>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const std::array<T, N>& a);
template <typename CharT, typename Traits, typename... Args>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const std::tuple<Args...>& t);
template <typename CharT, typename Traits>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const std::chrono::days& t);
template <typename CharT, typename Traits>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const std::chrono::hours& t);
template <typename CharT, typename Traits>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const std::chrono::minutes& t);
template <typename CharT, typename Traits>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const std::chrono::seconds& t);

/**
 * @brief `std::optional` のストリーム出力。値なしの場合は `"(nullopt)"` を出力する。
 */
template <typename CharT, typename Traits, class T>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const std::optional<T>& o) {
    if (o.has_value()) {
        os << o.value();
    } else {
        os << "(nullopt)";
    }
    return os;
}

/**
 * @brief `std::pair` のストリーム出力。`"first:second"` 形式。
 */
template <typename CharT, typename Traits, class T1, class T2>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const std::pair<T1, T2>& v) {
    os << v.first << ":" << v.second;
    return os;
}

/**
 * @brief `std::map` のストリーム出力。`"[key:value]"` を要素ごとに出力する。
 * @complexity O(N) (N は要素数)。
 */
template <typename CharT, typename Traits, class T1, class T2, class... Rest>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os,
                                              const std::map<T1, T2, Rest...>& v) {
    for (const auto& [key, value] : v) {
        os << "[" << key << ":" << value << "]";
    }
    return os;
}

/**
 * @brief `std::set` のストリーム出力。`"[elem]"` を要素ごとに出力する。
 * @complexity O(N) (N は要素数)。
 */
template <typename CharT, typename Traits, class T, class... Rest>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const std::set<T, Rest...>& v) {
    for (const auto& i : v) {
        os << "[" << i << "]";
    }
    return os;
}

/**
 * @brief `std::unordered_map` のストリーム出力。`"[key:value]"` を要素ごとに出力する。
 * @complexity O(N) (N は要素数)。
 */
template <typename CharT, typename Traits, class T1, class T2, class... Rest>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os,
                                              const std::unordered_map<T1, T2, Rest...>& v) {
    for (const auto& [key, value] : v) {
        os << "[" << key << ":" << value << "]";
    }
    return os;
}

/**
 * @brief `std::unordered_set` のストリーム出力。`"[elem]"` を要素ごとに出力する。
 * @complexity O(N) (N は要素数)。
 */
template <typename CharT, typename Traits, class T, class... Rest>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os,
                                              const std::unordered_set<T, Rest...>& v) {
    for (const auto& i : v) {
        os << "[" << i << "]";
    }
    return os;
}

/**
 * @brief `std::vector` のストリーム出力。`"[elem]"` を要素ごとに出力する。
 * @complexity O(N) (N は要素数)。
 */
template <typename CharT, typename Traits, class T, class... Rest>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const std::vector<T, Rest...>& v) {
    for (const auto& i : v) {
        os << "[" << i << "]";
    }
    return os;
}

/**
 * @brief `std::array` のストリーム出力。`"[elem]"` を要素ごとに出力する。
 * @complexity O(N) (N は配列サイズ)。
 */
template <typename CharT, typename Traits, class T, std::size_t N>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const std::array<T, N>& a) {
    for (const auto& i : a) {
        os << "[" << i << "]";
    }
    return os;
}

/**
 * @brief `std::tuple` のストリーム出力。`"[a, b, c]"` 形式。空 tuple は `"[]"`。
 */
template <typename CharT, typename Traits, typename... Args>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const std::tuple<Args...>& t) {
    os << "[";
    if constexpr (sizeof...(Args) > 0) {
        std::apply(
            [&os](const auto& first, const auto&... rest) {
                os << first;
                ((os << ", " << rest), ...);
            },
            t);
    }
    os << "]";
    return os;
}

/**
 * @brief `std::chrono::days` のストリーム出力。`"Nd"` 形式。
 */
template <typename CharT, typename Traits>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const std::chrono::days& t) {
    os << t.count() << "d";
    return os;
}

/**
 * @brief `std::chrono::hours` のストリーム出力。`"Nh"` 形式。
 */
template <typename CharT, typename Traits>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const std::chrono::hours& t) {
    os << t.count() << "h";
    return os;
}

/**
 * @brief `std::chrono::minutes` のストリーム出力。`"Nm"` 形式。
 */
template <typename CharT, typename Traits>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const std::chrono::minutes& t) {
    os << t.count() << "m";
    return os;
}

/**
 * @brief `std::chrono::seconds` のストリーム出力。`"Ns"` 形式。
 */
template <typename CharT, typename Traits>
std::basic_ostream<CharT, Traits>& operator<<(std::basic_ostream<CharT, Traits>& os, const std::chrono::seconds& t) {
    os << t.count() << "s";
    return os;
}

namespace detail {

template <class T>
    struct StreamPrintableTrait : std::bool_constant < requires(std::ostream& os, const T& value) {
    os << value;
}>{};
template <class T>
struct StreamPrintableTrait<std::optional<T>> : StreamPrintableTrait<T> {};
template <class T1, class T2>
struct StreamPrintableTrait<std::pair<T1, T2>>
    : std::bool_constant<StreamPrintableTrait<T1>::value && StreamPrintableTrait<T2>::value> {};
template <class... Args>
struct StreamPrintableTrait<std::tuple<Args...>> : std::bool_constant<(StreamPrintableTrait<Args>::value && ...)> {};
template <class T, class... Rest>
struct StreamPrintableTrait<std::vector<T, Rest...>> : StreamPrintableTrait<T> {};
template <class T, std::size_t N>
struct StreamPrintableTrait<std::array<T, N>> : StreamPrintableTrait<T> {};
template <class T, class... Rest>
struct StreamPrintableTrait<std::set<T, Rest...>> : StreamPrintableTrait<T> {};
template <class T, class... Rest>
struct StreamPrintableTrait<std::unordered_set<T, Rest...>> : StreamPrintableTrait<T> {};
template <class K, class V, class... Rest>
struct StreamPrintableTrait<std::map<K, V, Rest...>>
    : std::bool_constant<StreamPrintableTrait<K>::value && StreamPrintableTrait<V>::value> {};
template <class K, class V, class... Rest>
struct StreamPrintableTrait<std::unordered_map<K, V, Rest...>>
    : std::bool_constant<StreamPrintableTrait<K>::value && StreamPrintableTrait<V>::value> {};

}  // namespace detail

/**
 * @brief 本ヘッダの `operator<<` 群と ADL でストリームへ出力できる型を表す concept。
 *
 * 呼び出し側の名前空間にある別の `operator<<` の宣言に隠されずに判定する。本ヘッダが扱う optional・pair・tuple・
 * コンテナは要素まで出力できるときだけ満たす。
 */
template <class T>
concept StreamPrintable = detail::StreamPrintableTrait<T>::value;

/**
 * @brief 値をストリームへ出力する。本ヘッダの `operator<<` 群を、呼び出し側の名前空間の宣言に隠されずに使う。
 */
template <StreamPrintable T>
std::ostream& PrintTo(std::ostream& os, const T& value) {
    return os << value;
}

}  // namespace raden

#endif  // RADEN_UTIL_STREAM_OPERATORS_H
