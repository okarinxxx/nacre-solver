#ifndef NACRE_CBLS_DETAIL_VALUE_CHECK_H
#define NACRE_CBLS_DETAIL_VALUE_CHECK_H

#include <cmath>
#include <concepts>
#include <cstddef>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>

#include "nacre/util/exception.h"
#include "nacre/util/strong_id.h"
#include "nacre/util/traits.h"

namespace nacre::cbls::detail {
template <class V>
concept KeyRange = std::ranges::sized_range<V> && nacre::util::StrongIdType<std::ranges::range_value_t<V>>;

template <class V>
concept FloatingRange = std::ranges::range<V> && std::floating_point<std::ranges::range_value_t<V>>;

template <class V>
consteval auto ValueKeyOf() {
    if constexpr (nacre::util::IsOptionalV<V>) {
        return ValueKeyOf<typename V::value_type>();
    } else if constexpr (nacre::util::StrongIdType<V>) {
        return std::type_identity<V>{};
    } else if constexpr (KeyRange<V>) {
        return std::type_identity<std::ranges::range_value_t<V>>{};
    } else {
        return std::type_identity<void>{};
    }
}

template <class V>
using ValueKeyT = typename decltype(ValueKeyOf<V>())::type;

struct CheckedValueKind {
    std::string_view name;

    static const CheckedValueKind Constant;
    static const CheckedValueKind DecisionInitial;
    static const CheckedValueKind VarWrite;
    static const CheckedValueKind Literal;
};

inline constexpr CheckedValueKind CheckedValueKind::Constant{"定数"};
inline constexpr CheckedValueKind CheckedValueKind::DecisionInitial{"決定変数の初期値"};
inline constexpr CheckedValueKind CheckedValueKind::VarWrite{"変数に書き込む値"};
inline constexpr CheckedValueKind CheckedValueKind::Literal{"式のリテラル"};

inline std::string_view CheckedValueKindName(const CheckedValueKind kind) noexcept { return kind.name; }

template <class V, class KeyExtentOf>
void RequireValueKeySpace(const KeyExtentOf& key_extent_of) {
    using Key = ValueKeyT<V>;
    if constexpr (!std::is_void_v<Key>) static_cast<void>(key_extent_of(std::type_identity<Key>{}));
}

template <class V, class KeyExtentOf>
void CheckValue(const V& value, const KeyExtentOf& key_extent_of, const CheckedValueKind kind,
                const std::string_view where) {
    using Key = ValueKeyT<V>;
    const auto fail = [&](const std::string& what) {
        throw nacre::util::Exception(std::string(CheckedValueKindName(kind)) + what +
                                         (where.empty() ? std::string() : " 位置 = " + std::string(where)));
    };
    if constexpr (std::is_floating_point_v<V>) {
        if (!std::isfinite(value)) [[unlikely]]
            fail("の値が非有限値 (NaN / ±Inf) です。");
    } else if constexpr (nacre::util::IsOptionalV<V>) {
        RequireValueKeySpace<V>(key_extent_of);
        if (value.has_value()) CheckValue(*value, key_extent_of, kind, where);
    } else if constexpr (FloatingRange<V>) {
        for (const auto element : value) {
            if (!std::isfinite(element)) [[unlikely]]
                fail("の要素が非有限値 (NaN / ±Inf) です。");
        }
    } else if constexpr (!std::is_void_v<Key>) {
        const auto extent = key_extent_of(std::type_identity<Key>{});
        std::size_t size = 0;
        if constexpr (nacre::util::IsOptionalV<std::remove_cvref_t<decltype(extent)>>) {
            if (!extent.has_value()) return;
            size = *extent;
        } else {
            size = extent;
        }
        if constexpr (std::same_as<V, Key>) {
            if (value.ToIndex() >= size) [[unlikely]] {
                fail("のキーがキー空間の範囲外です。key = " + value.ToString());
            }
        } else {
            static_assert(std::ranges::range<V> && std::same_as<std::ranges::range_value_t<V>, Key>,
                          "ValueKeyOf がキーを含むとした値の型に、CheckValue の検査の分岐がありません。");
            for (const auto key : value) {
                if (key.ToIndex() >= size) [[unlikely]]
                    fail("のキーがキー空間の範囲外です。key = " + key.ToString());
            }
        }
    }
}
}  // namespace nacre::cbls::detail

#endif  // NACRE_CBLS_DETAIL_VALUE_CHECK_H
