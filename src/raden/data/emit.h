#ifndef RADEN_DATA_EMIT_H
#define RADEN_DATA_EMIT_H

#include <cstddef>
#include <functional>
#include <ranges>
#include <string>
#include <type_traits>
#include <vector>

#include "raden/data/schema.h"
#include "raden/util/id_remapper.h"
#include "raden/util/strong_id.h"

namespace raden::data {

/** @brief 辞書の全キーについて、採番順 (発行した順) に 1 行ずつ出力の行を作る。 */
template <class O, raden::util::StrongIdType K, std::invocable<const O&, K> F>
std::vector<std::remove_cvref_t<std::invoke_result_t<F, const O&, K>>> Emit(
    const raden::util::IdRemapper<O, K>& dict, F make) {
    std::vector<std::remove_cvref_t<std::invoke_result_t<F, const O&, K>>> rows;
    rows.reserve(dict.size());
    for (std::size_t i = 0; i < dict.size(); ++i) {
        const K key = K::FromIndex(i);
        rows.push_back(make(dict.ToOriginal(key), key));
    }
    return rows;
}

/**
 * @brief `order` の順に、0 起点の位置・元のキー・密なキーから 1 行ずつ出力の行を作る。
 * @throws raden::util::Exception `order` のキーが辞書に無い場合 (Release でも検査する)。
 */
template <std::ranges::input_range R, class O, raden::util::StrongIdType K,
          std::invocable<std::size_t, const O&, K> F>
    requires std::same_as<std::ranges::range_value_t<R>, K>
std::vector<std::remove_cvref_t<std::invoke_result_t<F, std::size_t, const O&, K>>> Emit(
    R&& order, const raden::util::IdRemapper<O, K>& dict, F make) {
    std::vector<std::remove_cvref_t<std::invoke_result_t<F, std::size_t, const O&, K>>> rows;
    if constexpr (std::ranges::sized_range<R>) {
        rows.reserve(std::ranges::size(order));
    }
    std::size_t position = 0;
    for (const K key : order) {
        rows.push_back(make(position, dict.ToOriginal(key), key));
        ++position;
    }
    return rows;
}

}  // namespace raden::data

#endif  // RADEN_DATA_EMIT_H
