#ifndef RADEN_CBLS_CELL_REF_ARRAY_H
#define RADEN_CBLS_CELL_REF_ARRAY_H

#include <cstddef>
#include <type_traits>

#include "raden/cbls/var_array.h"
#include "raden/util/strong_id.h"

namespace raden::cbls {

struct CellTag {};
/** @brief セル (束縛キーの組の計算を持つ器) の添字の型。 */
using CellKey = raden::util::StrongId<CellTag>;

/**
 * @brief 位置ごとに値を出すヘルパーが、束縛で替わる容器を主入力に取ったときの戻り値。位置 t の値は
 * `cells[cell_of[t]]`。
 * @tparam R セルの出力の値型 (スカラー・容器、または要素の配列 `VarArray<Index, T>`)。
 */
template <raden::util::StrongIdType Position, class R>
struct CellRefArray {
    using key_type = Position;
    using value_type = R;

    VarArray<CellKey, R> cells;
    VarArray<Position, CellKey> cell_of;

    /**
     * @brief 位置を添字かキーで引き、位置が読むセルの出力の葉を返す。
     * @tparam X 添字 (`Each<Position>`)、位置のキー (`Position`)、またはキーの添字付きの式 (`pos_of[x]` など)。
     * @return 添字と式なら要素ごとの式の葉、位置のキーなら単一キーの葉。R が配列ならどちらも 1 軸残した仮置き。
     */
    template <class X>
    [[nodiscard]] auto operator[](const X& key) const {
        return cells[cell_of[key]];
    }

    [[nodiscard]] auto GetKeys() const noexcept { return cell_of.GetKeys(); }
    [[nodiscard]] std::size_t size() const noexcept { return cell_of.size(); }

    /** @brief 位置 t が今読んでいるセルの要素 (出力の変数、または要素の配列)。 */
    template <class ModelT>
    [[nodiscard]] const auto& CellAt(const ModelT& model, const Position t) const {
        return cells[model.GetValue(cell_of[t])];
    }

    /** @brief 位置 t の今の値 (位置が今読んでいるセルの出力の値)。 */
    template <class ModelT>
        requires(!detail::IsVarArrayV<R>)
    [[nodiscard]] const R& ValueAt(const ModelT& model, const Position t) const {
        return model.GetValue(CellAt(model, t));
    }
};

namespace detail {

template <class T>
inline constexpr bool IsCellRefArrayV = false;
template <raden::util::StrongIdType Position, class R>
inline constexpr bool IsCellRefArrayV<CellRefArray<Position, R>> = true;

}  // namespace detail

}  // namespace raden::cbls

#endif  // RADEN_CBLS_CELL_REF_ARRAY_H
