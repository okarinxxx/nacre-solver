#ifndef RADEN_DATA_RECORD_H
#define RADEN_DATA_RECORD_H

#include <array>
#include <boost/pfr.hpp>
#include <boost/pfr/core_name.hpp>
#include <concepts>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "raden/util/traits.h"

namespace raden::data {

namespace detail {

template <class V>
concept IntegerFieldValue = std::integral<V> && !std::same_as<V, bool> && !raden::util::CharacterType<V>;

}  // namespace detail

/**
 * @brief 欠損を持たない 1 値として読み書きできる型。
 *
 * `signed char` / `unsigned char` は 8 ビット整数として数値で読み書きする。
 */
template <class V>
concept ScalarFieldValue =
    std::same_as<V, std::remove_cv_t<V>> &&
    (detail::IntegerFieldValue<V> || std::same_as<V, bool> || std::floating_point<V> || std::same_as<V, std::string>);

/**
 * @brief 行を表す構造体のメンバとして読み書きできる型。
 *
 * 欠損 (CSV の空欄・DB の NULL) を受け付けるのは `std::optional` のメンバだけである。
 */
template <class V>
concept FieldValue =
    ScalarFieldValue<V> || (raden::util::IsOptional<V>::value && ScalarFieldValue<typename V::value_type>);

namespace detail {

template <class T, std::size_t... I>
consteval bool AllMembersAreFieldValues(std::index_sequence<I...>) {
    return (FieldValue<boost::pfr::tuple_element_t<I, T>> && ...);
}

}  // namespace detail

/**
 * @brief 1 行を表す構造体 (レコード) の型契約。
 *
 * メンバ名がそのまま CSV のヘッダ名・DB の列名・違反の報告のメンバ名として使われる。
 * @note 基底クラスを持つ型と、内部リンケージの型 (関数内・無名名前空間で定義した型) は、
 *       この concept の判定ではなくコンパイルエラーで拒否される。名前付きの名前空間
 *       (またはグローバル名前空間) で定義し、基底クラスを持たせないこと。
 */
template <class T>
concept Record = std::is_class_v<T> && std::is_aggregate_v<T> && (boost::pfr::tuple_size_v<T> > 0) &&
                 detail::AllMembersAreFieldValues<T>(std::make_index_sequence<boost::pfr::tuple_size_v<T>>{});

namespace detail {

template <Record T>
constexpr std::size_t kFieldCount = boost::pfr::tuple_size_v<T>;

template <Record T>
constexpr std::array<std::string_view, kFieldCount<T>> FieldNames() {
    return boost::pfr::names_as_array<T>();
}

template <Record T, class M>
std::size_t FieldIndexOf(M T::* member) {
    const T probe{};
    const void* const target = &(probe.*member);
    std::size_t index = 0;
    [&]<std::size_t... I>(std::index_sequence<I...>) {
        ((static_cast<const void*>(&boost::pfr::get<I>(probe)) == target ? (index = I, 0) : 0), ...);
    }(std::make_index_sequence<kFieldCount<T>>{});
    return index;
}

struct FieldFailure {
    std::size_t field;
    std::optional<std::string> text;
};

template <Record T>
struct DecodedRow {
    T record;
    std::optional<std::size_t> source_line;
    std::vector<FieldFailure> failures;
};

}  // namespace detail

}  // namespace raden::data

#endif  // RADEN_DATA_RECORD_H
