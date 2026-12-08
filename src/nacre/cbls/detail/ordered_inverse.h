#ifndef NACRE_CBLS_DETAIL_ORDERED_INVERSE_H
#define NACRE_CBLS_DETAIL_ORDERED_INVERSE_H

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/cbls/assignment_value.h"
#include "nacre/cbls/detail/container_write.h"
#include "nacre/cbls/detail/indexed_expr_binding.h"
#include "nacre/cbls/detail/keyed_value.h"
#include "nacre/cbls/detail/output_array.h"
#include "nacre/cbls/detail/selection_changes.h"
#include "nacre/cbls/diff.h"
#include "nacre/cbls/key_space.h"
#include "nacre/cbls/membership_op.h"
#include "nacre/cbls/model.h"
#include "nacre/cbls/node_def_manager.h"
#include "nacre/cbls/ordered_container.h"
#include "nacre/cbls/permutation.h"
#include "nacre/cbls/sequence.h"
#include "nacre/cbls/set.h"
#include "nacre/cbls/set_op.h"
#include "nacre/cbls/var.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/cbls/var_def_manager.h"
#include "nacre/cbls/var_expr.h"
#include "nacre/cbls/var_ref.h"
#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/traits.h"

namespace nacre::cbls {
namespace detail {
template <class X, class T>
concept AssignmentArgument = KeyedValueArgument<X, T> && AssignmentValue<KeyedValueTypeT<X>> &&
                             (!SetContainer<KeyedValueTypeT<X>> || kKeyedValueByReference<X>);

template <class X>
using AssignmentArgumentValueT = KeyedValueTypeT<X>;

template <class X>
using AssignmentArgumentKeyT = typename KeyedValueTraits<std::remove_cvref_t<X>>::key_type;

template <class X>
    requires kKeyedValueIsArray<X>
std::size_t AssignmentArgumentSize(const X& assignment) {
    return *KeyedValueSizeOf(assignment);
}

struct NoGroupWrite {
    template <class U, class Erased, class Inserted>
    void operator()(U, const Erased&, const Inserted&) const noexcept {}
};

template <nacre::util::StrongIdType T, AssignmentValue A, class TStorage = detail::OrderedStorage<T>>
struct OrderedInverseCore {
    using U = AssignmentGroup<A>;
    using Buckets = nacre::util::IdVector<U, std::vector<T>>;
    static constexpr std::size_t kCellOutputs = 1;
    static constexpr bool kReadsOrder = true;
    using work_types = std::tuple<std::vector<U>, Buckets, Buckets, std::vector<T>, std::vector<U>, std::vector<U>,
                                  std::vector<std::pair<std::size_t, T>>>;
    static constexpr std::size_t kTouchedGroupsWork = 0;
    static constexpr std::size_t kOrderTouchedWork = 1;
    static constexpr std::size_t kValueTouchedWork = 2;
    static constexpr std::size_t kOrderElemsWork = 3;
    static constexpr std::size_t kJoinedGroupsWork = 4;
    static constexpr std::size_t kLeftGroupsWork = 5;
    static constexpr std::size_t kPlacedWork = 6;

    KeySpace<T> elem_space;
    KeySpace<U> group_space;

    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& groups = std::get<0>(outs)[k];
        const Buckets buckets = Collect<true>(va, block);
        for (const U g : groups.GetKeys()) va.RebuildValue(groups[g], Sequence<T, TStorage>(elem_space, buckets[g]));
    }
    template <class BlockKey, class Outs, class Works, class Block, class OnWrite = NoGroupWrite>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block,
                const OnWrite& on_write = {}) const {
        auto& groups = std::get<0>(outs)[k];
        auto& touched = va.MutateValue(std::get<kTouchedGroupsWork>(works));
        auto& order_touched = va.MutateValue(std::get<kOrderTouchedWork>(works));
        auto& value_touched = va.MutateValue(std::get<kValueTouchedWork>(works));
        for (const U g : touched) {
            order_touched[g].clear();
            value_touched[g].clear();
        }
        touched.clear();
        if (order_touched.size() < group_space.size()) {
            order_touched = Buckets(group_space.size());
            value_touched = Buckets(group_space.size());
        }
        if (SelectionChanges::NeedsFullScanOf(va, block)) [[unlikely]] {
            Rewrite(va, groups, va.MutateValue(std::get<kPlacedWork>(works)), block);
            return;
        }
        const auto touch = [&](Buckets& bucket, const U g, const T e) {
            CheckGroup<nacre::kIsDebug>(g);
            if (order_touched[g].empty() && value_touched[g].empty()) touched.push_back(g);
            bucket[g].push_back(e);
        };
        const auto& order = block.keys;
        const auto& lookup = block.lookup;
        auto& joined = va.MutateValue(std::get<kJoinedGroupsWork>(works));
        auto& left = va.MutateValue(std::get<kLeftGroupsWork>(works));
        SelectionChanges::ForEachChangedOf(va, block, [&](const T e) {
            ForEachTransitionGroup(va, lookup, e, joined, left, [&](const U g) { touch(value_touched, g, e); });
        });
        order.ForEachMembershipChange([](T) {},
                                      [&](const T e) {
                                          if (order.contains(e)) return;
                                          ForEachPrevGroup(va, lookup, e, joined, left,
                                                           [&](const U g) { touch(value_touched, g, e); });
                                      });
        if (order.OrderTouched()) {
            auto& order_elems = va.MutateValue(std::get<kOrderElemsWork>(works));
            order_elems.clear();
            order.CollectOrderTouched(order_elems);
            for (const T e : order_elems) {
                const auto& now = lookup.template Read<0>(va, e);
                for (const U g : GroupsOf(now)) touch(order_touched, g, e);
            }
        }
        auto& placed = va.MutateValue(std::get<kPlacedWork>(works));
        for (const U g : touched) {
            const auto is_member = [&](const T e) { return InGroup(lookup.template Read<0>(va, e), g); };
            if constexpr (std::is_same_v<OnWrite, NoGroupWrite>) {
                ReconcileOrderedSubsequence(va, order, groups[g], order_touched[g], value_touched[g], is_member,
                                            placed);
            } else {
                ReconcileOrderedSubsequence(
                    va, order, groups[g], order_touched[g], value_touched[g], is_member, placed,
                    [&](const auto& erased, const auto& inserted) { on_write(g, erased, inserted); });
            }
        }
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Replace(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Rewrite(va, std::get<0>(outs)[k], va.MutateValue(std::get<kPlacedWork>(works)), block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Build(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Rewrite(va, std::get<0>(outs)[k], va.MutateValue(std::get<kPlacedWork>(works)), block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Clear(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block&) const {
        auto& groups = std::get<0>(outs)[k];
        auto& placed = va.MutateValue(std::get<kPlacedWork>(works));
        for (const U g : groups.GetKeys()) {
            if (!va.GetValue(groups[g]).empty())
                WriteSequenceTo(va, groups[g], 0, [](std::size_t) { return T{}; }, placed);
        }
    }
    template <class BlockKey, class Outs, class Works>
    void Reset(VarAccessor& va, const BlockKey k, Outs& outs, const Works&) const {
        auto& groups = std::get<0>(outs)[k];
        for (const U g : groups.GetKeys())
            va.RebuildValue(groups[g], Sequence<T, TStorage>(elem_space, std::vector<T>{}));
    }

   private:
    template <bool kCheck>
    void CheckGroup([[maybe_unused]] const U g) const {
        if constexpr (kCheck) {
            if (!group_space.contains(g)) [[unlikely]] {
                throw nacre::util::Exception("割当グループ ID が範囲外です。group = " +
                                                 nacre::util::ToString(g));
            }
        }
    }
    template <class Value>
    static bool InGroup(const Value& value, const U g) {
        if constexpr (SetContainer<std::remove_cvref_t<Value>>) {
            return value.contains(g);
        } else {
            return value == g;
        }
    }
    template <bool kCheck, class Block>
    Buckets Collect(const VarAccessor& va, const Block& block) const {
        Buckets buckets(group_space.size());
        for (const T e : block.keys) {
            const auto& now = block.lookup.template Read<0>(va, e);
            for (const U g : GroupsOf(now)) {
                CheckGroup<kCheck>(g);
                buckets[g].push_back(e);
            }
        }
        return buckets;
    }
    template <class Groups, class Block>
    void Rewrite(VarAccessor& va, Groups& groups, std::vector<std::pair<std::size_t, T>>& placed,
                 const Block& block) const {
        const Buckets buckets = Collect<nacre::kIsDebug>(va, block);
        for (const U g : groups.GetKeys()) {
            const std::vector<T>& target = buckets[g];
            WriteSequenceTo(va, groups[g], target.size(), [&target](const std::size_t i) { return target[i]; }, placed);
        }
    }
    template <class Lookup, class Fn>
    static void ForEachTransitionGroup(const VarAccessor& va, const Lookup& lookup, const T e, std::vector<U>& joined,
                                       std::vector<U>& left, Fn&& fn) {
        if constexpr (SetContainer<A>) {
            CollectNetMembershipChanges(lookup.template Read<0>(va, e), joined, left);
            for (const U g : joined) fn(g);
            for (const U g : left) fn(g);
        } else {
            const A now = lookup.template Read<0>(va, e);
            const A prev = lookup.template ReadPrev<0>(va, e);
            if (now == prev) return;
            for (const U g : GroupsOf(prev)) fn(g);
            for (const U g : GroupsOf(now)) fn(g);
        }
    }
    template <class Lookup, class Fn>
    static void ForEachPrevGroup(const VarAccessor& va, const Lookup& lookup, const T e, std::vector<U>& joined,
                                 std::vector<U>& left, Fn&& fn) {
        if constexpr (SetContainer<A>) {
            const auto& now = lookup.template Read<0>(va, e);
            CollectNetMembershipChanges(now, joined, left);
            for (const U g : now) {
                if (!std::binary_search(joined.begin(), joined.end(), g)) fn(g);
            }
            for (const U g : left) fn(g);
        } else {
            const A prev = lookup.template ReadPrev<0>(va, e);
            for (const U g : GroupsOf(prev)) fn(g);
        }
    }
};
}  // namespace detail
}  // namespace nacre::cbls

#endif  // NACRE_CBLS_DETAIL_ORDERED_INVERSE_H
