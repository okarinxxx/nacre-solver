#ifndef NACRE_CBLS_ROUTE_MOVE_H
#define NACRE_CBLS_ROUTE_MOVE_H

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "nacre/cbls/model.h"
#include "nacre/cbls/move_accept.h"
#include "nacre/cbls/move_spec.h"
#include "nacre/cbls/ordered_container.h"
#include "nacre/cbls/ordered_move.h"
#include "nacre/cbls/tuning.h"
#include "nacre/cbls/var.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/cbls/var_array.h"
#include "nacre/util/exception.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/random.h"
#include "nacre/util/strong_id.h"
#include "nacre/util/traits.h"

namespace nacre::cbls {

/** @brief 要素ごとの距離近傍表。行は距離昇順に並んだ近傍要素 (自分自身を除く)。 */
template <nacre::util::StrongIdType T>
using NearestNeighborTable = nacre::util::IdVector<T, std::vector<T>>;

/**
 * @brief 距離近傍表を作れる距離値型。
 * @note 辺の無い組は `std::optional` で表さず、どの辺の距離よりも大きな有限値で表す。
 */
template <class D>
concept NeighborDistance = std::totally_ordered<D> && !nacre::util::IsOptionalV<D>;

/**
 * @brief 距離行列から近傍表を構築する。
 * @post 各要素 A の行に、距離 d(A, B) が小さい順に min(neighbor_count, max_elem - 1) 件の相手を並べる
 *   (max_elem は行列の要素数)。要素 0 個の行列からは行 0 本の表を返す。
 * @note 返した表は複数の操作記述子や複数の決定変数の間で共有できる。
 * @note 非対称行列では行方向 d(A, B) で近さを測る (A の後続としてコストが小さい相手)。
 * @throws nacre::util::Exception 行列が既定構築した未発行の定数配列の場合、行列の発行元が model でない
 *         場合、または neighbor_count が 0 の場合。
 * @complexity O(max_elem² × (1 + log k)) (k = min(neighbor_count, max_elem - 1))。
 */
template <nacre::util::StrongIdType T, NeighborDistance D>
std::shared_ptr<const NearestNeighborTable<T>> MakeNearestNeighborTable(
    const Model& model, const ConstArray<T, ConstArray<T, D>>& dist_matrix, const std::size_t neighbor_count) {
    detail::CheckIssuer(detail::Issuer::Of(dist_matrix.GetModelId()), model.GetModelId(), "距離行列",
                        detail::IssuedKind::Array);
    if (neighbor_count == 0) [[unlikely]] {
        throw nacre::util::Exception("近傍数が 0 です。1 以上を指定してください。");
    }
    const std::size_t max_elem = dist_matrix.size();
    if (max_elem == 0) return std::make_shared<const NearestNeighborTable<T>>();

    const std::size_t width = std::min(neighbor_count, max_elem - 1);
    auto table = std::make_shared<NearestNeighborTable<T>>(max_elem);
    std::vector<T> candidates;
    candidates.reserve(max_elem - 1);
    for (const T from : dist_matrix.GetKeys()) {
        candidates.clear();
        for (const T to : dist_matrix.GetKeys()) {
            if (to != from) candidates.push_back(to);
        }
        std::partial_sort(candidates.begin(), candidates.begin() + static_cast<std::ptrdiff_t>(width), candidates.end(),
                          [&row = dist_matrix[from]](const T a, const T b) { return row[a] < row[b]; });
        (*table)[from].assign(candidates.begin(), candidates.begin() + static_cast<std::ptrdiff_t>(width));
    }
    return table;
}

namespace detail {

template <class T>
void ValidateNeighborTable(const NearestNeighborTable<T>& neighbors, const std::size_t max_elem) {
    if (neighbors.size() != max_elem) [[unlikely]] {
        throw nacre::util::Exception("近傍表の行数が要素のキー空間サイズと一致しません。近傍表 = " +
                                         std::to_string(neighbors.size()) + " キー空間 = " + std::to_string(max_elem));
    }
    for (const T from : neighbors.GetKeys()) {
        const auto& row = neighbors[from];
        if (row.empty() && !(max_elem < 2)) [[unlikely]] {
            throw nacre::util::Exception("近傍表に空行があります。要素 = " + from.ToString());
        }
        for (const T to : row) {
            if (!(to.ToIndex() < max_elem)) [[unlikely]] {
                throw nacre::util::Exception(
                    "近傍表の行がキー空間外の要素を指しています。要素 = " + from.ToString() +
                    " 相手 = " + to.ToString() + " キー空間 = " + std::to_string(max_elem));
            }
            if (to == from) [[unlikely]] {
                throw nacre::util::Exception("近傍表の行が自分自身を含んでいます。要素 = " + from.ToString());
            }
        }
    }
}

inline bool IsMovablePosition(const std::size_t pos, const std::size_t fixed_prefix_len,
                              const std::size_t size) noexcept {
    return pos >= fixed_prefix_len && pos < size;
}

template <class T, OrderedContainer Container>
bool DrawNearestPair(nacre::util::RandomEngine& rng, const Container& current,
                     const NearestNeighborTable<T>& neighbors, const std::size_t fixed_prefix_len, std::size_t& pos_a,
                     std::size_t& pos_b) {
    const std::size_t size = current.size();
    pos_a = rng.DrawInt<std::size_t>(fixed_prefix_len, size - 1);
    const std::vector<T>& row = neighbors[current[pos_a]];
    pos_b = current.GetPosition(row[rng.DrawInt<std::size_t>(0, row.size() - 1)]);
    if (IsMovablePosition(pos_b, fixed_prefix_len, size)) return true;

    std::size_t movable_count = 0;
    for (const T partner : row) {
        if (IsMovablePosition(current.GetPosition(partner), fixed_prefix_len, size)) ++movable_count;
    }
    if (movable_count == 0) return false;
    std::size_t rank = rng.DrawInt<std::size_t>(0, movable_count - 1);
    for (const T partner : row) {
        pos_b = current.GetPosition(partner);
        if (IsMovablePosition(pos_b, fixed_prefix_len, size) && rank-- == 0) break;
    }
    return true;
}

}  // namespace detail

/**
 * @brief 距離近傍の候補源。相手を近傍表から引く操作記述子が受ける。
 * @note 要素 A を可動域から一様に引き、A の近傍表の行のうち可動域に並ぶ相手から B を一様に引く。
 *   列の配列へ張ると、相手は A と同じメンバーに在籍する要素に絞られる。
 */
template <nacre::util::StrongIdType T>
struct NearestNeighborSource {
    static constexpr std::string_view kLabelInfix = "nearest_neighbor_";
    static constexpr std::size_t kPeekCount = 0;

    std::shared_ptr<const NearestNeighborTable<T>> table;

    /**
     * @brief 登録時に近傍表を検証する。
     * @throws nacre::util::Exception 行数がキー空間サイズと一致しない・行がキー空間外や自分自身を指す場合、
     *   またはキー空間サイズが 2 以上で空行がある場合。
     */
    void Validate(const detail::OrderedMoveContext<T>& ctx) const {
        detail::ValidateNeighborTable(*table, ctx.relations->size);
    }

    template <OrderedContainer Container>
    PeekSpec<> MakePeek(Model&, Var<Container>) const noexcept {
        return Peek();
    }

    /**
     * @brief 要素 A と、A の距離近傍のうち可動域に並ぶ相手 B の位置対を引く。
     * @return A の近傍が全て固定接頭辞にあるか並びに不在 (Sequence) の場合 false。
     * @complexity 最初の 1 件が可動域に並べば O(1)、外れた場合は O(k) (k は近傍表の行の長さ)。
     *   塊の列の記憶域では、要素の位置 1 件ごとに O(B + log(n / B)) が掛かる (n は並びの長さ、B は塊の大きさの上限)。
     *   想定規模は近傍表の行長 k = 1〜10² (典型 10)。
     */
    template <OrderedContainer Container, class InputRefs>
    bool Draw(nacre::util::RandomEngine& rng, const Container& current, const detail::OrderedMoveContext<T>& ctx,
              const InputRefs&, const VarAccessor&, std::size_t& pos1, std::size_t& pos2) const {
        return detail::DrawNearestPair(rng, current, *table, ctx.fixed_prefix_len, pos1, pos2);
    }
};

/**
 * @brief 構築済みの近傍表から距離近傍の候補源を作る。
 * @throws nacre::util::Exception table が nullptr の場合。
 */
template <nacre::util::StrongIdType T>
NearestNeighborSource<T> Nearest(std::shared_ptr<const NearestNeighborTable<T>> table) {
    if (!table) [[unlikely]] {
        throw nacre::util::Exception("近傍表が nullptr です。");
    }
    return {std::move(table)};
}

/**
 * @brief 距離行列から MakeNearestNeighborTable で近傍表を構築して距離近傍の候補源を作る。
 * @note 呼び出しごとに表を構築する。
 * @throws nacre::util::Exception 行列が既定構築した未発行の定数配列の場合、行列の発行元が model でない
 *         場合、または neighbor_count が 0 の場合。
 */
template <nacre::util::StrongIdType T, NeighborDistance D>
NearestNeighborSource<T> Nearest(const Model& model, const ConstArray<T, ConstArray<T, D>>& dist_matrix,
                                 const std::size_t neighbor_count) {
    return {MakeNearestNeighborTable(model, dist_matrix, neighbor_count)};
}

template <class T>
using StandardRouteOrderedMoveSpec =
    MoveSpec<OrderedRelocateMoveSpec<NearestNeighborSource<T>, AcceptSpec<detail::AcceptAll>>,
             OrderedTwoOptMoveSpec<NearestNeighborSource<T>, AcceptSpec<detail::AcceptAll>>,
             OrderedSwapMoveSpec<NearestNeighborSource<T>, AcceptSpec<detail::AcceptAll>>,
             OrderedOrOptMoveSpec<NearestNeighborSource<T>, AcceptSpec<detail::AcceptAll>>,
             OrderedRelocateMoveSpec<UniformPairSource, AcceptSpec<detail::AcceptAll>>,
             OrderedSwapMoveSpec<UniformPairSource, AcceptSpec<detail::AcceptAll>>,
             OrderedOrOptMoveSpec<UniformPairSource, AcceptSpec<detail::AcceptAll>>,
             OrderedTwoOptMoveSpec<UniformPairSource, AcceptSpec<detail::AcceptAll>>>;

/**
 * @brief 要素間に距離が定義される順序コンテナ (順列・列) に向けた標準ミックスを指定した合計重みで記述する。
 * @note 距離近傍選出の Relocate / TwoOpt / Swap / OrOpt (合計 0.60) と、一様選出の同じ 4 操作 (合計 0.40) を並べる。
 * @param weight 束へ配る合計重み。標準配分にこの値を乗じた重みが各操作へ渡る。
 * @throws nacre::util::Exception 行列が既定構築した未発行の定数配列の場合、行列の発行元が model でない
 *         場合、または neighbor_count が 0 の場合。
 */
template <nacre::util::StrongIdType T, NeighborDistance D>
StandardRouteOrderedMoveSpec<T> StandardRouteOrderedMoves(
    const Model& model, const ConstArray<T, ConstArray<T, D>>& dist_matrix,
    const std::size_t neighbor_count = kRouteNearestNeighborDefaultCount, const double weight = 1.0) {
    const NearestNeighborSource<T> neighbors = Nearest(MakeNearestNeighborTable(model, dist_matrix, neighbor_count));
    return Moves(OrderedRelocateMove(weight * kOrderedRouteNnRelocateWeight, neighbors),
                 OrderedTwoOptMove(weight * kOrderedRouteNnTwoOptWeight, neighbors),
                 OrderedSwapMove(weight * kOrderedRouteNnSwapWeight, neighbors),
                 OrderedOrOptMove(weight * kOrderedRouteNnOrOptWeight, neighbors),
                 OrderedRelocateMove(weight * kOrderedRouteRelocateWeight),
                 OrderedSwapMove(weight * kOrderedRouteSwapWeight), OrderedOrOptMove(weight * kOrderedRouteOrOptWeight),
                 OrderedTwoOptMove(weight * kOrderedRouteTwoOptWeight));
}

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_ROUTE_MOVE_H
