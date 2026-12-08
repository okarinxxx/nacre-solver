#ifndef NACRE_UTIL_FUNC_H
#define NACRE_UTIL_FUNC_H

#include <algorithm>
#include <concepts>
#include <ranges>
#include <sstream>
#include <string>
#include <vector>

#include "nacre/util/exception.h"
#include "nacre/util/stream_operators.h"

namespace nacre::util {

/**
 * @brief `bool` を `"true"` / `"false"` に変換する。
 */
inline std::string ToString(bool data) { return data ? "true" : "false"; }

/**
 * @brief 任意の型 `T` を、`nacre::PrintTo` で出力した文字列に変換する。
 */
template <StreamPrintable T>
std::string ToString(const T& data) {
    std::stringstream ss;
    nacre::PrintTo(ss, data);
    return ss.str();
}

namespace detail {

struct CanonicalElementLess {
    template <class T>
    bool operator()(const T& lhs, const T& rhs) const {
        if constexpr (std::totally_ordered<T>) {
            return lhs < rhs;
        } else {
            return std::lexicographical_compare(lhs.begin(), lhs.end(), rhs.begin(), rhs.end());
        }
    }
};

template <class C>
constexpr void ThrowIfContainsNaN(const C& values, const char* function_name) {
    if constexpr (std::floating_point<std::ranges::range_value_t<C>>) {
        for (const auto& v : values) {
            if (v != v) [[unlikely]] {
                throw nacre::util::Exception(std::string(function_name) + " の列に NaN が含まれています。");
            }
        }
    }
}

}  // namespace detail

/**
 * @brief 順序に意味を持たない列を正準化 (整列 + 重複除去) する。
 *
 * 同一の要素集合は列挙順・重複数によらず同一の列へ写る。
 * @tparam T `std::totally_ordered` を満たさない型は、内容に対して正準な順序で要素を列挙する範囲であること
 *   (ソート済み不変条件を持つ集合型等)。
 * @throws nacre::util::Exception 要素型が浮動小数点型で NaN を含む場合。
 * @complexity O(N log N × 要素比較) (N は要素数)。
 */
template <std::equality_comparable T>
std::vector<T> Canonicalize(std::vector<T> values) {
    detail::ThrowIfContainsNaN(values, "Canonicalize");
    std::sort(values.begin(), values.end(), detail::CanonicalElementLess{});
    values.erase(std::unique(values.begin(), values.end()), values.end());
    return values;
}

/**
 * @brief コンテナの要素をソートし重複を除去する。
 * @post container は昇順ソート済みかつ重複要素を含まない。
 * @throws nacre::util::Exception 要素型が浮動小数点型で NaN を含む場合。
 * @complexity O(N log N) (N は要素数)。
 */
template <class C>
    requires std::ranges::random_access_range<C> && std::ranges::sized_range<C> &&
             std::totally_ordered<std::ranges::range_value_t<C>> && requires(C& c) { c.erase(c.begin(), c.end()); }
constexpr void Unique(C& container) {
    detail::ThrowIfContainsNaN(container, "Unique");
    if (std::ranges::size(container) >= 2) {
        std::sort(container.begin(), container.end());
        container.erase(std::unique(container.begin(), container.end()), container.end());
    }
}

}  // namespace nacre::util

#endif  // NACRE_UTIL_FUNC_H
