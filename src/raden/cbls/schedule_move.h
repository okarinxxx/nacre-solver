#ifndef RADEN_CBLS_SCHEDULE_MOVE_H
#define RADEN_CBLS_SCHEDULE_MOVE_H

#include <cstddef>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

#include "raden/cbls/assignment_value.h"
#include "raden/cbls/detail/ordered_inverse.h"
#include "raden/cbls/mapping.h"
#include "raden/cbls/model.h"
#include "raden/cbls/move_accept.h"
#include "raden/cbls/move_spec.h"
#include "raden/cbls/ordered_container.h"
#include "raden/cbls/ordered_move.h"
#include "raden/cbls/sequence.h"
#include "raden/cbls/set.h"
#include "raden/cbls/tuning.h"
#include "raden/cbls/var.h"
#include "raden/cbls/var_accessor.h"
#include "raden/util/exception.h"
#include "raden/util/id_vector.h"
#include "raden/util/random.h"
#include "raden/util/strong_id.h"

namespace raden::cbls {

/**
 * @brief 同一リソース上で占有順が連続する 2 要素を位置対にする候補源。
 * @tparam Assignment 要素ごとのリソース割当。値が `std::optional<ResourceId>` の nullopt はどのチェーンにも
 *         載らず、`Set<ResourceId>` / `PartitionSet<ResourceId>` は複数リソースを同時に占有する。定数配列と式の
 *         値は `ResourceId` か `std::optional<ResourceId>` に限る (集合の値は変数配列でだけ受ける)。
 */
template <raden::util::StrongIdType T, class Assignment>
    requires detail::AssignmentArgument<Assignment, T>
struct ResourceAdjacentSource {
    static constexpr std::string_view kLabelInfix = "resource_adjacent_";
    static constexpr std::size_t kPeekCount = 1;
    using ResourceId = detail::AssignmentGroup<detail::AssignmentArgumentValueT<Assignment>>;

    Assignment assignment;

    /**
     * @brief 登録時に割当の要素数を検証する。
     * @throws raden::util::Exception 割当の要素数が順列の要素数と一致しない場合。
     */
    void Validate(const detail::OrderedMoveContext<T>& ctx) const {
        const std::size_t size = detail::AssignmentArgumentSize(assignment);
        if (size != ctx.relations->size) [[unlikely]] {
            throw raden::util::Exception("リソース割当の要素数が順列の要素数と一致しません。割当 = " +
                                             std::to_string(size) + " 順列 = " + std::to_string(ctx.relations->size));
        }
    }

    /**
     * @brief リソースごとの占有順チェーンを覗き見入力として宣言する。
     * @complexity 占有順チェーンの不変量登録が支配的で、共有済みなら O(リソース数)。
     */
    template <OrderedContainer Container>
    PeekSpec<raden::util::IdVector<ResourceId, Var<Sequence<T>>>> MakePeek(Model& model,
                                                                               const Var<Container> var) const {
        return Peek(detail::VarsOf(detail::LiftOrderedInverse<detail::DefaultSequence>(
            model, detail::AsKeyedCollection<T>(model, assignment), var)));
    }

    /**
     * @brief リソースを一様に引き、その占有順チェーン上で連続する 2 要素の順列位置対を引く。
     * @return チェーンの占有要素が 2 未満、または一方が固定接頭辞にある場合 false。
     * @complexity O(1)。塊の列の記憶域では要素の位置 2 件で O(B + log(n / B)) (n は並びの長さ、B は塊の大きさの上限)。
     */
    template <OrderedContainer Container, class InputRefs>
    bool Draw(raden::util::RandomEngine& rng, const Container& current, const detail::OrderedMoveContext<T>& ctx,
              const InputRefs& input_refs, const VarAccessor& var_accessor, std::size_t& pos1,
              std::size_t& pos2) const {
        const auto& chain_refs = std::get<0>(input_refs);
        const auto resource = ResourceId::FromIndex(rng.DrawInt<std::size_t>(0, chain_refs.size() - 1));
        const Sequence<T>& chain = var_accessor.GetValue(chain_refs[resource]);
        if (chain.size() < 2) return false;

        const std::size_t slot = rng.DrawInt<std::size_t>(0, chain.size() - 2);
        pos1 = current.GetPosition(chain[slot]);
        pos2 = current.GetPosition(chain[slot + 1]);
        return pos1 >= ctx.fixed_prefix_len && pos2 >= ctx.fixed_prefix_len;
    }
};

/**
 * @brief 同一リソース隣接の候補源を作る。`OrderedSwapMove(weight, ResourceAdjacent(assignment))` の形で渡す。
 * @param assignment 割当が決定変数や式なら、チェーンは割当の変化に追随する。
 */
template <class Assignment>
    requires requires { typename detail::AssignmentArgumentKeyT<Assignment>; }
ResourceAdjacentSource<detail::AssignmentArgumentKeyT<Assignment>, Assignment> ResourceAdjacent(
    const Assignment& assignment) {
    return {assignment};
}

template <class T, class Assignment>
using StandardScheduleOrderedMoveSpec =
    MoveSpec<OrderedSwapMoveSpec<ResourceAdjacentSource<T, Assignment>, AcceptSpec<detail::AcceptAll>>,
             OrderedRelocateMoveSpec<UniformPairSource, AcceptSpec<detail::AcceptAll>>,
             OrderedSwapMoveSpec<UniformPairSource, AcceptSpec<detail::AcceptAll>>,
             OrderedOrOptMoveSpec<UniformPairSource, AcceptSpec<detail::AcceptAll>>>;

/**
 * @brief リソースを占有する要素の順列に向けた標準ミックスを指定した合計重みで記述する。
 * @param weight 束へ配る合計重み。同一リソース隣接交換 0.50・Relocate 0.26・Swap 0.15・OrOpt 0.09 の配分にこの値を
 *        乗じた重みが各操作へ渡る。
 */
template <class Assignment>
    requires requires { typename detail::AssignmentArgumentKeyT<Assignment>; }
StandardScheduleOrderedMoveSpec<detail::AssignmentArgumentKeyT<Assignment>, Assignment> StandardScheduleOrderedMoves(
    const Assignment& assignment, const double weight = 1.0) {
    return Moves(OrderedSwapMove(weight * kOrderedScheduleAdjacentWeight, ResourceAdjacent(assignment)),
                 OrderedRelocateMove(weight * kOrderedScheduleRelocateWeight),
                 OrderedSwapMove(weight * kOrderedScheduleSwapWeight),
                 OrderedOrOptMove(weight * kOrderedScheduleOrOptWeight));
}

}  // namespace raden::cbls

#endif  // RADEN_CBLS_SCHEDULE_MOVE_H
