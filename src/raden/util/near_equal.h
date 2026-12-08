#ifndef RADEN_UTIL_NEAR_EQUAL_H
#define RADEN_UTIL_NEAR_EQUAL_H

#include <algorithm>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <limits>
#include <optional>
#include <ranges>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>

#include "raden/util/exception.h"
#include "raden/util/strong_id.h"
#include "raden/util/traits.h"

namespace raden::util {

/** @brief 浮動小数型 T の近似比較の相対許容差。`max(1, |a|, |b|)` に掛けた値までの差を等しいとみなす。 */
template <std::floating_point T>
T NearEqualRelativeTolerance() noexcept {
    return std::sqrt(std::numeric_limits<T>::epsilon());
}

/**
 * @brief ユーザー定義型の近似比較のカスタマイズポイント。
 *
 * 組み込みの合成 (浮動小数・整数・enum・StrongId・`std::optional`・順序つきの範囲・`std::pair` / `std::tuple`) に
 * 載らない型 (`ToIndex()` を持つものを含む構造体等) は、型の hidden friend として
 * `friend bool CustomNearEqual(std::type_identity<T>, const T&, const T&)` を定義すると `NearEqual` の対象になり、
 * `NearComparable` を満たす。丸め誤差の入らない型は `a == b` を返す。`CustomNearEqual` の無い構造体は
 * `NearComparable` を満たさない。
 * @note 派生クラスは基底の `CustomNearEqual` を引き継がない。
 */
template <class T>
concept HasCustomNearEqual = requires(const T& a, const T& b) {
    { CustomNearEqual(std::type_identity<T>{}, a, b) } -> std::same_as<bool>;
};

/** @brief 丸め誤差の入らないスカラー。`ToIndex()` を持つ構造体は含まない (その比較は `CustomNearEqual` で与える)。 */
template <class T>
concept ExactScalar = std::integral<T> || std::is_enum_v<T> || StrongIdType<T>;

/** @brief `NearEqual` が比べられる型集合を表すトレイト。 */
template <class T, class = void>
struct NearComparableTrait : std::bool_constant<HasCustomNearEqual<T> || std::floating_point<T> || ExactScalar<T>> {};
template <class T>
struct NearComparableTrait<T, std::enable_if_t<std::ranges::sized_range<T> && !HasCustomNearEqual<T>>>
    : std::bool_constant<!HashedContainer<T> &&
                         NearComparableTrait<std::remove_cv_t<std::ranges::range_value_t<T>>>::value> {};
template <class T>
struct NearComparableTrait<std::optional<T>, void> : NearComparableTrait<T> {};
template <class T1, class T2>
struct NearComparableTrait<std::pair<T1, T2>, void>
    : std::bool_constant<NearComparableTrait<std::remove_cv_t<T1>>::value &&
                         NearComparableTrait<std::remove_cv_t<T2>>::value> {};
template <class... Ts>
struct NearComparableTrait<std::tuple<Ts...>, void>
    : std::bool_constant<(NearComparableTrait<std::remove_cvref_t<Ts>>::value && ...)> {};

template <class T>
concept NearComparable = NearComparableTrait<T>::value;

namespace detail {

template <std::floating_point T>
bool NearEqualFloating(const T a, const T b) {
    if (!std::isfinite(a) || !std::isfinite(b)) [[unlikely]] {
        throw Exception("非有限値 (NaN / ±Inf) は比較できません。lhs=" + std::to_string(a) +
                        " rhs=" + std::to_string(b));
    }
    const T diff = std::abs(a - b);
    const T scale = std::max({T(1), std::abs(a), std::abs(b)});
    return diff <= NearEqualRelativeTolerance<T>() * scale;
}

}  // namespace detail

/**
 * @brief 独立に計算した 2 つの値が丸め誤差を除いて等しいかを判定する。
 *
 * `CustomNearEqual` を持つ型はそれを最優先で用いる。範囲は長さと要素を順に、`std::optional` は
 * 値の有無と中身を、`std::pair` / `std::tuple` は要素を順に再帰して比べる。浮動小数は型ごとの相対許容差
 * `NearEqualRelativeTolerance<T>()` で、その他のスカラーは `operator==` で比べる。
 * @throws raden::util::Exception 比べた浮動小数に非有限値 (NaN / ±Inf) がある場合。
 * @note 等しさは推移的でない (許容差内の差が積み重なる) ため、同値類を作る用途 (ハッシュ・整列のキー) には使えない。
 */
template <NearComparable T>
bool NearEqual(const T& a, const T& b) {
    if constexpr (HasCustomNearEqual<T>) {
        return CustomNearEqual(std::type_identity<T>{}, a, b);
    } else if constexpr (std::ranges::sized_range<T>) {
        using Elem = std::remove_cv_t<std::ranges::range_value_t<T>>;
        if (std::ranges::size(a) != std::ranges::size(b)) return false;
        auto it = std::ranges::begin(b);
        for (const auto& elem : a) {
            if (!NearEqual<Elem>(elem, *it)) return false;
            ++it;
        }
        return true;
    } else if constexpr (IsOptionalV<T>) {
        return a.has_value() == b.has_value() && (!a.has_value() || NearEqual(*a, *b));
    } else if constexpr (IsPairV<T>) {
        return NearEqual<std::remove_cv_t<typename T::first_type>>(a.first, b.first) &&
               NearEqual<std::remove_cv_t<typename T::second_type>>(a.second, b.second);
    } else if constexpr (IsTupleV<T>) {
        return [&]<std::size_t... I>(std::index_sequence<I...>) {
            return (NearEqual<std::remove_cvref_t<std::tuple_element_t<I, T>>>(std::get<I>(a), std::get<I>(b)) && ...);
        }(std::make_index_sequence<std::tuple_size_v<T>>{});
    } else if constexpr (std::floating_point<T>) {
        return detail::NearEqualFloating(a, b);
    } else {
        return a == b;
    }
}

}  // namespace raden::util

#endif  // RADEN_UTIL_NEAR_EQUAL_H
