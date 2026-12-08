#ifndef RADEN_UTIL_HASH_H
#define RADEN_UTIL_HASH_H

#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <ranges>
#include <tuple>
#include <type_traits>
#include <utility>

#include "raden/util/traits.h"

namespace raden::util {

/** @brief 64 ビット値のビットを拡散する。 */
constexpr std::uint64_t Mix64(std::uint64_t x) noexcept {
    x += 0x9e3779b97f4a7c15ULL;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

/**
 * @brief 整数型の値を `uint64_t` に変換する。
 *
 * `bool` は 0 / 1。signed 型は `int64_t` へ符号拡張し、unsigned 型は値のまま広げる。符号の種別ごとに幅を跨いで値で
 * 単射になる (`int{-1}` と `int64_t{-1}` は同じ語、`int8_t{-1}` と `int{255}` は別の語)。
 */
template <std::integral T>
constexpr std::uint64_t ToU64(T v) noexcept {
    using Raw = std::remove_cvref_t<T>;
    if constexpr (std::same_as<Raw, bool>) {
        return v ? std::uint64_t{1} : std::uint64_t{0};
    } else if constexpr (std::is_signed_v<Raw>) {
        return static_cast<std::uint64_t>(static_cast<std::int64_t>(v));
    } else {
        return static_cast<std::uint64_t>(v);
    }
}

/** @brief 任意個の整数値から順序を反映したハッシュ値を生成する。 */
constexpr std::uint64_t HashUInt64(std::integral auto... xs) noexcept {
    std::uint64_t h = 0x243f6a8885a308d3ULL;
    ((h = Mix64(h ^ Mix64(ToU64(xs)))), ...);
    return h;
}

/**
 * @brief ユーザー定義型の内容ハッシュのカスタマイズポイント。
 *
 * 決定的ハッシュの組み込み経路 (整数・浮動小数・`ToIndex()`・範囲・`std::pair` / `std::tuple`・`std::optional`)
 * に載らない型 (構造体等) は、本テンプレートを特殊化して `static std::uint64_t Hash(const T&) noexcept` を
 * 定義すると `HashableValue` / `ContentHash` の対象になり、`DeterministicHashable` を満たす。
 */
template <class T>
struct ContentHashTrait {};

template <class T>
concept HasContentHashTrait = requires(const T& v) {
    { ContentHashTrait<T>::Hash(v) } noexcept -> std::same_as<std::uint64_t>;
};

template <class T>
concept HasToIndex = requires(const T& v) { v.ToIndex(); };

/**
 * @brief `HashableValue` がハッシュ化できる型集合を表すトレイト。
 * @note 浮動小数点の "決定性" は IEEE `==` 準拠の正規化 (符号付きゼロ統一と NaN canonical 化) を含む。
 *       ただし許容差ベースの近似等価 (例: `1.0` と `1.0 + 1e-15`) は考慮しない。
 */
template <class T>
struct DeterministicHashableTrait
    : std::bool_constant<std::integral<T> || std::floating_point<T> || HasToIndex<T> || HasContentHashTrait<T>> {};
template <class T>
struct DeterministicHashableTrait<std::optional<T>>
    : std::disjunction<std::bool_constant<HasContentHashTrait<std::optional<T>>>, DeterministicHashableTrait<T>> {};

template <class T>
concept DeterministicHashable = DeterministicHashableTrait<T>::value;

template <class T>
struct ContentHashableTrait;

namespace detail {

template <class T, class = void>
struct ContentHashableStructural : std::bool_constant<DeterministicHashableTrait<T>::value> {};
template <class T>
struct ContentHashableStructural<T, std::enable_if_t<std::ranges::sized_range<T>>>
    : ContentHashableTrait<std::ranges::range_value_t<T>> {};
template <class T>
struct ContentHashableStructural<std::optional<T>, void> : ContentHashableTrait<T> {};
template <class T1, class T2>
struct ContentHashableStructural<std::pair<T1, T2>, void>
    : std::bool_constant<ContentHashableTrait<T1>::value && ContentHashableTrait<T2>::value> {};
template <class... Ts>
struct ContentHashableStructural<std::tuple<Ts...>, void>
    : std::bool_constant<(ContentHashableTrait<std::remove_cvref_t<Ts>>::value && ...)> {};

}  // namespace detail

/**
 * @brief `ContentHash` が内容から決定的にハッシュ化できる型集合を表すトレイト。`ContentHashTrait` を特殊化した型は
 *        要素型に依らず許容する。
 */
template <class T>
struct ContentHashableTrait
    : std::disjunction<std::bool_constant<HasContentHashTrait<T>>, detail::ContentHashableStructural<T>> {};

template <class T>
concept ContentHashable = ContentHashableTrait<T>::value;

/**
 * @brief 値をハッシュ入力の `uint64_t` に変換する。`ContentHashTrait` を特殊化した型はその `Hash` を最優先で用いる。
 * @post `std::optional` の場合、値の有無をハッシュ入力のタグで区別する (nullopt と値ありで異なるタグを用いる)。
 * @post 浮動小数点は IEEE `==` が等しい値 (`-0.0` と `+0.0`) を同一ハッシュへ写す。NaN は payload に依らず
 *       canonical quiet NaN と同じハッシュになる。
 * @note 許容差ベースの近似等価 (例: `1.0` と `1.0 + 1e-15`) は考慮しない。
 */
template <class T>
    requires DeterministicHashable<T>
constexpr std::uint64_t HashableValue(const T& v) noexcept {
    if constexpr (HasContentHashTrait<T>) {
        return ContentHashTrait<T>::Hash(v);
    } else if constexpr (std::integral<T>) {
        return ToU64(v);
    } else if constexpr (std::floating_point<T>) {
        double d = static_cast<double>(v);
        if (d == 0.0) d = 0.0;
        if (d != d) d = std::numeric_limits<double>::quiet_NaN();
        return std::bit_cast<std::uint64_t>(d);
    } else if constexpr (requires { v.ToIndex(); }) {
        return static_cast<std::uint64_t>(v.ToIndex());
    } else {
        static_assert(IsOptionalV<T>);
        return v.has_value() ? HashUInt64(std::uint64_t{1}, HashableValue(*v))
                             : HashUInt64(std::uint64_t{0}, std::uint64_t{0});
    }
}

/** @brief 2 つのハッシュ値を結合する。 */
constexpr std::uint64_t CombineHash(std::uint64_t seed, std::uint64_t value) noexcept {
    return Mix64(seed ^ Mix64(value));
}

/**
 * @brief 内容ハッシュの値。
 * @note 冪等性キーの params には渡せない (コンパイルエラー)。キーには内容そのものを渡す。
 */
struct ContentDigest {
    std::uint64_t value;

    constexpr operator std::uint64_t() const noexcept { return value; }
};

namespace detail {

template <ContentHashable T>
constexpr std::uint64_t ContentHashWord(const T& v) noexcept {
    if constexpr (HasContentHashTrait<T>) {
        return HashableValue(v);
    } else if constexpr (HashedContainer<T>) {
        std::uint64_t sum = 0;
        for (const auto& elem : v) {
            sum += Mix64(ContentHashWord(elem));
        }
        return CombineHash(HashableValue(std::ranges::size(v)), sum);
    } else if constexpr (std::ranges::sized_range<T>) {
        std::uint64_t h = HashableValue(std::ranges::size(v));
        for (const auto& elem : v) {
            h = CombineHash(h, ContentHashWord(elem));
        }
        return h;
    } else if constexpr (IsOptionalV<T>) {
        return v.has_value() ? HashUInt64(std::uint64_t{1}, ContentHashWord(*v))
                             : HashUInt64(std::uint64_t{0}, std::uint64_t{0});
    } else if constexpr (IsPairV<T>) {
        return CombineHash(ContentHashWord(v.first), ContentHashWord(v.second));
    } else if constexpr (IsTupleV<T>) {
        return std::apply(
            [](const auto&... elem) {
                std::uint64_t h = HashableValue(sizeof...(elem));
                ((h = CombineHash(h, ContentHashWord(elem))), ...);
                return h;
            },
            v);
    } else {
        return HashableValue(v);
    }
}

}  // namespace detail

/**
 * @brief 値の内容から決定的なハッシュを返す。
 *
 * 同一内容は常に同一値へ、内容の異なる値は (衝突確率を除いて) 異なる値へ写る。範囲は要素の順序も内容の一部として
 * 反映する。非順序の連想コンテナ (`HashedContainer`) は走査順に依らず、`==` が等しい値を同じ値へ写す。
 * `ContentHashTrait` を特殊化した型はその `Hash` を最優先で用いる。
 *
 * @complexity 全要素数に対して線形。
 * @note 範囲の添字 (`IdVector` のキーを含む) は畳み込まない。連想コンテナのキーは要素の一部として畳み込む。
 * @note 64 ビットのハッシュであり衝突は起こりうる。同一性の判定に用いる側はハッシュ一致後に内容を厳密比較すること。
 */
template <ContentHashable T>
constexpr ContentDigest ContentHash(const T& v) noexcept {
    return ContentDigest{detail::ContentHashWord(v)};
}

}  // namespace raden::util

#endif  // RADEN_UTIL_HASH_H
