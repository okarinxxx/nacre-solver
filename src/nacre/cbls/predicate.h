#ifndef NACRE_CBLS_PREDICATE_H
#define NACRE_CBLS_PREDICATE_H

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/cbls/aggregate.h"
#include "nacre/cbls/detail/cell_lift.h"
#include "nacre/cbls/detail/container_write.h"
#include "nacre/cbls/detail/derived_key_access.h"
#include "nacre/cbls/detail/indexed_expr_binding.h"
#include "nacre/cbls/detail/output_array.h"
#include "nacre/cbls/detail/selection_changes.h"
#include "nacre/cbls/detail/set_net_write.h"
#include "nacre/cbls/diff.h"
#include "nacre/cbls/element.h"
#include "nacre/cbls/key_space.h"
#include "nacre/cbls/mapping.h"
#include "nacre/cbls/membership_op.h"
#include "nacre/cbls/model.h"
#include "nacre/cbls/ordered_container.h"
#include "nacre/cbls/partition_set.h"
#include "nacre/cbls/select.h"
#include "nacre/cbls/sequence.h"
#include "nacre/cbls/set.h"
#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/func.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/traits.h"

namespace nacre::cbls {

namespace detail {

template <OrderedPositions Master, class IsMember, class OutStorage>
void RebuildOrderedFilter(VarAccessor& va, const Master& master,
                          const VarWriteRef<Sequence<typename Master::value_type, OutStorage>>& out_ref,
                          const KeySpace<typename Master::value_type>& elem_space, IsMember is_member) {
    using T = typename Master::value_type;
    std::vector<T> matched;
    for (const T elem : master) {
        if (is_member(elem)) matched.push_back(elem);
    }
    va.RebuildValue(out_ref, Sequence<T, OutStorage>(elem_space, matched));
}

template <bool kIsConstant, class Key, bool kNullAs>
struct SelectionFilter {
    template <class Source, class S>
    static void Rebuild(VarAccessor& va, const Source& source, const VarWriteRef<Set<Key, S>>& keys_ref) {
        std::vector<Key> matched;
        for (const auto& [key, ref] : source) {
            if (ReadCondition<kNullAs>(va.GetValue(ref))) matched.push_back(key);
        }
        va.RebuildValue(keys_ref, Set<Key, S>(matched));
    }

    template <class Source, class S>
    static void Update(VarAccessor& va, const Source& source, const VarWriteRef<Set<Key, S>>& keys_ref,
                       NetTouches<Key>& net) {
        net.touches.clear();
        if constexpr (kIsConstant) {
            source.ForEachChurned(
                [&](const Key key, const auto& ref) {
                    if (ReadCondition<kNullAs>(va.GetValue(ref))) net.Enter(key);
                },
                [&](const Key key, const auto& ref) {
                    if (ReadCondition<kNullAs>(va.GetValue(ref))) net.Leave(key);
                });
            WriteNetOutputTouches(va, keys_ref, net);
        } else {
            source.ForEachChurned([&net](const Key key, const auto&) { net.Enter(key); },
                                  [&net](const Key key, const auto&) { net.Leave(key); });
            if (SelectionChanges::NeedsFullScanOf(va, source)) [[unlikely]] {
                for (const auto& [key, ref] : source) net.Touch(key);
            } else {
                SelectionChanges::ForEachChangedOf(va, source, [&net](const Key key) { net.Touch(key); });
            }
            WriteNetTouches(va, keys_ref, net, Resolve<Source>{&va, &source});
        }
    }

   private:
    template <class Source>
    struct Resolve {
        const VarAccessor* va;
        const Source* source;

        template <class OutContainer>
        NetWrite operator()(const Key key, const int sum, const bool touched, const OutContainer& out) const {
            if (sum > 0) return IsTrue(key) ? NetWrite::kInsert : NetWrite::kNone;
            if (sum < 0) return out.contains(key) ? NetWrite::kErase : NetWrite::kNone;
            if (!touched) return NetWrite::kNone;
            const bool is_member = IsTrue(key);
            if (is_member == out.contains(key)) return NetWrite::kNone;
            return is_member ? NetWrite::kInsert : NetWrite::kErase;
        }
        bool IsTrue(const Key key) const { return ReadCondition<kNullAs>(SelectionChanges::CurOf(*va, *source, key)); }
    };
};

template <class Key>
struct DefaultFilterOutput;

template <template <class> class OutContainer>
inline constexpr bool kIsDefaultFilterOutputV = false;
template <>
inline constexpr bool kIsDefaultFilterOutputV<DefaultFilterOutput> = true;

template <class S, template <class> class OutContainer>
struct FilterResult {
    using Key = typename S::key_type;
    static constexpr bool kOrdered = S::keys_type::kIsOrdered;
    using type = std::conditional_t<kIsDefaultFilterOutputV<OutContainer>,
                                    std::conditional_t<kOrdered, DefaultSequence<Key>, Set<Key>>, OutContainer<Key>>;
    static_assert(!kOrdered || SequenceContainer<type>,
                  "順序を持つ容器の Filter の出力の型には列の型 (Sequence / ChunkedSequence) を指定してください。");
    static_assert(kOrdered || SetContainer<type>,
                  "順序を持たない容器の Filter の出力の型には集合の型 (Set / BitmapSet) を指定してください。");
};

template <class S, template <class> class OutContainer = DefaultFilterOutput>
using FilterResultT = typename FilterResult<S, OutContainer>::type;

template <template <class> class OutContainer>
struct FilterSetOut {
    template <class Key>
    using type = OutContainer<Key>;
};
template <>
struct FilterSetOut<DefaultFilterOutput> {
    template <class Key>
    using type = Set<Key>;
};

template <class Source, bool kNullAs>
struct SourceMembership {
    const VarAccessor* va;
    const Source* source;

    bool operator()(const typename Source::Key key) const {
        return ReadCondition<kNullAs>(SelectionChanges::CurOf(*va, *source, key));
    }
};

template <class Key, bool kNullAs, class KeyStorage = detail::OrderedStorage<Key>>
struct OrderedSelectionFilter {
    template <class Source>
    static void Rebuild(VarAccessor& va, const Source& source, const VarWriteRef<Sequence<Key, KeyStorage>>& out_ref,
                        const KeySpace<Key>& elem_space) {
        RebuildOrderedFilter(va, source.keys, out_ref, elem_space, SourceMembership<Source, kNullAs>{&va, &source});
    }

    template <class Source>
    static void Update(VarAccessor& va, const Source& source, const VarWriteRef<Sequence<Key, KeyStorage>>& out_ref,
                       std::vector<Key>& touched, std::vector<std::pair<std::size_t, Key>>& placed) {
        const auto& master = source.keys;
        touched.clear();
        master.CollectOrderTouched(touched);
        const std::size_t order_count = touched.size();
        if (SelectionChanges::NeedsFullScanOf(va, source)) [[unlikely]] {
            for (const Key elem : master) touched.push_back(elem);
        } else {
            auto collect = [&](const Key key) { touched.push_back(key); };
            SelectionChanges::ForEachChangedOf(va, source, collect);
        }
        const std::span<const Key> all(touched);
        ReconcileOrderedSubsequence(va, master, out_ref, all.first(order_count), all.subspan(order_count),
                                    SourceMembership<Source, kNullAs>{&va, &source}, placed);
    }
};

template <Selection S, bool kNullAs, template <class> class OutContainer, class InSpec>
Var<FilterResultT<S, OutContainer>> RegisterKeyFilter(Model& model, const InSpec& in) {
    using Key = typename S::key_type;
    using Result = FilterResultT<S, OutContainer>;
    static_assert(!kNullAs || nacre::util::IsOptionalV<SelectedValueT<S>>);
    constexpr std::string_view kName = kNullAs ? "filter_not_false" : "filter";
    const detail::InvariantKey key = detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel(kName), in);
    const bool already_built = detail::DerivedKeyAccess::HasVar<Result>(model, key);
    Var<Result> out_var = detail::DerivedKeyAccess::GetOrAddDerivedVar<Result>(model, key);
    if (already_built) return out_var;

    if constexpr (S::keys_type::kIsOrdered) {
        using Impl = OrderedSelectionFilter<Key, kNullAs, typename OrderedStorageOf<Result>::type>;
        const auto work_touched = model.AddWork<std::vector<Key>>();
        const auto work_placed = model.AddWork<std::vector<std::pair<std::size_t, Key>>>();
        model.GetOrAddInvariant(
            detail::LibraryLabel(kName), in, Out(out_var), Work(work_touched, work_placed),
            [elem_space = model.GetKeySpace<Key>()](VarAccessor& va, PropagationMode mode, const auto& inputs,
                                                    auto& output_refs, const auto& work_refs) {
                const auto& source = std::get<0>(inputs);
                auto& [out_ref] = output_refs;
                const auto& [touched_ref, placed_ref] = work_refs;
                if (mode == PropagationMode::Full) [[unlikely]] {
                    Impl::Rebuild(va, source, out_ref, elem_space);
                    return;
                }
                Impl::Update(va, source, out_ref, va.MutateValue(touched_ref), va.MutateValue(placed_ref));
            });
    } else {
        using Impl = SelectionFilter<S::kIsConstant, Key, kNullAs>;
        model.GetOrAddInvariant(
            detail::LibraryLabel(kName), in, Out(out_var), Work(model.AddWork<NetTouches<Key>>()),
            [](VarAccessor& va, PropagationMode mode, const auto& inputs, auto& output_refs, const auto& work_refs) {
                const auto& source = std::get<0>(inputs);
                auto& [keys_ref] = output_refs;
                if (mode == PropagationMode::Full) [[unlikely]] {
                    Impl::Rebuild(va, source, keys_ref);
                    return;
                }
                const auto& [touched_ref] = work_refs;
                Impl::Update(va, source, keys_ref, va.MutateValue(touched_ref));
            });
    }

    return out_var;
}

template <nacre::util::StrongIdType Key, bool kNullAs, class KeyStorage = detail::OrderedStorage<Key>>
struct OrderedKeyFilterArrayCore {
    using Impl = OrderedSelectionFilter<Key, kNullAs, KeyStorage>;
    static constexpr std::size_t kCellOutputs = 1;
    static constexpr bool kReadsOrder = true;

    KeySpace<Key> elem_space;

    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        Impl::Rebuild(va, block, std::get<0>(outs)[k], elem_space);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        const auto& [touched_ref, placed_ref] = works;
        Impl::Update(va, block, std::get<0>(outs)[k], va.MutateValue(touched_ref), va.MutateValue(placed_ref));
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Replace(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Update(va, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Build(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        const auto& [touched_ref, placed_ref] = works;
        std::vector<Key>& matched = va.MutateValue(touched_ref);
        matched.clear();
        const SourceMembership<Block, kNullAs> is_member{&va, &block};
        for (const Key elem : block.keys) {
            if (is_member(elem)) matched.push_back(elem);
        }
        WriteSequenceTo(
            va, std::get<0>(outs)[k], matched.size(), [&](const std::size_t i) { return matched[i]; },
            va.MutateValue(placed_ref));
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Clear(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block&) const {
        const auto& [touched_ref, placed_ref] = works;
        WriteSequenceTo(
            va, std::get<0>(outs)[k], 0, [](std::size_t) { return Key::FromIndex(0); }, va.MutateValue(placed_ref));
    }
    template <class BlockKey, class Outs, class Works>
    void Reset(VarAccessor& va, const BlockKey k, Outs& outs, const Works&) const {
        va.RebuildValue(std::get<0>(outs)[k], Sequence<Key, KeyStorage>(elem_space, {}));
    }
};

template <bool kIsConstant, nacre::util::StrongIdType Key, bool kNullAs, class S = SetStorage<Key>>
struct KeyFilterArrayCore {
    using Impl = SelectionFilter<kIsConstant, Key, kNullAs>;
    static constexpr std::size_t kCellOutputs = 1;

    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        Impl::Rebuild(va, block, std::get<0>(outs)[k]);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        const auto& [touched_ref] = works;
        Impl::Update(va, block, std::get<0>(outs)[k], va.MutateValue(touched_ref));
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Replace(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Update(va, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Build(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        std::vector<Key> matched;
        for (const auto& [key, ref] : block) {
            if (ReadCondition<kNullAs>(va.GetValue(ref))) matched.push_back(key);
        }
        WriteSetTo(va, std::get<0>(outs)[k], matched);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Clear(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block&) const {
        WriteSetTo(va, std::get<0>(outs)[k], std::vector<Key>{});
    }
    template <class BlockKey, class Outs, class Works>
    void Reset(VarAccessor& va, const BlockKey k, Outs& outs, const Works&) const {
        va.RebuildValue(std::get<0>(outs)[k], Set<Key, S>{});
    }
};

template <SelectionArray S, bool kNullAs, template <class> class OutContainer, class InSpec>
auto RegisterKeyFilterArray(Model& model, const InSpec& in, const std::size_t block_count) {
    using Key = typename S::key_type;
    using BlockKey = typename S::block_key_type;
    using Result = FilterResultT<S, OutContainer>;
    static_assert(!kNullAs || nacre::util::IsOptionalV<SelectedValueT<S>>);
    constexpr std::string_view kName = kNullAs ? "filter_not_false" : "filter";
    const detail::InvariantKey key = detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel(kName), in);
    if constexpr (S::keys_type::kIsOrdered) {
        return std::get<0>(RegisterLiftedArray<BlockKey>(
            model, kName, in, block_count,
            OrderedKeyFilterArrayCore<Key, kNullAs, typename OrderedStorageOf<Result>::type>{model.GetKeySpace<Key>()},
            std::tuple{LiftedOutput<Result>{key}}, std::tuple{}, model.AddWork<std::vector<Key>>(),
            model.AddWork<std::vector<std::pair<std::size_t, Key>>>()));
    } else {
        return std::get<0>(RegisterLiftedArray<BlockKey>(
            model, kName, in, block_count,
            KeyFilterArrayCore<S::kIsConstant, Key, kNullAs, typename SetStorageOf<Result>::type>{},
            std::tuple{LiftedOutput<Result>{key}}, std::tuple{}, model.AddWork<NetTouches<Key>>()));
    }
}

template <IndexedExpr E>
struct IndexedFilterImpl {
    using Layout = IndexedLayout<E>;
    using Key = typename Layout::Key;
    static_assert(std::is_same_v<typename Layout::T, bool>);

    template <class Refs, class S>
    static void RebuildAll(const E& expr, VarAccessor& va, const Refs& refs, const VarWriteRef<Set<Key, S>>& keys_ref) {
        std::vector<Key> matched;
        for (const Key key : Layout::Keys(expr, refs)) {
            if (Layout::EvalCur(expr, va, refs, key)) matched.push_back(key);
        }
        va.RebuildValue(keys_ref, Set<Key, S>(matched));
    }

    template <class Refs, class S>
    static void Write(const E& expr, VarAccessor& va, const Refs& refs, const VarWriteRef<Set<Key, S>>& keys_ref,
                      NetTouches<Key>& net) {
        WriteNetTouches(va, keys_ref, net, Resolve<Refs>{&expr, &va, &refs});
    }

    template <class Refs>
    static void CollectChanged(const Refs& refs, NetTouches<Key>& net) {
        for (const Key key : Layout::ChangedKeys(refs)) net.Touch(key);
    }

   private:
    template <class Refs>
    struct Resolve {
        const E* expr;
        const VarAccessor* va;
        const Refs* refs;

        template <class OutContainer>
        NetWrite operator()(const Key key, int, bool, const OutContainer& out) const {
            const bool is_member = Layout::EvalCur(*expr, *va, *refs, key);
            if (is_member == out.contains(key)) return NetWrite::kNone;
            return is_member ? NetWrite::kInsert : NetWrite::kErase;
        }
    };
};

template <bool kNullAs, template <class> class OutContainer = DefaultFilterOutput, Selection S>
Var<FilterResultT<KeyedT<S>, OutContainer>> FilterSelection(Model& model, S selection) {
    constexpr bool kReading = kNullAs && nacre::util::IsOptionalV<SelectedValueT<S>>;
    const auto in = In(InternKeyedInOrder(model, std::move(selection)));
    return RegisterKeyFilter<KeyedT<S>, kReading, OutContainer>(model, in);
}

template <bool kNullAs, template <class> class OutContainer = DefaultFilterOutput, SelectionArray S>
auto FilterSelection(Model& model, S selection) {
    const std::size_t block_count = selection.keys.Count();
    constexpr bool kReading = kNullAs && nacre::util::IsOptionalV<SelectedValueT<S>>;
    const auto in = InternInputs(model, In(std::move(selection)));
    return RegisterKeyFilterArray<S, kReading, OutContainer>(model, in, block_count);
}

template <template <class> class OutSet = DefaultSet, IndexedExpr E>
    requires BoolCondition<typename E::value_type>
Var<OutSet<IndexKeyOfT<E>>> FilterIndexedExpr(Model& model, const E& cond) {
    if constexpr (nacre::util::IsOptionalV<typename E::value_type>) {
        return FilterIndexedExpr<OutSet>(model, ValueOr(cond, false));
    } else {
        using Key = IndexKeyOfT<E>;
        using R = OutSet<Key>;
        using Impl = IndexedFilterImpl<E>;

        const auto binding = BindIndexedExpr(model, cond);
        const InvariantKey key = binding.MakeKey(model, detail::LibraryLabel("filter"));
        const bool already_built = detail::DerivedKeyAccess::HasVar<R>(model, key);
        Var<R> keys_var = detail::DerivedKeyAccess::GetOrAddDerivedVar<R>(model, key);
        if (already_built) return keys_var;

        model.GetOrAddInvariant(detail::LibraryLabel("filter"), binding.in, Out(keys_var),
                                Work(model.AddWork<NetTouches<Key>>()),
                                [cond = binding.expr](VarAccessor& va, PropagationMode mode, const auto& refs,
                                                      auto& out, const auto& work_refs) {
                                    auto& [keys_ref] = out;
                                    if (mode == PropagationMode::Full) [[unlikely]] {
                                        Impl::RebuildAll(cond, va, refs, keys_ref);
                                        return;
                                    }
                                    const auto& [touched_ref] = work_refs;
                                    NetTouches<Key>& touched = va.MutateValue(touched_ref);
                                    touched.touches.clear();
                                    if (Impl::Layout::AnyScalarChanged(va, refs)) [[unlikely]] {
                                        for (const Key key : Impl::Layout::Keys(cond, refs)) touched.Touch(key);
                                    } else {
                                        Impl::CollectChanged(refs, touched);
                                    }
                                    Impl::Write(cond, va, refs, keys_ref, touched);
                                });

        return keys_var;
    }
}

template <class Pred>
struct FilterIndexedPredOf {
    using type = void;
};
template <class Pred>
    requires requires(const Pred& pred) { WrapOperand(pred); } && IndexedExpr<WrappedT<Pred>>
struct FilterIndexedPredOf<Pred> {
    using type = WrappedT<Pred>;
};

template <class Keys, class Pred>
concept FilterOperands =
    requires(Keys&& keys, const Pred& pred) {
        KeyPolicyOf(std::forward<Keys>(keys));
        TablePolicyOf(pred);
    } && (decltype(KeyPolicyOf(std::declval<Keys>()))::kShape != SelectShape::Indexed) &&
    std::same_as<typename decltype(TablePolicyOf(std::declval<const Pred&>()))::key_type,
                 typename decltype(KeyPolicyOf(std::declval<Keys>()))::key_type> &&
    BoolCondition<SelectedValueT<decltype(MakeSelection(TablePolicyOf(std::declval<const Pred&>()),
                                                        KeyPolicyOf(std::declval<Keys>())))>>;

}  // namespace detail

/**
 * @brief 容器の要素のうち述語が真のものを差分維持する不変量ノードを登録する。
 *
 * result = { e ∈ keys : pred[e] }。述語は要素の属性の表で、bool の定数配列 `ConstArray<Key, bool>`・bool 変数の表・
 * bool 値の添字付きの式 (`Filter(model, late_cities, arrival[t] - due[t] > 0.0)`) のいずれか。容器は常に書き、
 * 全キーを対象にするときは全キーを格納した定数の Set を渡す。割当 assigns の割当先で絞るタスクのように、
 * 値を別の表から引く条件は添字付きの式の述語にする (`Filter(model, tasks, up[assigns[t]])`)。キーの配列 (k →
 * キーの写像) は受けない。同一の (容器, 述語) に対して複数回呼んでもノード登録をスキップし既存の変数を返す。
 *
 * 容器の値による判定 (要素数など) は、要素ごとの量を取るヘルパーの出力を述語の式に載せる
 * (`sizes = Size(model, sets[t])` と受けて `Filter(model, all_keys, sizes[t] < max_sizes[t])`)。集合の所属は
 * `Contains(model, set)` の配列を述語の表にする (`Filter(model, order, Contains(model, members))`)。
 *
 * 出力は容器の形を保つ: Set / PartitionSet / 定数のキーの集合 / 単一キーなら `Set<Key>`、
 * 順序を持つ容器 (Sequence / Permutation の変数、定数のキーの順序) なら順序を保った `Sequence<Key>`。
 * @tparam OutContainer 出力の容器の型。既定は容器の形で決まる (順序を持つ容器なら `Sequence`、それ以外は
 * `Set`)。指定するなら、順序を持つ容器には列の型 (`Sequence` / `ChunkedSequence`)、それ以外には集合の型 (`Set` /
 * `BitmapSet`) を渡す (合わない型はコンパイルエラー)。出力の型ごとに別のノードになる。
 * @tparam Keys 容器の型: キー集合の変数 `Var<Set | PartitionSet | Sequence | Permutation>`、
 *   定数のキーの集合 `Const<Set<Key>>` または列 `Const<Sequence<Key>>`、全キー `KeySpace<Key>`、単一キー
 * (`Var<Key>` / `Var<std::optional<Key>>` / `Key`。 要素 0 / 1 個の容器として読む)、キー集合の配列
 * (`VarArray<BlockKey, C>` / `ConstArray<BlockKey, Set<Key> | Sequence<Key>>` をブロックの添字で引いた `sets[t]`)。
 * @tparam Pred 述語の型: 容器の要素型で引く表で、値型は bool または optional<bool> (nullopt は偽と読む)。
 * @param model 不変量ノードを登録するモデル。
 * @param keys 容器。各要素は述語の表の範囲内であること。
 * @param pred 述語の表。
 * @return 述語が真の要素の容器 (順序を持つ容器なら `Sequence`、それ以外は `Set`) を保持する変数。容器の
 *   配列ならブロックごとの変数群 (容器の配列と同じキー空間)。
 * @post 出力は常に容器の部分集合 (順序を持つ容器では順序を保った部分列) となる。真の要素が 1 つも無い場合は空になる。
 * @throws nacre::util::Exception 表または容器の配列が空の場合、定数の容器に同じキーが 2
 * 度現れる場合、添字付きの式の配列が空・サイズ不一致の場合 (束縛時)。表・容器の定数・キー空間が model 以外の
 * モデルで発行された場合。Debug ビルドでは評価時にキーが表の範囲外なら送出する。
 * @complexity 初回 O(|keys|)。差分更新は O((|ops| + |トリガ| log |keys|) × |result|) (定数表は |トリガ| = 0。
 *   |result| 係数は Set::Insert / Set::Erase がソート済み vector への挿入・削除であることに由来)。
 *   添字付きの式のスカラーの葉が変化した伝播は O(|keys| × |result|)。順序を持つ容器では 1 伝播 O(|result| + t log t)
 *   (t は触れた要素数。スカラーの葉が変化した伝播は t = |keys|)。
 *   容器の配列は O(|トリガ| + |対象ブロック| log |対象ブロック| + Σ_{対象 k} |ops_k| × |result_k|)。
 *   容器が全キーの定数なら差分更新は O(Σ|変更キー| × (式ノード数 + |result|))。
 *   変数表・添字付きの式の購読更新は初回 O(|keys|)、差分更新 O(|ops|)。
 *   想定規模は |keys| = 1〜10⁵ (典型 10³)、ブロック数 1〜10³ (典型 10〜10²)、
 *   |ops| と |トリガ| は 1〜|keys| (典型は数件、伝播の下流では多数)、葉の数 1〜8 (典型 1〜2)。
 * @note 変数表・添字付きの式の述語では、容器の外の要素の値変化でノードは起動しない。
 */
template <template <class> class OutContainer = detail::DefaultFilterOutput, class Keys, class Pred>
    requires detail::FilterOperands<Keys, Pred>
auto Filter(Model& model, Keys&& keys, const Pred& pred) {
    auto selection = detail::MakeSelection(detail::TablePolicyOf(pred), detail::KeyPolicyOf(std::forward<Keys>(keys)));
    if constexpr (SelectionArray<decltype(selection)>) {
        return detail::FilterSelection<false, OutContainer>(model, std::move(selection));
    } else {
        auto keyed = detail::AsKeyed(std::move(selection));
        using IndexedPred = typename detail::FilterIndexedPredOf<Pred>::type;
        if constexpr (!decltype(keyed)::keys_type::kIsVariable && !decltype(keyed)::keys_type::kIsOrdered &&
                      !std::is_void_v<IndexedPred>) {
            const IndexedPred indexed_pred = detail::WrapOperand(pred);
            keyed.keys.CheckConstants(detail::ConstCheck{model.GetModelId()});
            if (keyed.keys.CoversAll(detail::ArraySize(indexed_pred))) {
                return detail::FilterIndexedExpr<detail::FilterSetOut<OutContainer>::template type>(model,
                                                                                                    indexed_pred);
            }
        }
        return detail::FilterSelection<false, OutContainer>(model, std::move(keyed));
    }
}

/**
 * @brief 入れ子の配列を前の軸から引いて 1 軸残した述語の表で、容器の要素を絞り込む。
 * @note 表と容器の組は `Select(pred, keys)` と同じ規則で読む。2 次元の bool の定数配列の行を添字で引く
 *       `Filter(model, blocks[t], rows[t])` はブロック k を行 k で絞る容器の配列になる。
 * @tparam OutContainer 出力の容器の型 (表を受ける版に同じ)。
 * @param model 不変量ノードを登録するモデル。
 * @param keys 容器 (キー集合またはキー集合の配列)。
 * @param pred 1 軸残した述語の表 (値型は bool または optional<bool>)。
 * @return 述語が真の要素の容器 (容器の配列ならブロックごとの変数配列)。
 * @throws nacre::util::Exception `Select(pred, keys)` と表を受ける版に準ずる。
 * @complexity 表を受ける版に準ずる。
 */
template <template <class> class OutContainer = detail::DefaultFilterOutput, class Keys, class A, class... Bound>
    requires requires(Keys&& keys, const detail::ArrayLookup<A, Bound...>& pred) {
        Select(pred, std::forward<Keys>(keys));
        requires BoolCondition<detail::SelectedValueT<decltype(Select(pred, std::forward<Keys>(keys)))>>;
    }
auto Filter(Model& model, Keys&& keys, const detail::ArrayLookup<A, Bound...>& pred) {
    auto selection = Select(pred, std::forward<Keys>(keys));
    if constexpr (SelectionArray<decltype(selection)>) {
        return detail::FilterSelection<false, OutContainer>(model, std::move(selection));
    } else {
        return detail::FilterSelection<false, OutContainer>(model, detail::AsKeyed(std::move(selection)));
    }
}

/**
 * @brief 添字付きの式 (要素ごとの bool 式) が成立するキーの数を 1 ノードで差分維持する。
 *
 * `CountIf(model, arrival[t] - due[t] > 0.0)` のように、配列を添字で引いた葉・スカラー定数・スカラー変数
 * (ブロードキャスト) を組み合わせた条件を、要素ごとの中間変数を作らずに件数へ畳む。
 * 同一の式に対して複数回呼んでもノード登録をスキップし既存の変数を返す。
 * 全要素で条件が成り立つことを制約にするなら `model.AddConstr(cond)` を使う。
 * optional<bool> の式は `CountIf(model, ValueOr(cond, false))` と書いたのと同じノードになる。
 * @tparam E 添字付きの式の型。value_type は bool または optional<bool> (nullopt は偽と読む)。
 * @param model 不変量ノードを登録するモデル。
 * @param cond 条件の添字付きの式。全ての配列 (変数・定数) は同一サイズであること (空でもよい)。
 * @return 成立するキーの数を保持する変数。
 * @throws nacre::util::Exception 配列の大きさが一致しない場合。
 * @complexity 添字付きの式の `Sum` に同じ (`If(cond, std::int64_t{1}, std::int64_t{0})` の和)。
 */
template <IndexedExpr E>
    requires BoolCondition<typename E::value_type>
Var<std::int64_t> CountIf(Model& model, const E& cond) {
    return Sum(model, If(cond, std::int64_t{1}, std::int64_t{0}));
}

/**
 * @brief 添字付きの式 (要素ごとの bool 式) が成立するキーが 1 つ以上あるかを追跡する不変量ノードを登録する。
 *
 * 同一の式に対して冪等。
 * `model.AddConstr(AnyOf(model, cond))` の形で「いずれかの要素で成り立つ」制約を書ける。
 * optional<bool> の式は `AnyOf(model, ValueOr(cond, false))` と書いたのと同じノードになる。
 * @tparam E 添字付きの式の型。value_type は bool または optional<bool> (nullopt は偽と読む)。
 * @param model 不変量ノードを登録するモデル。
 * @param cond 条件の添字付きの式。全ての配列 (変数・定数) は同一サイズであること (空でもよい)。
 * @return 成立するキーが存在するかを保持する変数。
 * @throws nacre::util::Exception 配列の大きさが一致しない場合。
 * @complexity 比較ノード単体は O(1)。前段の `CountIf` に準ずる。
 */
template <IndexedExpr E>
    requires BoolCondition<typename E::value_type>
Var<bool> AnyOf(Model& model, const E& cond) {
    return ToVar(model, CountIf(model, cond) > std::int64_t{0});
}

/**
 * @brief 添字付きの式 (要素ごとの bool 式) が全キーで成立するかを追跡する不変量ノードを登録する。
 *
 * 同一の式に対して冪等。
 * 「全要素で成り立つ」制約だけなら `model.AddConstr(cond)` を使う。
 * optional<bool> の式は集約の規則どおり nullopt を無視し (全て nullopt なら空と同じく true)、
 * `AllOf(model, ValueOr(cond, true))` と書いたのと同じノードになる。`AllOf(c)` と `!AnyOf(!c)` は nullopt を
 * 含めて一致する。
 * @tparam E 添字付きの式の型。value_type は bool または optional<bool> (nullopt は真と読む。要素を無視するのと同じ)。
 * @param model 不変量ノードを登録するモデル。
 * @param cond 条件の添字付きの式。全ての配列 (変数・定数) は同一サイズであること (空でもよい)。
 * @return 全キーで成立するかを保持する変数。
 * @throws nacre::util::Exception 配列の大きさが一致しない場合。
 * @complexity 比較ノード単体は O(1)。前段の `CountIf` に準ずる。
 */
template <IndexedExpr E>
    requires BoolCondition<typename E::value_type>
Var<bool> AllOf(Model& model, const E& cond) {
    if constexpr (nacre::util::IsOptionalV<typename E::value_type>) {
        return AllOf(model, ValueOr(cond, true));
    } else {
        const auto total = static_cast<std::int64_t>(detail::ArraySize(cond));
        return ToVar(model, CountIf(model, cond) == total);
    }
}

/**
 * @brief bool 値の選択のうち値が真のキーの数を差分更新する不変量ノードを登録する。
 *
 * result = |{ k ∈ keys : table[k] }|。同一の (表, キー集合) に対して冪等。
 * @tparam S 選択記述子型 (変数表 / 定数表 / 添字付きの式 + キー集合)。値型は bool または optional<bool> (nullopt
 * は偽と読む)。
 * @param model 不変量ノードを登録するモデル。
 * @param selection 選択記述子。各キーは表の範囲内であること。
 * @return 真のキーの数を保持する変数。
 * @post 空集合の評価時は 0 になる。
 * @throws nacre::util::Exception 添字付きの式のキー空間が空、またはサイズが一致しない場合 (束縛時)。Debug
 *   ビルドでは評価時にキーが表の範囲外なら送出する。
 * @complexity 委譲先 Filter に準ずる。Size ノード自体は評価 O(1)。
 */
template <Selection S>
    requires BoolCondition<detail::SelectedValueT<S>>
Var<std::int64_t> CountIf(Model& model, S selection) {
    return Size(model, detail::FilterSelection<false>(model, detail::AsUnordered(std::move(selection))));
}

/**
 * @brief bool 値の選択に値が真のキーが 1 つ以上あるかを追跡する不変量ノードを登録する。
 * @tparam S 選択記述子型 (変数表 / 定数表 / 添字付きの式 + キー集合)。値型は bool または optional<bool> (nullopt
 * は偽と読む)。
 * @param model 不変量ノードを登録するモデル。
 * @param selection 選択記述子。各キーは表の範囲内であること。
 * @return 真のキーが存在するかを保持する変数。
 * @post 空集合の評価時は false になる。
 * @complexity 比較ノード単体は O(1)。前段の `CountIf` に準ずる。
 */
template <Selection S>
    requires BoolCondition<detail::SelectedValueT<S>>
Var<bool> AnyOf(Model& model, S selection) {
    return ToVar(model, CountIf(model, std::move(selection)) > std::int64_t{0});
}

/**
 * @brief bool 値の選択の全キーで値が真かを追跡する不変量ノードを登録する。
 * @tparam S 選択記述子型 (変数表 / 定数表 / 添字付きの式 + キー集合)。値型は bool または optional<bool> (nullopt
 * は真と読む)。
 * @param model 不変量ノードを登録するモデル。
 * @param selection 選択記述子。各キーは表の範囲内であること。
 * @return 全キーで真かを保持する変数。
 * @post 空集合の評価時は true になる。
 * @complexity 比較ノード単体は O(1)。前段の `CountIf` に準ずる (要素数のノードも前段)。
 */
template <Selection S>
    requires BoolCondition<detail::SelectedValueT<S>>
Var<bool> AllOf(Model& model, S selection) {
    const Var<std::int64_t> size_var = detail::SelectionCount(model, selection);
    const Var<std::int64_t> matched =
        Size(model, detail::FilterSelection<true>(model, detail::AsUnordered(std::move(selection))));
    return ToVar(model, matched == size_var);
}

/**
 * @brief 選択の配列について、ブロックごとのキー集合のうち bool 値の表が真のキーの数を差分更新する不変量ノードを
 *        登録する。
 *
 * `result[k] = |{ e ∈ S_k : table[e] }|` (S_k はブロック k のキー集合)。同一の (表, キー集合の配列) に対して冪等。
 * @tparam S 選択の配列の記述子型。値型は bool または optional<bool> (nullopt は偽と読む)。
 * @param model 不変量ノードを登録するモデル。
 * @param selection 選択の配列の記述子。各ブロックの要素は表の範囲内であること。
 * @return ブロックごとの真のキーの数の配列 (選択の配列のブロックと同じキー空間。束縛が動く配列はセルの出力への参照
 *   `CellRefArray`)。
 * @post 空のブロックの評価時は 0 になる。
 * @throws nacre::util::Exception 添字付きの式の束縛検査に失敗した場合。Debug
 * ビルドでは評価時にキーが表の範囲外なら送出する。
 * @complexity 委譲先の配列版 Filter に準ずる。Size ノードは書かれたブロックごとに O(1)。
 */
template <SelectionArray S>
    requires BoolCondition<detail::SelectedValueT<S>>
auto CountIf(Model& model, S selection) {
    const auto filtered = detail::FilterSelection<false>(model, detail::AsUnordered(std::move(selection)));
    return Size(model, filtered[model.Each<typename S::block_key_type>()]);
}

/**
 * @brief 選択の配列について、ブロックごとに bool 値の表が真のキーが 1 つ以上あるかを追跡する不変量ノードを登録する。
 * @tparam S 選択の配列の記述子型。値型は bool または optional<bool> (nullopt は偽と読む)。
 * @param model 不変量ノードを登録するモデル。
 * @param selection 選択の配列の記述子。各ブロックの要素は表の範囲内であること。
 * @return ブロックごとに真のキーが存在するかを保持する変数群 (選択の配列のブロックと同じキー空間)。
 * @post 空のブロックの評価時は false になる。
 * @complexity 比較ノードは書かれたブロックごとに O(1)。前段の `CountIf` に準ずる。
 */
template <SelectionArray S>
    requires BoolCondition<detail::SelectedValueT<S>>
VarArray<typename S::block_key_type, bool> AnyOf(Model& model, S selection) {
    const auto counts = CountIf(model, std::move(selection));
    return ToVar(model, counts[model.Each<typename S::block_key_type>()] > std::int64_t{0});
}

/**
 * @brief 選択の配列について、ブロックごとにキー集合の全キーで bool 値の表が真かを追跡する不変量ノードを登録する。
 * @tparam S 選択の配列の記述子型。値型は bool または optional<bool> (nullopt は真と読む)。
 * @param model 不変量ノードを登録するモデル。
 * @param selection 選択の配列の記述子。各ブロックの要素は表の範囲内であること。
 * @return ブロックごとに全キーで真かを保持する変数群 (選択の配列のブロックと同じキー空間)。
 * @post 空のブロックの評価時は true になる。
 * @complexity 比較ノードは書かれたブロックごとに O(1)。前段の `CountIf` に準ずる (要素数のノードも前段)。
 */
template <SelectionArray S>
    requires BoolCondition<detail::SelectedValueT<S>>
VarArray<typename S::block_key_type, bool> AllOf(Model& model, S selection) {
    const auto size_vars = detail::SelectionCount(model, selection);
    const auto b = model.Each<typename S::block_key_type>();
    const auto filtered = detail::FilterSelection<true>(model, detail::AsUnordered(std::move(selection)));
    const auto matched = Size(model, filtered[b]);
    return ToVar(model, matched[b] == size_vars[b]);
}

/**
 * @brief 添字付きの式 (要素ごとの式) の値が全キーで互いに等しいかを追跡する不変量ノードを登録する。
 * @tparam E 添字付きの式の型。value_type は == が可能で `nacre::util::HashableValue` でハッシュ化できる型。
 * @param model 不変量ノードを登録するモデル。
 * @param expr 添字付きの式。全ての配列 (変数・定数) は同一サイズであること (空でもよい)。
 * @return 全キーの値が等しいかを保持する変数。
 * @throws nacre::util::Exception 配列の大きさが一致しない場合。
 * @complexity 比較ノード単体は O(1)。前段の `CountDistinct` に準ずる。
 */
template <IndexedExpr E>
    requires detail::DistinctLeafValue<typename E::value_type>
Var<bool> AllEqual(Model& model, const E& expr) {
    return ToVar(model, CountDistinct(model, expr) <= std::int64_t{1});
}

/**
 * @brief 添字付きの式 (要素ごとの式) の値が全キーで互いに異なるかを追跡する不変量ノードを登録する。
 *
 * optional 値の式は「無」を値と数えない。全て無なら true。
 * @tparam E 添字付きの式の型。value_type は == が可能で `nacre::util::HashableValue`
 * でハッシュ化できる型、またはその optional。
 * @param model 不変量ノードを登録するモデル。
 * @param expr 添字付きの式。全ての配列 (変数・定数) は同一サイズであること (空でもよい)。
 * @return 全キーの値が互いに異なるかを保持する変数。
 * @throws nacre::util::Exception 配列の大きさが一致しない場合。
 * @complexity 比較ノード単体は O(1)。前段の `CountDistinct` に準ずる (optional 値では有値数の CountIf も前段)。
 */
template <IndexedExpr E>
    requires detail::DistinctLeafValue<typename E::value_type>
Var<bool> AllDifferent(Model& model, const E& expr) {
    const Var<std::int64_t> distinct = CountDistinct(model, expr);
    if constexpr (nacre::util::IsOptionalV<typename E::value_type>) {
        return ToVar(model, distinct == CountIf(model, HasValue(expr)));
    } else {
        const auto total = static_cast<std::int64_t>(detail::ArraySize(expr));
        return ToVar(model, distinct == total);
    }
}

/**
 * @brief bool 変数配列のうち値が真のキーの数を追跡する不変量ノードを登録する。
 *
 * 意味は添字付きの式を取る `CountIf` に同じ。
 * @tparam F 平坦な変数配列 `VarArray<Key, T>` または定数配列 `ConstArray<Key, T>`。
 * @param model 不変量ノードを登録するモデル。
 * @param array 配列 (空でもよい)。
 * @return 真のキーの数を保持する変数。
 * @throws nacre::util::Exception array が既定構築した未発行の配列の場合。
 * @complexity 添字付きの式の `Sum` に準ずる (1 要素の評価は O(1))。
 */
template <ArrayOperand F>
    requires BoolCondition<typename detail::WrappedT<F>::value_type>
auto CountIf(Model& model, const F& array) {
    return CountIf(model, detail::WrapOperand(array));
}

/**
 * @brief bool 変数配列に真の要素が 1 つ以上あるかを追跡する不変量ノードを登録する。
 *
 * 意味は添字付きの式を取る `AnyOf` に同じ。
 * @tparam F 平坦な変数配列 `VarArray<Key, T>` または定数配列 `ConstArray<Key, T>`。
 * @param model 不変量ノードを登録するモデル。
 * @param array 配列 (空でもよい)。
 * @return 真の要素が存在するかを保持する変数。
 * @throws nacre::util::Exception array が既定構築した未発行の配列の場合。
 * @complexity 比較ノード単体は O(1)。前段の `CountIf` に準ずる。
 */
template <ArrayOperand F>
    requires BoolCondition<typename detail::WrappedT<F>::value_type>
auto AnyOf(Model& model, const F& array) {
    return AnyOf(model, detail::WrapOperand(array));
}

/**
 * @brief bool 変数配列の全要素が真かを追跡する不変量ノードを登録する。
 *
 * 意味は添字付きの式を取る `AllOf` に同じ。
 * @tparam F 平坦な変数配列 `VarArray<Key, T>` または定数配列 `ConstArray<Key, T>`。
 * @param model 不変量ノードを登録するモデル。
 * @param array 配列 (空でもよい)。
 * @return 全要素が真かを保持する変数。
 * @throws nacre::util::Exception array が既定構築した未発行の配列の場合。
 * @complexity 比較ノード単体は O(1)。前段の `CountIf` に準ずる。
 */
template <ArrayOperand F>
    requires BoolCondition<typename detail::WrappedT<F>::value_type>
auto AllOf(Model& model, const F& array) {
    return AllOf(model, detail::WrapOperand(array));
}

/**
 * @brief 全要素の値が互いに等しいかを追跡する不変量ノードを登録する。
 *
 * 意味は添字付きの式を取る `AllEqual` に同じ。
 * @tparam F 平坦な変数配列 `VarArray<Key, T>` または定数配列 `ConstArray<Key, T>`。
 *   T は == が可能で `nacre::util::HashableValue` でハッシュ化できる値型。
 * @param model 不変量ノードを登録するモデル。
 * @param array 配列 (空でもよい)。
 * @return 全要素の値が等しいかを保持する変数。
 * @throws nacre::util::Exception array が既定構築した未発行の配列の場合。
 * @complexity 比較ノード単体は O(1)。前段の `CountDistinct` に準ずる。
 */
template <ArrayOperand F>
    requires detail::DistinctLeafValue<detail::LeafValueT<F>>
auto AllEqual(Model& model, const F& array) {
    return AllEqual(model, detail::WrapOperand(array));
}

/**
 * @brief 全要素の値が互いに異なるかを追跡する不変量ノードを登録する。
 *
 * 意味は添字付きの式を取る `AllDifferent` に同じ。
 * @tparam F 平坦な変数配列 `VarArray<Key, T>` または定数配列 `ConstArray<Key, T>`。
 *   T は == が可能で `nacre::util::HashableValue` でハッシュ化できる値型、またはその optional (無は値と数えず、
 *   有値だけで判定する)。
 * @param model 不変量ノードを登録するモデル。
 * @param array 配列 (空でもよい)。
 * @return 全要素の値が互いに異なるかを保持する変数。
 * @throws nacre::util::Exception array が既定構築した未発行の配列の場合。
 * @complexity 比較ノード単体は O(1)。前段の `CountDistinct` に準ずる。
 */
template <ArrayOperand F>
    requires detail::DistinctLeafValue<detail::LeafValueT<F>>
auto AllDifferent(Model& model, const F& array) {
    return AllDifferent(model, detail::WrapOperand(array));
}

/**
 * @brief 選択した全要素の値が互いに等しいかを追跡する不変量ノードを登録する。
 * @tparam S 選択記述子型 (変数表 / 定数表 / 添字付きの式 + キー集合)。
 * @param model 不変量ノードを登録するモデル。
 * @param selection 選択記述子。各キーは表の範囲内であること。
 * @return 選択した全要素の値が等しいかを保持する変数。
 * @post 空集合の評価時は true になる。
 * @complexity 比較ノード単体は O(1)。前段の `CountDistinct` に準ずる。
 */
template <Selection S>
    requires detail::DistinctLeafValue<detail::SelectedValueT<S>>
Var<bool> AllEqual(Model& model, S selection) {
    return ToVar(model, CountDistinct(model, std::move(selection)) <= std::int64_t{1});
}

/**
 * @brief 選択した全要素の値が互いに異なるかを追跡する不変量ノードを登録する。
 *
 * optional 値の表は「無」を値と数えない。全て無なら true。
 * @tparam S 選択記述子型 (変数表 / 定数表 / 添字付きの式 + キー集合)。
 * @param model 不変量ノードを登録するモデル。
 * @param selection 選択記述子。各キーは表の範囲内であること。
 * @return 選択した全要素の値が互いに異なるかを保持する変数。
 * @post 空集合の評価時は true になる。
 * @complexity 比較ノード単体は O(1)。前段の `CountDistinct` に準ずる (要素数のノードも前段)。
 */
template <Selection S>
    requires detail::DistinctLeafValue<detail::SelectedValueT<S>>
Var<bool> AllDifferent(Model& model, S selection) {
    const auto in_selection = In(detail::InternKeyed(model, std::move(selection)));
    const auto& bound = std::get<0>(in_selection.tuple_);
    const Var<std::int64_t> distinct = CountDistinct(model, bound);
    const Var<std::int64_t> size_var = [&] {
        if constexpr (nacre::util::IsOptionalV<detail::SelectedValueT<S>>) {
            return detail::RegisterSelectionSum<detail::PresentAsOne>(model, "present_count", in_selection);
        } else {
            return detail::SelectionCount(model, bound);
        }
    }();
    return ToVar(model, distinct == size_var);
}

/**
 * @brief 選択の配列について、ブロックごとに選択した全要素の値が互いに等しいかを追跡する不変量ノードを登録する。
 * @tparam S 選択の配列の記述子型 (変数表 / 定数表 / 添字付きの式 + キー集合の配列)。
 * @param model 不変量ノードを登録するモデル。
 * @param selection 選択の配列の記述子。各ブロックの要素は表の範囲内であること。
 * @return ブロックごとに全要素の値が等しいかを保持する変数群 (選択の配列のブロックと同じキー空間)。
 * @post 空のブロックの評価時は true になる。
 * @complexity 比較ノードは書かれたブロックごとに O(1)。前段の `CountDistinct` に準ずる。
 */
template <SelectionArray S>
    requires detail::DistinctLeafValue<detail::SelectedValueT<S>>
VarArray<typename S::block_key_type, bool> AllEqual(Model& model, S selection) {
    const auto distinct = CountDistinct(model, std::move(selection));
    return ToVar(model, distinct[model.Each<typename S::block_key_type>()] <= std::int64_t{1});
}

/**
 * @brief 選択の配列について、ブロックごとに選択した全要素の値が互いに異なるかを追跡する不変量ノードを登録する。
 *
 * optional 値の表は「無」を値と数えない。全て無のブロックは true。
 * @tparam S 選択の配列の記述子型 (変数表 / 定数表 / 添字付きの式 + キー集合の配列)。
 * @param model 不変量ノードを登録するモデル。
 * @param selection 選択の配列の記述子。各ブロックの要素は表の範囲内であること。
 * @return ブロックごとに全要素の値が互いに異なるかを保持する変数群 (選択の配列のブロックと同じキー空間)。
 * @post 空のブロックの評価時は true になる。
 * @complexity 比較ノードは書かれたブロックごとに O(1)。前段の `CountDistinct` に準ずる (要素数のノードも前段)。
 */
template <SelectionArray S>
    requires detail::DistinctLeafValue<detail::SelectedValueT<S>>
VarArray<typename S::block_key_type, bool> AllDifferent(Model& model, S selection) {
    using BlockKey = typename S::block_key_type;
    const std::size_t block_count = selection.keys.Count();
    const auto in_selection = In(detail::InternKeyed(model, std::move(selection)));
    const auto& bound = std::get<0>(in_selection.tuple_);
    const auto distinct = CountDistinct(model, bound);
    const auto size_vars = [&] {
        if constexpr (nacre::util::IsOptionalV<detail::SelectedValueT<S>>) {
            return detail::RegisterSelectionArraySum<detail::PresentAsOne>(model, "present_count", in_selection,
                                                                           block_count);
        } else {
            return detail::SelectionCount(model, bound);
        }
    }();
    const auto b = model.Each<BlockKey>();
    return ToVar(model, distinct[b] == size_vars[b]);
}

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_PREDICATE_H
