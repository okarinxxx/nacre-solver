#ifndef RADEN_CBLS_RECURRENCE_H
#define RADEN_CBLS_RECURRENCE_H

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "raden/cbls/assignment_value.h"
#include "raden/cbls/detail/container_lift.h"
#include "raden/cbls/detail/indexed_expr_binding.h"
#include "raden/cbls/detail/keyed_value.h"
#include "raden/cbls/detail/ordered_inverse.h"
#include "raden/cbls/detail/selection_changes.h"
#include "raden/cbls/diff.h"
#include "raden/cbls/dynamic_graph.h"
#include "raden/cbls/mapping.h"
#include "raden/cbls/membership_op.h"
#include "raden/cbls/model.h"
#include "raden/cbls/ordered_container.h"
#include "raden/cbls/ordered_op.h"
#include "raden/cbls/permutation.h"
#include "raden/cbls/select.h"
#include "raden/cbls/sequence.h"
#include "raden/cbls/set.h"
#include "raden/cbls/var.h"
#include "raden/cbls/var_accessor.h"
#include "raden/cbls/var_array.h"
#include "raden/cbls/var_expr.h"
#include "raden/cbls/var_ref.h"
#include "raden/definition.h"
#include "raden/util/epoch_flag_set.h"
#include "raden/util/exception.h"
#include "raden/util/func.h"
#include "raden/util/id_vector.h"
#include "raden/util/near_equal.h"
#include "raden/util/strong_id.h"
#include "raden/util/variant_visitor.h"

namespace raden::cbls {

/**
 * @brief compute 関数へ渡す隣接要素 (Scheduling では親 / 子、Recurrence では直前 / 直後) のキーとその Result の組。
 * @note compute 呼び出し中のみ有効。
 */
template <raden::util::StrongIdType Key, class Result>
struct RecurrenceNeighbor {
    Key key;
    const Result& result;
};

namespace detail {

template <class Result, class Key, class Stored>
RecurrenceNeighbor<Key, Result> MakeRecurrenceNeighbor(const Key key,
                                                       const Stored& stored) noexcept(!raden::kIsDebug) {
    if constexpr (std::same_as<Stored, Result>) {
        return {key, stored};
    } else {
        if constexpr (raden::kIsDebug) {
            if (!stored.has_value()) [[unlikely]] {
                throw raden::util::Exception("隣接要素の Result が nullopt です (隣接要素が不在)。key = " +
                                                 raden::util::ToString(key));
            }
        }
        return {key, *stored};
    }
}

}  // namespace detail

/**
 * @brief compute 関数へ渡す隣接要素の列。
 * @tparam Stored Result 変数の格納型。タスク順序が Permutation なら Result、Sequence なら std::optional<Result>。
 * @note compute 呼び出し中のみ有効。
 */
template <raden::util::StrongIdType Key, class Result, class Stored = Result>
class RecurrenceNeighborRange {
   public:
    class Iterator {
       public:
        using iterator_concept = std::forward_iterator_tag;
        using value_type = RecurrenceNeighbor<Key, Result>;
        using difference_type = std::ptrdiff_t;

        Iterator() = default;

        Iterator(const RecurrenceNeighborRange& range, const Key* key) noexcept : range_(&range), key_(key) {}

        /**
         * @brief 指す隣接要素のキーとその Result の組を返す。
         * @return Result は変数の格納領域を参照する。
         * @throws raden::util::Exception Debug ビルドで、隣接要素の Result が nullopt の場合 (内部の不整合)。
         */
        value_type operator*() const noexcept(!raden::kIsDebug) {
            return detail::MakeRecurrenceNeighbor<Result>(*key_,
                                                          range_->var_accessor_.GetValue(range_->result_refs_[*key_]));
        }

        Iterator& operator++() noexcept {
            ++key_;
            return *this;
        }

        Iterator operator++(int) noexcept {
            const Iterator before = *this;
            ++key_;
            return before;
        }

        bool operator==(const Iterator& other) const noexcept { return key_ == other.key_; }

       private:
        const RecurrenceNeighborRange* range_ = nullptr;
        const Key* key_ = nullptr;
    };

    RecurrenceNeighborRange(const std::span<const Key> keys, const VarAccessor& var_accessor,
                            const detail::VarRefArray<Key, VarWriteRef<Stored>>& result_refs) noexcept
        : keys_(keys), var_accessor_(var_accessor), result_refs_(result_refs) {}

    RecurrenceNeighborRange(const RecurrenceNeighborRange&) = delete;
    RecurrenceNeighborRange& operator=(const RecurrenceNeighborRange&) = delete;

    Iterator begin() const noexcept { return Iterator(*this, keys_.data()); }

    Iterator end() const noexcept { return Iterator(*this, keys_.data() + keys_.size()); }

    std::size_t size() const noexcept { return keys_.size(); }

    bool empty() const noexcept { return keys_.empty(); }

   private:
    std::span<const Key> keys_;
    const VarAccessor& var_accessor_;
    const detail::VarRefArray<Key, VarWriteRef<Stored>>& result_refs_;
};

/**
 * @brief 漸化式の compute へ渡す要素ごとの追加入力の束。
 *
 * ユーザーは RecurrenceInputs() で生成する。各要素は、要素をキーとする添字付きの式 (素の葉 `dur[t]` / `c[t]`、
 * `start[t] + duration[t]` や `dur[mode[t]]` のような要素ごとの式)、または全要素へ同じ値を配る単一の形 (変数
 * `Var<U>`、定数 `Const<U>`、生の値、スカラーの式) で、混在できる。compute にはいずれも同じ位置引数で値が渡る。
 */
template <class... Vs>
struct RecurrenceInputsSpec {
    std::tuple<Vs...> inputs_;
};

/**
 * @brief RecurrenceInputsSpec を生成するファクトリ関数。
 * @param inputs 1 つも渡さなければ追加入力なしを表す。
 */
template <class... Vs>
RecurrenceInputsSpec<std::decay_t<Vs>...> RecurrenceInputs(const Vs&... inputs) noexcept(
    (std::is_nothrow_constructible_v<std::decay_t<Vs>, const Vs&> && ...)) {
    return {std::tuple<std::decay_t<Vs>...>(inputs...)};
}

/**
 * @brief 順序のキー (タスク ID など) の型。
 */
template <detail::OrderedContainerArgument Order>
using OrderKeyT = typename detail::ContainerKeyPolicyT<Order>::key_type;

/**
 * @brief 順序のコンテナ (Permutation / Sequence) に対する、結果の変数の格納型。
 * @tparam Master 順序のコンテナの型 (`Permutation<Key>` / `Sequence<Key>`)。
 */
template <class Master, class Result>
using RecurrenceStored = std::conditional_t<SequenceContainer<Master>, std::optional<Result>, Result>;

/**
 * @brief 順序の引数の型 Order に対する、結果の変数の格納型。
 *
 * ForwardRecurrence・BackwardRecurrence・ForwardScheduling・BackwardScheduling が返す結果の変数の要素型。
 */
template <detail::OrderedContainerArgument Order, class Result>
using RecurrenceStoredOf = RecurrenceStored<detail::ContainerOfArgT<Order>, Result>;

/**
 * @brief 漸化式と日程の計算の結果の型の要件。
 *
 * 構造体は hidden friend の `CustomNearEqual` を定義して NearComparable を満たす。
 */
template <class Result>
concept RecurrenceResult = std::default_initializable<Result> && std::copyable<Result> &&
                           std::equality_comparable<Result> && raden::util::NearComparable<Result>;

/**
 * @brief ForwardRecurrence・BackwardRecurrence の compute の要件。
 *
 * 第 2 引数は Forward では順序で直前の、Backward では直後の要素とその Result の組で、順序の端では nullopt。
 * Us は追加入力の値型を RecurrenceInputs に渡した順に並べたもの。
 */
template <class Fn, class Result, class Key, class... Us>
concept RecurrenceCompute =
    std::is_invocable_r_v<Result, const Fn&, Key, std::optional<RecurrenceNeighbor<Key, Result>>, const Us&...>;

/**
 * @brief ForwardScheduling・BackwardScheduling の compute の要件。
 *
 * Stored は `RecurrenceStoredOf<Order, Result>`、Us は追加入力の値型を RecurrenceInputs に渡した順に並べたもの。
 */
template <class Fn, class Result, class TaskId, class Stored, class... Us>
concept SchedulingCompute = std::is_invocable_r_v<Result, const Fn&, TaskId,
                                                  const RecurrenceNeighborRange<TaskId, Result, Stored>&, const Us&...>;

/**
 * @brief ForwardScheduling・BackwardScheduling の割当の要件。
 *
 * 集合の値 (`Set` / `PartitionSet`) は、値を参照で持つ形 (変数配列・定数配列を引いた形と定数) でだけ受ける。
 */
template <class X, class TaskId>
concept ResourceAssignmentFor = detail::AssignmentArgument<X, TaskId>;

namespace detail {

template <raden::util::StrongIdType TaskId>
void CollectChainPairsOfEraseInsert(const Sequence<TaskId>& chain,
                                    const std::span<const std::pair<std::size_t, TaskId>> erased,
                                    const std::span<const std::pair<std::size_t, TaskId>> inserted,
                                    std::vector<std::pair<TaskId, TaskId>>& pairs) {
    const std::size_t size = chain.size();
    for (std::size_t i = 0; i < inserted.size();) {
        std::size_t j = i;
        while (j + 1 < inserted.size() && inserted[j + 1].first == inserted[j].first + 1) ++j;
        const std::size_t first = inserted[i].first;
        const std::size_t last = inserted[j].first;
        for (std::size_t q = first; q < last; ++q) pairs.emplace_back(chain[q], chain[q + 1]);
        if (first > 0) pairs.emplace_back(chain[first - 1], chain[first]);
        if (last + 1 < size) pairs.emplace_back(chain[last], chain[last + 1]);
        if (first > 0 && last + 1 < size) pairs.emplace_back(chain[first - 1], chain[last + 1]);
        i = j + 1;
    }

    const std::size_t old_size = size + erased.size() - inserted.size();
    std::size_t inserted_before = 0;
    const auto kept_by_old_rank = [&](const std::size_t old_rank) {
        while (inserted_before < inserted.size() && inserted[inserted_before].first <= old_rank + inserted_before) {
            ++inserted_before;
        }
        return chain[old_rank + inserted_before];
    };
    for (std::size_t i = 0; i < erased.size();) {
        std::size_t j = i;
        while (j + 1 < erased.size() && erased[j + 1].first == erased[j].first + 1) ++j;
        const std::size_t first = erased[i].first;
        const std::size_t last = erased[j].first;
        for (std::size_t e = i; e < j; ++e) pairs.emplace_back(erased[e].second, erased[e + 1].second);
        const bool has_left = first > 0;
        const bool has_right = last + 1 < old_size;
        const TaskId left = has_left ? kept_by_old_rank(first - 1 - i) : TaskId{};
        const TaskId right = has_right ? kept_by_old_rank(last + 1 - (j + 1)) : TaskId{};
        if (has_left) pairs.emplace_back(left, erased[i].second);
        if (has_right) pairs.emplace_back(erased[j].second, right);
        if (has_left && has_right) pairs.emplace_back(left, right);
        i = j + 1;
    }
}

}  // namespace detail

namespace detail {

template <class... Vs>
void CheckRecurrenceInputSizes(const Model& model, const RecurrenceInputsSpec<Vs...>& inputs,
                               const std::size_t key_count, const std::string_view expected) {
    std::apply([&](const auto&... extra) { (CheckKeyedValueSize(model, extra, key_count, "追加入力", expected), ...); },
               inputs.inputs_);
}

template <bool kBackward, class Result, class Stored, raden::util::StrongIdType Key, class Fn,
          std::size_t kInputCount>
struct RecurrenceCore {
    using Neighbor = RecurrenceNeighbor<Key, Result>;
    static constexpr std::size_t kCellOutputs = 1;
    static constexpr bool kReadsOrder = true;
    using work_types = std::tuple<std::vector<std::size_t>>;

    std::shared_ptr<const Fn> compute;

    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Reset(va, k, outs, works);
        Build(va, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        auto& results = std::get<0>(outs)[k];
        auto& changed_positions = va.MutateValue(std::get<0>(works));
        changed_positions.clear();
        const auto& order = block.keys;
        order.ForEachMembershipChange([](Key) {},
                                      [&](const Key e) {
                                          if (!order.contains(e)) Write(va, results, e, Stored{});
                                      });
        const std::size_t len = order.size();
        if (len == 0) return;
        if (SelectionChanges::NeedsFullScanOf(va, block)) [[unlikely]] {
            Scan(va, results, block, 0, len - 1, changed_positions);
            return;
        }
        std::size_t first = len;
        std::size_t last = 0;
        if (order.OrderTouched()) {
            const AffectedIndexRange range = order.OrderAffectedRange();
            const std::size_t lo = std::min(range.min_index, len - 1);
            const std::size_t hi = std::min(range.max_index, len - 1);
            if constexpr (kBackward) {
                first = len - 1 - hi;
                last = len - 1 - (lo == 0 ? 0 : lo - 1);
            } else {
                first = lo;
                last = std::min(hi + 1, len - 1);
            }
        }
        SelectionChanges::ForEachChangedOf(
            va, block, [&](const Key e) { changed_positions.push_back(ScanPosition(order.GetPosition(e), len)); });
        std::sort(changed_positions.begin(), changed_positions.end());
        Scan(va, results, block, first, last, changed_positions);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Replace(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Update(va, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Build(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        auto& changed_positions = va.MutateValue(std::get<0>(works));
        changed_positions.clear();
        const std::size_t len = block.keys.size();
        if (len != 0) Scan(va, std::get<0>(outs)[k], block, 0, len - 1, changed_positions);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Clear(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& results = std::get<0>(outs)[k];
        block.keys.ForEachAtStart([&](const Key e) { Write(va, results, e, Stored{}); });
    }
    template <class BlockKey, class Outs, class Works>
    void Reset(VarAccessor& va, const BlockKey k, Outs& outs, const Works&) const {
        auto& results = std::get<0>(outs)[k];
        for (const Key e : results.GetKeys()) va.SetValue(results[e], Stored{});
    }

   private:
    static std::size_t ScanPosition(const std::size_t position, const std::size_t len) noexcept {
        return kBackward ? len - 1 - position : position;
    }
    template <class Results>
    static void Write(VarAccessor& va, Results& results, const Key e, const Stored& value) {
        if (va.GetValue(results[e]) == value) return;
        va.SetValue(results[e], value);
    }
    template <class Results, class Block>
    void Scan(VarAccessor& va, Results& results, const Block& block, const std::size_t first, const std::size_t last,
              const std::vector<std::size_t>& changed_positions) const {
        const auto& order = block.keys;
        const std::size_t len = order.size();
        const auto order_at = [&](const std::size_t s) { return order.At(ScanPosition(s, len)); };
        std::size_t next_changed = 0;
        std::size_t s = std::min(first, changed_positions.empty() ? len : changed_positions.front());
        Key carried_key{};
        Stored carried{};
        bool has_carried = false;
        while (s < len) {
            const Key e = order_at(s);
            std::optional<Neighbor> neighbor;
            if (has_carried) {
                neighbor.emplace(MakeRecurrenceNeighbor<Result>(carried_key, carried));
            } else if (s > 0) {
                const Key prev = order_at(s - 1);
                neighbor.emplace(MakeRecurrenceNeighbor<Result>(prev, va.GetValue(results[prev])));
            }
            Stored value = Invoke(va, block.lookup, e, neighbor, std::make_index_sequence<kInputCount>{});
            const bool changed = value != va.GetValue(results[e]);
            if (changed) va.SetValue(results[e], value);
            while (next_changed < changed_positions.size() && changed_positions[next_changed] <= s) ++next_changed;
            has_carried = changed || (s + 1 >= first && s + 1 <= last);
            if (has_carried) {
                carried_key = e;
                carried = std::move(value);
                ++s;
            } else {
                std::size_t next = next_changed < changed_positions.size() ? changed_positions[next_changed] : len;
                if (s < first) next = std::min(next, first);
                s = next;
            }
        }
    }
    template <class Lookup, std::size_t... I>
    Result Invoke(const VarAccessor& va, const Lookup& lookup, const Key e, const std::optional<Neighbor>& neighbor,
                  std::index_sequence<I...>) const {
        return (*compute)(e, neighbor, lookup.template Read<I>(va, e)...);
    }
};

template <bool kBackward, class Result, OrderedContainerArgument X, class... Vs, class Fn>
auto LiftRecurrence(Model& model, const X& order, const RecurrenceInputsSpec<Vs...>& inputs, Fn compute) {
    using Key = typename ContainerKeyPolicyT<X>::key_type;
    using Stored = RecurrenceStoredOf<X, Result>;
    using Core = RecurrenceCore<kBackward, Result, Stored, Key, Fn, sizeof...(Vs)>;
    constexpr std::string_view kLabel = kBackward ? "backward_recurrence" : "forward_recurrence";
    const std::size_t key_count = model.GetKeySpace<Key>().size();
    CheckRecurrenceInputSizes(model, inputs, key_count, "順序のキー空間サイズ");
    auto table =
        std::apply([&](const auto&... v) { return MakeKeyedValueTable<Key>(model, key_count, v...); }, inputs.inputs_);
    const Core core{std::make_shared<const Fn>(std::move(compute))};
    CheckContainerKeySpace(model, order, key_count);
    return LiftContainerAs(model, kLabel, order, MakeSelection(std::move(table), KeyPolicyOf(order)),
                           ArrayOutput<Key, Stored>{key_count}, core, std::tuple{}, UniqueNode{});
}

template <bool kBackward, class Result, class Stored, raden::util::StrongIdType TaskId, AssignmentValue A, class Fn,
          std::size_t kInputCount>
struct SchedulingCore {
    using ResourceId = AssignmentGroup<A>;
    using Chains = OrderedInverseCore<TaskId, A>;
    using Neighbors = RecurrenceNeighborRange<TaskId, Result, Stored>;
    using DirtyHeapCompare = std::conditional_t<kBackward, std::less<>, std::greater<>>;
    static constexpr std::size_t kCellOutputs = 1;
    static constexpr bool kReadsOrder = true;
    static constexpr std::size_t kChainWorks = std::tuple_size_v<typename Chains::work_types>;
    using work_types = decltype(std::tuple_cat(
        std::declval<typename Chains::work_types>(),
        std::declval<std::tuple<std::vector<std::pair<std::size_t, TaskId>>, raden::util::EpochFlagSet<TaskId>,
                                std::vector<std::pair<TaskId, TaskId>>>>()));

    Chains chains;
    std::shared_ptr<const raden::util::IdVector<TaskId, std::vector<TaskId>>> fixed_successors;
    std::shared_ptr<const raden::util::IdVector<TaskId, std::vector<TaskId>>> fixed_predecessors;
    std::shared_ptr<const Fn> compute;

    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        auto chain_outs = std::forward_as_tuple(std::get<1>(outs));
        chains.Full(va, k, chain_outs, ChainWorks(works), block);
        auto& results = std::get<0>(outs)[k];
        for (const TaskId t : results.GetKeys()) {
            if (!block.keys.contains(t)) va.SetValue(results[t], Stored{});
        }
        Rebuild(va, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        if (SelectionChanges::NeedsFullScanOf(va, block)) [[unlikely]] {
            Replace(va, k, outs, works, block);
            return;
        }
        const auto& order = block.keys;
        auto& results = std::get<0>(outs)[k];
        auto& chain_refs = std::get<1>(outs)[k];
        auto& graph = va.MutateValue(std::get<2>(outs)[k]);
        auto& candidates = va.MutateValue(std::get<kChainWorks + 2>(works));
        candidates.clear();
        auto chain_outs = std::forward_as_tuple(std::get<1>(outs));
        chains.Update(va, k, chain_outs, ChainWorks(works), block,
                      [&](const ResourceId r, const auto& erased, const auto& inserted) {
                          CollectChainPairsOfEraseInsert(va.GetValue(chain_refs[r]), erased, inserted, candidates);
                      });
        DirtyQueue queue = BeginQueue(va, works, results.size());
        const auto mark_dirty = [&](const TaskId t) { MarkDirty(queue, order, t); };
        order.ForEachMembershipChange(
            [&](const TaskId t) { OnMembershipChange(va, order, results, candidates, mark_dirty, t); },
            [&](const TaskId t) { OnMembershipChange(va, order, results, candidates, mark_dirty, t); });
        SelectionChanges::ForEachChangedOf(va, block, mark_dirty);
        for (const auto& [from, to] : candidates) {
            const bool edge_changed = IsJustified(va, order, block.lookup, chain_refs, from, to)
                                          ? graph.AddEdge(from, to)
                                          : graph.EraseEdge(from, to);
            const TaskId reader = kBackward ? from : to;
            if (edge_changed && order.contains(reader)) mark_dirty(reader);
        }
        Propagate(va, order, block.lookup, results, graph, queue);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Replace(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        auto chain_outs = std::forward_as_tuple(std::get<1>(outs));
        chains.Replace(va, k, chain_outs, ChainWorks(works), block);
        auto& results = std::get<0>(outs)[k];
        for (const TaskId t : results.GetKeys()) {
            if (!block.keys.contains(t)) Write(va, results, t, Stored{});
        }
        Rebuild(va, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Build(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        auto chain_outs = std::forward_as_tuple(std::get<1>(outs));
        chains.Build(va, k, chain_outs, ChainWorks(works), block);
        Rebuild(va, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Clear(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        auto chain_outs = std::forward_as_tuple(std::get<1>(outs));
        chains.Clear(va, k, chain_outs, ChainWorks(works), block);
        va.MutateValue(std::get<2>(outs)[k]).ClearEdges();
        auto& results = std::get<0>(outs)[k];
        block.keys.ForEachAtStart([&](const TaskId t) { Write(va, results, t, Stored{}); });
    }
    template <class BlockKey, class Outs, class Works>
    void Reset(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works) const {
        auto chain_outs = std::forward_as_tuple(std::get<1>(outs));
        chains.Reset(va, k, chain_outs, ChainWorks(works));
        auto& results = std::get<0>(outs)[k];
        auto& graph = va.MutateValue(std::get<2>(outs)[k]);
        if (graph.GetNodeSize() == 0) {
            graph.Resize(results.size());
        } else {
            graph.ClearEdges();
        }
        for (const TaskId t : results.GetKeys()) va.SetValue(results[t], Stored{});
    }

   private:
    template <class Works>
    static auto ChainWorks(const Works& works) {
        return [&]<std::size_t... I>(std::index_sequence<I...>) {
            return std::forward_as_tuple(std::get<I>(works)...);
        }(std::make_index_sequence<kChainWorks>{});
    }
    struct DirtyQueue {
        std::vector<std::pair<std::size_t, TaskId>>& heap;
        raden::util::EpochFlagSet<TaskId>& flags;
    };
    template <class Works>
    static DirtyQueue BeginQueue(VarAccessor& va, const Works& works, const std::size_t task_count) {
        auto& heap = va.MutateValue(std::get<kChainWorks>(works));
        heap.clear();
        auto& flags = va.MutateValue(std::get<kChainWorks + 1>(works));
        if (flags.Size() < task_count) flags.Resize(task_count);
        flags.Clear();
        return {heap, flags};
    }
    template <class Order>
    static void MarkDirty(DirtyQueue& queue, const Order& order, const TaskId t) {
        if constexpr (raden::kIsDebug) {
            if (!order.contains(t)) [[unlikely]] {
                throw raden::util::Exception("順序に在籍しないタスクを再計算に積もうとしました。task = " +
                                                 raden::util::ToString(t));
            }
        }
        if (queue.flags.Test(t)) return;
        queue.flags.Set(t);
        queue.heap.emplace_back(order.GetPosition(t), t);
        std::push_heap(queue.heap.begin(), queue.heap.end(), DirtyHeapCompare{});
    }
    template <class Order, class Results, class MarkDirtyFn>
    void OnMembershipChange(VarAccessor& va, const Order& order, Results& results,
                            std::vector<std::pair<TaskId, TaskId>>& candidates, const MarkDirtyFn& mark_dirty,
                            const TaskId t) const {
        if (order.contains(t)) {
            mark_dirty(t);
        } else {
            Write(va, results, t, Stored{});
        }
        for (const TaskId succ : (*fixed_successors)[t]) candidates.emplace_back(t, succ);
        for (const TaskId pred : (*fixed_predecessors)[t]) candidates.emplace_back(pred, t);
    }
    template <class Results>
    static void Write(VarAccessor& va, Results& results, const TaskId t, const Stored& value) {
        if (va.GetValue(results[t]) == value) return;
        va.SetValue(results[t], value);
    }
    template <class Order, class Lookup, class ChainRefs>
    bool IsJustified(const VarAccessor& va, const Order& order, const Lookup& lookup, const ChainRefs& chain_refs,
                     const TaskId from, const TaskId to) const {
        if (!order.contains(from) || !order.contains(to)) return false;
        const auto& successors = (*fixed_successors)[from];
        if (std::binary_search(successors.begin(), successors.end(), to)) return true;
        const auto& res_from = lookup.template Read<0>(va, from);
        const auto& res_to = lookup.template Read<0>(va, to);
        return AnySharedGroup(res_from, res_to, [&](const ResourceId r) {
            const Sequence<TaskId>& chain = va.GetValue(chain_refs[r]);
            const std::size_t from_pos = chain.GetPosition(from);
            return from_pos + 1 < chain.size() && chain[from_pos + 1] == to;
        });
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Rebuild(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        const auto& order = block.keys;
        auto& results = std::get<0>(outs)[k];
        const auto& chain_refs = std::get<1>(outs)[k];
        auto& graph = va.MutateValue(std::get<2>(outs)[k]);
        if (graph.GetNodeSize() == 0) {
            graph.Resize(results.size());
        } else {
            graph.ClearEdges();
        }
        for (const TaskId pred : order) {
            for (const TaskId succ : (*fixed_successors)[pred]) {
                if (order.contains(succ)) graph.AddEdge(pred, succ);
            }
        }
        for (const auto r : chain_refs.GetKeys()) {
            const Sequence<TaskId>& chain = va.GetValue(chain_refs[r]);
            for (std::size_t i = 0; i + 1 < chain.size(); ++i) graph.AddEdge(chain[i], chain[i + 1]);
        }
        DirtyQueue queue = BeginQueue(va, works, results.size());
        for (const TaskId t : order) MarkDirty(queue, order, t);
        Propagate(va, order, block.lookup, results, graph, queue);
    }
    template <class Order, class Lookup, class Results>
    void Propagate(VarAccessor& va, const Order& order, const Lookup& lookup, Results& results,
                   const DynamicGraph<TaskId>& graph, DirtyQueue& queue) const {
        const auto& upstream = kBackward ? graph.GetForwardGraph() : graph.GetReverseGraph();
        const auto& downstream = kBackward ? graph.GetReverseGraph() : graph.GetForwardGraph();
        auto& heap = queue.heap;
        while (!heap.empty()) {
            std::pop_heap(heap.begin(), heap.end(), DirtyHeapCompare{});
            const TaskId task = heap.back().second;
            heap.pop_back();
            const std::vector<TaskId>& dependencies = upstream[task];
            if constexpr (raden::kIsDebug) {
                const std::size_t task_position = order.GetPosition(task);
                for (const TaskId neighbor : dependencies) {
                    const std::size_t neighbor_position = order.GetPosition(neighbor);
                    const bool violates =
                        kBackward ? (neighbor_position <= task_position) : (neighbor_position >= task_position);
                    if (violates) [[unlikely]] {
                        throw raden::util::Exception(
                            "タスク順列が依存関係と不整合です (トポロジカル順契約違反)。neighbor = " +
                            raden::util::ToString(neighbor) + " task = " + raden::util::ToString(task));
                    }
                }
            }
            const Neighbors neighbors(dependencies, va, results);
            const Stored value = Invoke(va, lookup, task, neighbors, std::make_index_sequence<kInputCount>{});
            if (value == va.GetValue(results[task])) continue;
            va.SetValue(results[task], value);
            for (const TaskId next : downstream[task]) MarkDirty(queue, order, next);
        }
    }
    template <class Lookup, std::size_t... I>
    Result Invoke(const VarAccessor& va, const Lookup& lookup, const TaskId task, const Neighbors& neighbors,
                  std::index_sequence<I...>) const {
        return (*compute)(task, neighbors, lookup.template Read<I + 1>(va, task)...);
    }
};

template <bool kBackward, class Result, OrderedContainerArgument X, class Assignment, class... Vs, class Fn>
auto LiftScheduling(
    Model& model, const X& order, const Assignment& assignment,
    const std::set<std::pair<typename ContainerKeyPolicyT<X>::key_type, typename ContainerKeyPolicyT<X>::key_type>>&
        task_dependencies,
    const RecurrenceInputsSpec<Vs...>& inputs, Fn compute) {
    using TaskId = typename ContainerKeyPolicyT<X>::key_type;
    using Stored = RecurrenceStoredOf<X, Result>;
    using A = AssignmentArgumentValueT<Assignment>;
    using ResourceId = AssignmentGroup<A>;
    using Core = SchedulingCore<kBackward, Result, Stored, TaskId, A, Fn, sizeof...(Vs)>;
    using KeyP = ContainerKeyPolicyT<X>;
    constexpr std::string_view kLabel = kBackward ? "backward_scheduling" : "forward_scheduling";
    const KeySpace<TaskId> task_space = model.GetKeySpace<TaskId>();
    const KeySpace<ResourceId> resource_space = model.GetKeySpace<ResourceId>();
    const std::size_t task_count = task_space.size();
    auto successors = std::make_shared<raden::util::IdVector<TaskId, std::vector<TaskId>>>();
    auto predecessors = std::make_shared<raden::util::IdVector<TaskId, std::vector<TaskId>>>();
    CheckKeyedValueSize(model, assignment, task_count, "リソース割当変数", "タスク順序変数のキー空間サイズ");
    if (resource_space.empty()) [[unlikely]] {
        throw raden::util::Exception("リソース数が 0 です。");
    }
    CheckRecurrenceInputSizes(model, inputs, task_count, "タスク数");
    *successors = raden::util::IdVector<TaskId, std::vector<TaskId>>(task_count);
    *predecessors = raden::util::IdVector<TaskId, std::vector<TaskId>>(task_count);
    for (const auto& [pred, succ] : task_dependencies) {
        if (!(pred.ToIndex() < task_count && succ.ToIndex() < task_count)) [[unlikely]] {
            throw raden::util::Exception(
                "task_dependencies にタスク数の範囲外の ID が含まれています。pred = " + pred.ToString() +
                " succ = " + succ.ToString() + " task_count = " + std::to_string(task_count));
        }
        (*successors)[pred].push_back(succ);
        (*predecessors)[succ].push_back(pred);
    }
    auto table =
        std::apply([&](const auto&... v) { return MakeKeyedValueTable<TaskId>(model, task_count, assignment, v...); },
                   inputs.inputs_);
    const Core core{{task_space, resource_space},
                    std::move(successors),
                    std::move(predecessors),
                    std::make_shared<const Fn>(std::move(compute))};
    CheckContainerKeySpace(model, order, task_count);
    return LiftContainerAs(model, kLabel, order, MakeSelection(std::move(table), KeyPolicyOf(order)),
                           ArrayOutput<TaskId, Stored>{task_count}, core,
                           std::tuple{LiftedStateArray<ResourceId, Sequence<TaskId>>{"chains", resource_space.size()},
                                      LiftedState<DynamicGraph<TaskId>>{"graph"}},
                           UniqueNode{});
}

}  // namespace detail

/**
 * @brief スケジューリングの結果を順列順の前方伝播で差分更新する不変量ノードを登録する。
 *
 * 各タスクの Result を、親 (固定依存の前工程と、同じリソースを占有するタスクのうち順序で直前のタスク) の Result から
 * 順序順に計算する。リソースは容量 1 の排他占有である。
 * 呼ぶたびに独立したノードを登録する。結果を共有したい場合は返した変数を使い回す。
 * @tparam Order 順序の変数 `Var<Permutation<TaskId>>` / `Var<Sequence<TaskId>>`、定数の順序
 *         `Const<Permutation<TaskId>>` / `Const<Sequence<TaskId>>`、または順序の配列 (変数・定数) を引いた形。
 * @param task_order 全リソースの占有順を規定する。Sequence の不在タスクの Result は nullopt で compute は
 *        呼ばれない。固定依存の親が不在なら、子は親抜きで計算される (compute は `parents` から親の有無を観測できる)。
 * @param resource_assignment 値型が `ResourceId` ならタスクはその 1 リソースを実行中占有する (占有なしは表現できない)。
 *        値型が `std::optional<ResourceId>` なら値を持つときその 1 リソースを占有し、nullopt は占有なしを表す。
 *        値型が `Set<ResourceId>` / `PartitionSet<ResourceId>` なら集合内の全リソースを実行中同時に占有し、空集合は
 *        占有なしを表す。
 * @param task_dependencies 組の向きは (前工程, 後工程)。
 * @param compute parents は固定依存とリソース占有の両親タスクとその Result の組 (順序不定・重複なし)。compute が
 *        読める Result は親のものに限られる。
 * @return 各タスクの結果の変数 `VarArray<TaskId, Stored>` (Stored は `RecurrenceStoredOf<Order, Result>`)。
 *         Sequence の不在タスクは nullopt、キーが無の順序では全タスクが空の値。順序の配列を位置で引いた形は位置ごとの
 *         `VarArray<位置, VarArray<TaskId, Stored>>` で、束縛が動く配列 (`xs[a[t]]` など) ではセルの出力への参照
 *         `CellRefArray`。
 * @pre 割当の変数同士が相異なること。
 * @pre タスク順序は常に task_dependencies と整合していること (依存 (a, b) で両者が在籍するなら
 *      順序で a が b より前)。登録時には照合しない。
 * @pre 追加入力は本不変量より上流の変数であること。
 * @pre compute は引数と不変なキャプチャのみに依存する純粋関数であること。決定変数の値を読みたい場合は追加入力
 *      として渡すこと。
 * @post 返した変数の各要素は、現在の順序・割当・固定依存・追加入力の下で親タスクから前方計算した
 *       Result を保持する (不変量として以後も維持される)。
 * @throws raden::util::Exception task_order が model 以外のモデルで発行された変数である場合、定数の順序の要素が
 *         タスクのキー空間外か重複している場合、順序が順列 (決定変数・定数の順列と、その配列のメンバー・
 *         キーで差し替わる候補。派生変数の順列は除く) で長さが要素のキー空間の大きさと違う場合、
 *         resource_assignment が未発行 (発行元モデルの不一致) の場合、定数配列か添字付きの式の割当が別モデルの
 *         定数を含む場合、
 *         タスクのキー空間の大きさと割当の要素数が一致しない場合、TaskId か ResourceId のキー空間が未宣言の場合、
 *         ResourceId のキー空間が空の場合、追加入力の要素数がタスク数と一致しない場合、
 *         または task_dependencies にタスク数の範囲外の ID が含まれる場合。
 *         初回の伝播で割当リソース ID が ResourceId のキー空間に属さない場合 (Debug では差分更新中も)。
 *         Debug ビルドでは、再計算するタスクについて固定依存 (a, b) の a が順序で b より前にない場合
 *         (自己依存 (a, a) を含む)。
 * @complexity 初回 O(N × R + N log N + D + Σ|res(t)| + N × compute)。差分更新は
 *         O(チェーン差分操作数 × 対象チェーン長 + 候補ペア数 × 共通リソース判定
 *          + 追加入力の変更キー数 + 再計算タスク数 × (log 再計算タスク数 + compute))
 *         (N はタスク数、R はリソース数、D は依存ペア数、res(t) はタスク t の占有リソース集合。スカラーの入力が
 *          変わった伝播では追加入力の変更キー数は N)。
 *         単一リソース割当では Σ|res(t)| ≤ N (optional でない割当は等号)、共通リソース判定が O(1) になる。
 *         順序の配列の形は、同じ費用を位置 (セル) ごとに払う。
 *         想定規模はタスク数 N = 10〜10⁵ (典型 10³)、リソース数 R = 1〜10³ (典型 10〜10²)、
 *         依存ペア数 D = 0〜10 × N (典型 N)、対象チェーン長 1〜N (典型 10〜10²)、
 *         再計算タスク数 1〜N (典型 10〜10²、問題によっては 1 手で多数)、
 *         追加入力の変更キー数 1〜N (典型は数件、伝播の下流では多数)。
 */
template <RecurrenceResult Result, detail::OrderedContainerArgument Order, class Assignment, class... Vs, class Fn>
    requires ResourceAssignmentFor<Assignment, OrderKeyT<Order>> &&
             (detail::KeyedValueArgument<Vs, OrderKeyT<Order>> && ...) &&
             SchedulingCompute<Fn, Result, OrderKeyT<Order>, RecurrenceStoredOf<Order, Result>,
                               detail::KeyedValueTypeT<Vs>...>
auto ForwardScheduling(Model& model, const Order& task_order, const Assignment& resource_assignment,
                       const std::set<std::pair<OrderKeyT<Order>, OrderKeyT<Order>>>& task_dependencies,
                       const RecurrenceInputsSpec<Vs...>& task_inputs, Fn compute) {
    return detail::LiftScheduling<false, Result>(model, task_order, resource_assignment, task_dependencies, task_inputs,
                                                 std::move(compute));
}

/**
 * @brief スケジューリングの結果を順列の逆順の後方伝播で差分更新する不変量ノードを登録する。
 *
 * ForwardScheduling の鏡像である。各タスクの Result を、子 (固定依存の後工程と、同じリソースを占有するタスクのうち
 * 順序で直後のタスク) の Result から順序の逆順に計算する。
 *
 * 呼ぶたびに独立したノードを登録する。結果を共有したい場合は返した変数を使い回す。
 * @param task_order 固定依存の子が不在なら、親は子抜きで計算される。
 * @param task_dependencies 走査方向に依らず前工程 → 後工程の向きで渡す。
 * @param task_inputs 末端タスク (後続を持たないタスク) の Result の初期値 (納期など) はここから渡す。
 * @param compute children は固定依存の後工程とリソース占有の直後タスクとその Result の組 (順序不定・重複なし)。
 *        compute が読める Result は子のものに限られる。
 * @return 形は ForwardScheduling に同じ。
 * @pre 割当の変数同士が相異なること。
 * @pre タスク順序は常に task_dependencies と整合していること (依存 (a, b) で両者が在籍するなら順序で
 *      a が b より前)。登録時には照合しない。
 * @pre 追加入力は本不変量より上流の変数であること。
 * @pre compute は引数と不変なキャプチャのみに依存する純粋関数であること。
 * @post 返した変数の各要素は、現在の順序・割当・固定依存・追加入力の下で子タスクから後方計算した
 *       Result を保持する (不変量として以後も維持される)。
 * @throws raden::util::Exception 送出条件は ForwardScheduling に同じ。
 * @complexity 計算量は ForwardScheduling に同じ。
 */
template <RecurrenceResult Result, detail::OrderedContainerArgument Order, class Assignment, class... Vs, class Fn>
    requires ResourceAssignmentFor<Assignment, OrderKeyT<Order>> &&
             (detail::KeyedValueArgument<Vs, OrderKeyT<Order>> && ...) &&
             SchedulingCompute<Fn, Result, OrderKeyT<Order>, RecurrenceStoredOf<Order, Result>,
                               detail::KeyedValueTypeT<Vs>...>
auto BackwardScheduling(Model& model, const Order& task_order, const Assignment& resource_assignment,
                        const std::set<std::pair<OrderKeyT<Order>, OrderKeyT<Order>>>& task_dependencies,
                        const RecurrenceInputsSpec<Vs...>& task_inputs, Fn compute) {
    return detail::LiftScheduling<true, Result>(model, task_order, resource_assignment, task_dependencies, task_inputs,
                                                std::move(compute));
}

/**
 * @brief 順序に沿った漸化式の結果を、順序順の前方伝播で差分更新する不変量ノードを登録する。
 *
 * 各要素の Result を、順序で直前の要素 (先頭では無し) とその Result、および要素ごとの追加入力から compute で
 * 求める (r[i] = f(key[i], key[i-1], r[i-1], 入力[i]))。
 *
 * 呼ぶたびに独立したノードを登録する。結果を共有したい場合は返した変数を使い回す。
 *
 * 順序は順序容器の全形を受ける: 順序の変数 1 つ `Var<C>`、定数の順序 `Const<C>`、順序の配列を添字で引いた形
 * (`routes[t]` / `cs[t]` / `routes[ca[t]]` / 分割のブロック `ps[t]`)、キーで引いた形 (`routes[k]` / `routes[ok]`)、
 * キーの配列で引いた形 (`routes[a[t]]` / `routes[a[b[t]]]` / 入れ子の引き)。キーが「無」の順序は空の順序として扱う。
 *
 * @tparam Order 容器は `Permutation<Key>` / `Sequence<Key>` / `PartitionSequence<Key>`。
 * @param order 順序にいない要素の Result は nullopt で、compute は呼ばれない。
 * @param compute 読める Result は直前の要素のものに限られる。
 * @return 各要素の結果の変数 `VarArray<Key, Stored>` (Stored は `RecurrenceStoredOf<Order, Result>`)。
 *         順序にいない要素は nullopt、キーが無の順列では全要素が `Result{}`。順序の配列を位置で引いた形は位置ごとの
 *         `VarArray<位置, VarArray<Key, Stored>>` で、束縛が動く配列 (`xs[a[t]]` など) ではセルの出力への参照
 *         `CellRefArray`。
 * @pre compute は引数と不変なキャプチャのみに依存する純粋関数であること。決定変数の値を読みたい場合は追加入力
 *      として渡すこと。
 * @post 返した変数の各要素は、現在の順序と追加入力の下で先頭から前方計算した Result を保持する (不変量として
 *       以後も維持される)。
 * @throws raden::util::Exception 追加入力の要素数が要素のキー空間の大きさと一致しない場合、
 *         order が model 以外のモデルで発行された変数である場合、定数の順序の要素がキー空間外か重複している場合、
 *         順序が順列 (決定変数・定数の順列と、その配列のメンバー・キーで差し替わる候補。派生変数の
 *         順列は除く) で長さが要素のキー空間の大きさと違う場合、または要素型のキー空間が未宣言の場合。
 * @complexity 初回 O(N × compute)。差分更新は O(影響範囲の幅 + D log D + 再計算した要素数 × compute)
 *         (N は順序の長さ、D は追加入力の変更キー数の和。スカラーの入力か添字付きの式のスカラーの葉が変わった
 *         伝播では D = N)。
 *         影響範囲は順序の操作が位置を変えた区間である。
 *         想定規模は順序の長さ N = 1〜10⁵ (典型 10³)、影響範囲の幅 1〜N (典型 10〜10²)、
 *         再計算した要素数 1〜N (典型 10〜10²、問題によっては 1 手で多数)、
 *         D = 1〜N (典型は数件、伝播の下流では多数)。
 *         順序の配列は、計算の単位 (位置、または同じ順序を指す位置の組) ごとに同じ費用。束縛で順序が替わる組は
 *         O(新旧の順序の長さ)。
 */
template <RecurrenceResult Result, detail::OrderedContainerArgument Order, class... Vs, class Fn>
    requires(detail::KeyedValueArgument<Vs, OrderKeyT<Order>> && ...) &&
            RecurrenceCompute<Fn, Result, OrderKeyT<Order>, detail::KeyedValueTypeT<Vs>...>
auto ForwardRecurrence(Model& model, const Order& order, const RecurrenceInputsSpec<Vs...>& inputs, Fn compute) {
    return detail::LiftRecurrence<false, Result>(model, order, inputs, std::move(compute));
}

/**
 * @brief 順序に沿った漸化式の結果を、順序の逆順の後方伝播で差分更新する不変量ノードを登録する。
 *
 * ForwardRecurrence の鏡像であり、各要素の Result を順序で直後の要素 (末尾では無し) とその Result から求める。
 * 呼ぶたびに独立したノードを登録する。結果を共有したい場合は返した変数を使い回す。
 * @param compute 読める Result は直後の要素のものに限られる。
 * @return ForwardRecurrence に同じ形。
 * @pre compute は引数と不変なキャプチャのみに依存する純粋関数であること。
 * @post 返した変数の各要素は、現在の順序と追加入力の下で末尾から後方計算した Result を保持する。
 * @throws raden::util::Exception 送出条件は ForwardRecurrence に同じ。
 * @complexity 計算量は ForwardRecurrence に同じ。
 */
template <RecurrenceResult Result, detail::OrderedContainerArgument Order, class... Vs, class Fn>
    requires(detail::KeyedValueArgument<Vs, OrderKeyT<Order>> && ...) &&
            RecurrenceCompute<Fn, Result, OrderKeyT<Order>, detail::KeyedValueTypeT<Vs>...>
auto BackwardRecurrence(Model& model, const Order& order, const RecurrenceInputsSpec<Vs...>& inputs, Fn compute) {
    return detail::LiftRecurrence<true, Result>(model, order, inputs, std::move(compute));
}

}  // namespace raden::cbls

#endif  // RADEN_CBLS_RECURRENCE_H
