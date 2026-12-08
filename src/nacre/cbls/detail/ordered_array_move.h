#ifndef NACRE_CBLS_DETAIL_ORDERED_ARRAY_MOVE_H
#define NACRE_CBLS_DETAIL_ORDERED_ARRAY_MOVE_H

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/cbls/element.h"
#include "nacre/cbls/model.h"
#include "nacre/cbls/move_accept.h"
#include "nacre/cbls/order_relations.h"
#include "nacre/cbls/ordered_move.h"
#include "nacre/cbls/predicate.h"
#include "nacre/cbls/sequence_op.h"
#include "nacre/cbls/set.h"
#include "nacre/cbls/var.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/cbls/var_adapter.h"
#include "nacre/cbls/work_handle.h"
#include "nacre/util/exception.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/random.h"
#include "nacre/util/strong_id.h"

namespace nacre::cbls::detail {
template <class F>
concept OrderedArrayContext =
    nacre::util::StrongIdType<typename F::key_type> && SequenceContainer<typename F::container_type> &&
    requires(const F& array, const typename F::key_type key) {
        {
            array.vars
        } -> std::same_as<const nacre::util::IdVector<typename F::key_type, Var<typename F::container_type>>&>;
        { array.is_movable[key] } -> std::convertible_to<bool>;
        {
            (*array.entries)[key].ctx
        } -> std::same_as<const OrderedMoveContext<typename F::container_type::value_type>&>;
        {
            array.scratch
        } -> std::same_as<const WorkHandle<OrderRepairScratch<typename F::container_type::value_type>>&>;
    };

template <class C, class T>
concept PositionLookup = requires(const C& seq, const T elem) {
    { seq.size() } -> std::convertible_to<std::size_t>;
    { seq.contains(elem) } -> std::convertible_to<bool>;
    { seq.GetPosition(elem) } -> std::convertible_to<std::size_t>;
};

template <nacre::util::StrongIdType T, PositionLookup<T> C>
std::pair<std::size_t, std::size_t> FeasiblePositionRange(const C& seq, const OrderRelationsState<T>& state,
                                                          OrderedRepairScratch<T>& sc, const T x,
                                                          const std::size_t fixed_prefix_len,
                                                          const std::optional<T> ignored = std::nullopt) {
    std::size_t lo = fixed_prefix_len;
    std::size_t hi = seq.size();
    if (!state.is_dependency) return {lo, hi};

    const auto visit_nearest_present = [&](const nacre::util::IdVector<T, std::vector<T>>& deps,
                                           const auto& visit_present) {
        sc.mark.Clear();
        sc.stack.clear();
        sc.mark.Set(x);
        sc.stack.push_back(x);
        while (!sc.stack.empty()) {
            const T v = sc.stack.back();
            sc.stack.pop_back();
            for (const T& u : deps[v]) {
                if (sc.mark.Test(u)) continue;
                sc.mark.Set(u);
                if (seq.contains(u) && u != ignored) {
                    visit_present(seq.GetPosition(u));
                    continue;
                }
                sc.stack.push_back(u);
            }
        }
    };
    visit_nearest_present(state.preds, [&lo](const std::size_t pos) { lo = std::max(lo, pos + 1); });
    visit_nearest_present(state.posts, [&hi](const std::size_t pos) { hi = std::min(hi, pos); });
    return {lo, hi};
}

template <nacre::util::StrongIdType T, SequenceContainer C>
std::size_t SwapPlacement(nacre::util::RandomEngine& rng, const C& seq, const OrderRelationsState<T>& relations,
                          OrderedRepairScratch<T>& sc, const T x, const std::size_t fixed_prefix_len,
                          const std::size_t pos, const T erased) {
    const auto [lo, hi] = FeasiblePositionRange(seq, relations, sc, x, fixed_prefix_len, std::optional<T>(erased));
    if (lo <= pos && pos < hi) return pos;
    return rng.DrawInt<std::size_t>(lo > pos ? lo - 1 : lo, hi > pos ? hi - 1 : hi);
}

template <OrderedArrayContext ArrayCtx, class BoundOf>
std::optional<Var<Set<typename ArrayCtx::key_type>>> DrawableMemberKeys(Model& model, const ArrayCtx& array,
                                                                        BoundOf bound_of, const bool above) {
    using Key = typename ArrayCtx::key_type;
    const std::int64_t never = above ? std::numeric_limits<std::int64_t>::max() : std::int64_t{0};
    nacre::util::IdVector<Key, std::int64_t> bounds(array.vars.size(), never);
    bool any = false;
    for (const auto key : array.vars.GetKeys()) {
        if (!array.is_movable[key]) continue;
        const std::optional<std::size_t> bound = bound_of((*array.entries)[key]);
        if (!bound.has_value()) continue;
        if (!(*bound <= static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max()))) [[unlikely]] {
            throw nacre::util::Exception("抽選母集団の境界が std::int64_t で表せません。bound = " +
                                             std::to_string(*bound));
        }
        bounds[key] = static_cast<std::int64_t>(*bound);
        any = true;
    }
    if (!any) return std::nullopt;
    const auto sizes = ContainerSizes(model, array.vars);
    const auto k = model.Each<Key>();
    if (above) return FilterIndexedExpr(model, sizes[k] > ConstLeafOf(std::move(bounds)));
    return FilterIndexedExpr(model, sizes[k] < ConstLeafOf(std::move(bounds)));
}

template <nacre::util::StrongIdType Key, class PopulationRef>
std::optional<Key> DrawMemberKey(VarAccessor& var_accessor, nacre::util::RandomEngine& rng,
                                 const PopulationRef& population_ref) {
    const Set<Key>& keys = var_accessor.GetValue(population_ref);
    if (keys.empty()) return std::nullopt;
    return keys[rng.DrawInt<std::size_t>(0, keys.size() - 1)];
}

template <OrderedArrayContext ArrayCtx, class M>
void RegisterOrderedGroupReorder(Model& model, const ArrayCtx& array, const M& move) {
    using Key = typename ArrayCtx::key_type;
    using Container = typename ArrayCtx::container_type;
    using Traits = OrderedMoveTraits<M>;
    using Source = std::remove_cvref_t<decltype(move.source)>;
    static_assert(Source::kPeekCount == 0,
                  "列の配列へは、覗き見入力を持つ候補源 (ResourceAdjacent など) の操作を張れません。");
    if (!detail::ShouldRegisterMove(move.weight)) return;

    const std::size_t min_movable = Traits::MinMovable(move);
    constexpr bool kMembersAboveBound = true;
    const std::optional<Var<Set<Key>>> population = DrawableMemberKeys(
        model, array,
        [&move, min_movable](const auto& entry) -> std::optional<std::size_t> {
            move.source.Validate(entry.ctx);
            if (!CanReorder(entry.ctx, min_movable)) return std::nullopt;
            return entry.ctx.fixed_prefix_len + min_movable - 1;
        },
        kMembersAboveBound);
    if (!population.has_value()) return;

    const std::string label =
        std::string(kOrderedLabelPrefix<Container>) + std::string(Source::kLabelInfix) + std::string(Traits::kOpName);
    model.AddMove(detail::LibraryLabel(label), move.weight, Track(), ConcatPeek(Peek(*population), move.accept.peek),
                  Out(array.vars), Work(array.scratch),

                  [entries = array.entries, move, label](VarAccessor& var_accessor, nacre::util::RandomEngine& rng,
                                                         const auto& input_var_refs, const auto& output_var_refs,
                                                         const auto& work_refs) -> bool {
                      const std::optional<Key> key = DrawMemberKey<Key>(var_accessor, rng, std::get<0>(input_var_refs));
                      if (!key.has_value()) return false;
                      const auto& [seq_refs] = output_var_refs;
                      return Traits::Drive(move, var_accessor, rng, DropFront<1>(input_var_refs), seq_refs[*key],
                                           std::get<0>(work_refs), (*entries)[*key].ctx, label.c_str());
                  });
}
}  // namespace nacre::cbls::detail

#endif  // NACRE_CBLS_DETAIL_ORDERED_ARRAY_MOVE_H
