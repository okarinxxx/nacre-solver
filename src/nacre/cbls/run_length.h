#ifndef NACRE_CBLS_RUN_LENGTH_H
#define NACRE_CBLS_RUN_LENGTH_H

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <utility>
#include <vector>

#include "nacre/cbls/detail/container_lift.h"
#include "nacre/cbls/detail/keyed_value.h"
#include "nacre/cbls/detail/selection_changes.h"
#include "nacre/cbls/model.h"
#include "nacre/cbls/ordered_container.h"
#include "nacre/cbls/ordered_op.h"
#include "nacre/cbls/recurrence.h"
#include "nacre/cbls/select.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/util/strong_id.h"

namespace nacre::cbls {

namespace detail {

template <class Stored, nacre::util::StrongIdType Key>
struct RunLengthCore {
    using DirtySpan = std::pair<std::size_t, std::size_t>;
    static constexpr std::size_t kCellOutputs = 1;
    static constexpr bool kReadsOrder = true;
    using work_types = std::tuple<std::vector<DirtySpan>>;

    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Reset(va, k, outs, works);
        Build(va, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        auto& results = std::get<0>(outs)[k];
        const auto& order = block.keys;
        order.ForEachMembershipChange([](Key) {},
                                      [&](const Key e) {
                                          if (!order.contains(e)) Write(va, results, e, Stored{});
                                      });
        const std::size_t len = order.size();
        if (len == 0) return;
        if (SelectionChanges::NeedsFullScanOf(va, block)) [[unlikely]] {
            Recount(va, results, block, 0, len - 1);
            return;
        }
        auto& dirty = va.MutateValue(std::get<0>(works));
        dirty.clear();
        if (order.OrderTouched()) {
            const AffectedIndexRange range = order.OrderAffectedRange();
            if (range.min_index <= range.max_index) {
                dirty.emplace_back(std::min(range.min_index, len - 1), std::min(range.max_index, len - 1));
            }
        }
        SelectionChanges::ForEachChangedOf(va, block, [&](const Key e) {
            const std::size_t position = order.GetPosition(e);
            dirty.emplace_back(position, position);
        });
        std::sort(dirty.begin(), dirty.end());
        bool has_covered = false;
        std::size_t covered_end = 0;
        for (const auto& [first, last] : dirty) {
            if (has_covered && last <= covered_end) continue;
            std::size_t left = first;
            while (left > 0 && Holds(va, block, left - 1)) --left;
            std::size_t right = last;
            while (right + 1 < len && Holds(va, block, right + 1)) ++right;
            Recount(va, results, block, left, right);
            has_covered = true;
            covered_end = right;
        }
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Replace(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Update(va, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Build(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        const std::size_t len = block.keys.size();
        if (len != 0) Recount(va, std::get<0>(outs)[k], block, 0, len - 1);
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
    template <class Results>
    static void Write(VarAccessor& va, Results& results, const Key e, const Stored& value) {
        if (va.GetValue(results[e]) == value) return;
        va.SetValue(results[e], value);
    }
    template <class Block>
    static bool Holds(const VarAccessor& va, const Block& block, const std::size_t position) {
        return block.lookup.template Read<0>(va, block.keys.At(position));
    }
    template <class Results, class Block>
    static void Recount(VarAccessor& va, Results& results, const Block& block, const std::size_t first,
                        const std::size_t last) {
        const auto& order = block.keys;
        const std::size_t len = order.size();
        std::int64_t run = 0;
        bool on = Holds(va, block, first);
        for (std::size_t i = first; i <= last; ++i) {
            const bool next_on = i + 1 < len && Holds(va, block, i + 1);
            run = on ? run + 1 : 0;
            Write(va, results, order.At(i), Stored{on && !next_on ? run : 0});
            on = next_on;
        }
    }
};

template <OrderedContainerArgument X, class Pred>
auto LiftRunLength(Model& model, const X& order, const Pred& pred) {
    using Key = typename ContainerKeyPolicyT<X>::key_type;
    using Stored = RecurrenceStoredOf<X, std::int64_t>;
    const std::size_t key_count = model.GetKeySpace<Key>().size();
    CheckKeyedValueSize(model, pred, key_count, "述語", "順序のキー空間サイズ");
    auto table = MakeKeyedValueTable<Key>(model, key_count, pred);
    const RunLengthCore<Stored, Key> core{};
    CheckContainerKeySpace(model, order, key_count);
    return LiftContainerAs(model, "run_length", order, MakeSelection(std::move(table), KeyPolicyOf(order)),
                           ArrayOutput<Key, Stored>{key_count}, core, std::tuple{}, UniqueNode{});
}

}  // namespace detail

/**
 * @brief 順序上の述語の走 (述語が真の要素の連続) の長さを、走の末尾の要素に置く不変量ノードを登録する。
 *
 * 走の末尾の要素に走の長さ、それ以外の要素に 0 を置く。連続勤務の上限は `Sum(Max(len[t] - 上限, 0))`、
 * 下限は `Sum(If(len[t] > 0 && len[t] < 下限, 下限 - len[t], 0))`、走の数は `CountIf(len[t] > 0)` と
 * 1 本の集約で書ける。呼ぶたびに独立したノードを登録する。結果を共有したい場合は返した変数を使い回す。
 *
 * 順序は ForwardRecurrence と同じ全形を受ける (順序の変数・定数の順序・順序の配列を添字・キー・キーの配列で引いた形)。
 *
 * @param order 順序にいない要素の出力は nullopt で、その要素の述語は読まない (Sequence 系)。
 * @return ForwardRecurrence<std::int64_t> と同じ形。
 * @post 返した変数の各要素は、現在の順序と述語の下で、その要素を末尾とする走の長さ (末尾でなければ 0) を保持する。
 * @throws nacre::util::Exception 述語の要素数が要素のキー空間の大きさと一致しない場合、
 *         order が model 以外のモデルで発行された変数である場合、定数の順序の要素がキー空間外か重複している場合、
 *         順序が順列で長さが要素のキー空間の大きさと違う場合、または要素型のキー空間が未宣言の場合。
 * @complexity 初回 O(N)。差分更新は O(影響範囲の幅 + D log D + 数え直した走の長さ)
 *         (N は順序の長さ、D は述語の変わったキー数。スカラーの述語が変わった伝播では全域を数え直す)。
 *         順序の配列は、計算の単位ごとに同じ費用。束縛で順序が替わる組は O(新旧の順序の長さ)。
 *         想定規模は順序の長さ N = 1〜10⁵ (典型 10³)、影響範囲の幅 1〜N (典型 10〜10²)、
 *         D = 1〜N (典型は数件、伝播の下流では多数)、走の長さ 1〜N (典型 1〜10²)。
 */
template <detail::OrderedContainerArgument Order, class Pred>
    requires detail::KeyedValueArgument<Pred, OrderKeyT<Order>> && std::same_as<detail::KeyedValueTypeT<Pred>, bool>
auto RunLength(Model& model, const Order& order, const Pred& pred) {
    return detail::LiftRunLength(model, order, pred);
}

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_RUN_LENGTH_H
