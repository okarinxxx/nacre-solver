#ifndef NACRE_CBLS_AGGREGATE_H
#define NACRE_CBLS_AGGREGATE_H

#include <algorithm>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <memory>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "nacre/cbls/assignment_value.h"
#include "nacre/cbls/detail/aggregate_guards.h"
#include "nacre/cbls/detail/cell_lift.h"
#include "nacre/cbls/detail/container_lift.h"
#include "nacre/cbls/detail/derived_key_access.h"
#include "nacre/cbls/detail/indexed_expr_binding.h"
#include "nacre/cbls/detail/keyed_value.h"
#include "nacre/cbls/detail/output_array.h"
#include "nacre/cbls/detail/rank_split_tracker.h"
#include "nacre/cbls/detail/selection_changes.h"
#include "nacre/cbls/detail/set_net_write.h"
#include "nacre/cbls/detail/value_counter.h"
#include "nacre/cbls/detail/zip_array.h"
#include "nacre/cbls/element.h"
#include "nacre/cbls/model.h"
#include "nacre/cbls/select.h"
#include "nacre/cbls/sequence.h"
#include "nacre/cbls/set.h"
#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/hash.h"
#include "nacre/util/traits.h"

namespace nacre::cbls {

namespace detail {

template <bool IsMax, class T>
constexpr bool IsBetter(const T& current, const T& candidate) {
    if constexpr (IsMax) {
        return current < candidate;
    } else {
        return candidate < current;
    }
}

template <bool IsMax, class T, class Key>
constexpr bool Replaces(const T& best_val, Key best_key, const T& cand_val, Key cand_key) {
    if (IsBetter<IsMax>(best_val, cand_val)) return true;
    if (IsBetter<IsMax>(cand_val, best_val)) return false;
    return cand_key < best_key;
}

}  // namespace detail

namespace detail {

template <IndexedExpr E>
struct IndexedExtremumSource {
    using Layout = IndexedLayout<E>;
    using Key = typename Layout::Key;
    using T = nacre::util::UnwrapOptionalT<typename Layout::T>;
    static constexpr bool kChurns = false;
    static constexpr bool kOptionalValue = nacre::util::IsOptionalV<typename Layout::T>;
    static constexpr bool kMarkedMaybeEmpty = Layout::kMayBeEmpty;

    E expr;

    template <class Refs>
    static const Refs& Input(const Refs& refs) {
        return refs;
    }
    template <class Refs>
    auto Keys(const Refs& refs) const {
        return Layout::Keys(expr, refs);
    }
    template <class Refs>
    auto Cur(const VarAccessor& va, const Refs& refs, const Key key) const {
        return Layout::EvalCur(expr, va, refs, key);
    }
    template <class Refs>
    static bool NeedsFullScan(const VarAccessor& va, const Refs& refs) {
        return Layout::AnyScalarChanged(va, refs);
    }
    template <class Refs, class Fn>
    static void ForEachChanged(const VarAccessor&, const Refs& refs, Fn&& fn) {
        for (const Key key : Layout::ChangedKeys(refs)) fn(key);
    }
};

template <nacre::util::StrongIdType KeyT, class ValueT>
struct SelectionExtremumSource {
    using Key = KeyT;
    using T = nacre::util::UnwrapOptionalT<ValueT>;
    static constexpr bool kChurns = true;
    static constexpr bool kOptionalValue = nacre::util::IsOptionalV<ValueT>;
    static constexpr bool kMarkedMaybeEmpty = false;

    template <class Refs>
    static const auto& Input(const Refs& refs) {
        return std::get<0>(refs);
    }
    template <class Source>
    static const auto& Keys(const Source& source) {
        return source.keys;
    }
    template <class Source>
    static decltype(auto) Cur(const VarAccessor& va, const Source& source, const Key key) {
        return SelectionChanges::CurOf(va, source, key);
    }
    template <class Source>
    static bool NeedsFullScan(const VarAccessor& va, const Source& source) {
        return SelectionChanges::NeedsFullScanOf(va, source);
    }
    template <class Source, class Fn>
    static void ForEachChanged(const VarAccessor& va, const Source& source, Fn&& fn) {
        SelectionChanges::ForEachChangedOf(va, source, fn);
    }
    template <class Source, class OnInsert, class OnErase>
    static void ForEachChurned(const Source& source, OnInsert&& on_insert, OnErase&& on_erase) {
        SelectionChanges::ForEachChurnedOf(source, on_insert, on_erase);
    }
};

template <bool IsMax, class Source>
struct ExtremumNode {
    using T = typename Source::T;
    using Key = typename Source::Key;
    static constexpr bool kChurns = Source::kChurns;
    static constexpr bool kMayBeEmpty = kChurns || Source::kOptionalValue || Source::kMarkedMaybeEmpty;
    using ExtOut = std::conditional_t<kMayBeEmpty, std::optional<T>, T>;
    using ArgOut = std::conditional_t<kMayBeEmpty, std::optional<Key>, Key>;

    template <class Refs>
    static bool Read(const Source& source, const VarAccessor& va, const Refs& refs, const Key key, T& out) {
        return TryUnwrap(source.Cur(va, refs, key), out);
    }

    template <class Refs>
    static void FullScan(const Source& source, VarAccessor& va, const Refs& refs, const VarWriteRef<ExtOut> ext_ref,
                         const VarWriteRef<ArgOut> arg_ref) {
        bool found = false;
        T best_val{};
        Key best_key{};
        T val{};
        for (const Key key : source.Keys(refs)) {
            if (!Read(source, va, refs, key, val)) continue;
            if (!found || Replaces<IsMax, T, Key>(best_val, best_key, val, key)) {
                found = true;
                best_val = val;
                best_key = key;
            }
        }
        if constexpr (kMayBeEmpty) {
            if (!found) {
                va.SetValue(ext_ref, std::nullopt);
                va.SetValue(arg_ref, std::nullopt);
                return;
            }
        }
        va.SetValue(ext_ref, best_val);
        va.SetValue(arg_ref, best_key);
    }

    static bool Resolve(VarAccessor& va, const T& prev_best, const Key prev_arg, const bool lost_best,
                        const bool has_candidate, const bool best_delta_present, const T& best_delta_val,
                        const Key best_delta_key, const VarWriteRef<ExtOut> ext_ref,
                        const VarWriteRef<ArgOut> arg_ref) {
        if (!has_candidate) return lost_best;
        if (!best_delta_present) return true;
        if (!lost_best) {
            if (IsBetter<IsMax>(prev_best, best_delta_val)) {
                va.SetValue(ext_ref, best_delta_val);
                va.SetValue(arg_ref, best_delta_key);
            } else if (!IsBetter<IsMax>(best_delta_val, prev_best) && best_delta_key < prev_arg) {
                va.SetValue(arg_ref, best_delta_key);
            }
            return false;
        }
        if (IsBetter<IsMax>(prev_best, best_delta_val)) {
            va.SetValue(ext_ref, best_delta_val);
            va.SetValue(arg_ref, best_delta_key);
            return false;
        }
        return true;
    }

    template <class Refs>
    static void Run(const Source& source, VarAccessor& va, const PropagationMode mode, const Refs& refs,
                    const VarWriteRef<ExtOut> ext_ref, const VarWriteRef<ArgOut> arg_ref) {
        if (mode == PropagationMode::Full || Source::NeedsFullScan(va, refs)) [[unlikely]] {
            FullScan(source, va, refs, ext_ref, arg_ref);
            return;
        }

        T prev_best{};
        Key prev_arg{};
        if constexpr (kMayBeEmpty) {
            const std::optional<T>& prev = va.GetValue(ext_ref);
            if (!prev.has_value()) [[unlikely]] {
                FullScan(source, va, refs, ext_ref, arg_ref);
                return;
            }
            prev_best = *prev;
            prev_arg = *va.GetValue(arg_ref);
        } else {
            prev_best = va.GetValue(ext_ref);
            prev_arg = va.GetValue(arg_ref);
        }
        bool lost_best = false;
        bool has_candidate = false;
        bool best_delta_present = true;
        T best_delta_val{};
        Key best_delta_key{};

        Source::ForEachChanged(va, refs, [&](const Key key) {
            T new_val{};
            if (!Read(source, va, refs, key, new_val)) {
                if (key == prev_arg) lost_best = true;
                return;
            }

            if (key == prev_arg && IsBetter<IsMax>(new_val, prev_best)) lost_best = true;

            if (!has_candidate || Replaces<IsMax, T, Key>(best_delta_val, best_delta_key, new_val, key)) {
                has_candidate = true;
                best_delta_val = new_val;
                best_delta_key = key;
            }
        });

        if constexpr (kChurns) {
            Source::ForEachChurned(
                refs,
                [&](const Key key) {
                    T new_val{};
                    if (!Read(source, va, refs, key, new_val)) return;
                    if (!has_candidate || Replaces<IsMax, T, Key>(best_delta_val, best_delta_key, new_val, key)) {
                        has_candidate = true;
                        best_delta_val = new_val;
                        best_delta_key = key;
                    }
                    if (key == best_delta_key) best_delta_present = true;
                },
                [&](const Key key) {
                    if (key == prev_arg) lost_best = true;
                    if (has_candidate && key == best_delta_key) best_delta_present = false;
                });
        }

        if (Resolve(va, prev_best, prev_arg, lost_best, has_candidate, best_delta_present, best_delta_val,
                    best_delta_key, ext_ref, arg_ref)) {
            FullScan(source, va, refs, ext_ref, arg_ref);
        }
    }
};

template <bool IsMax, class Source, class In>
std::pair<Var<typename ExtremumNode<IsMax, Source>::ExtOut>, Var<typename ExtremumNode<IsMax, Source>::ArgOut>>
RegisterExtremum(Model& model, const InvariantKey& ext_key, const InvariantKey& arg_key, const In& in, Source source) {
    using Node = ExtremumNode<IsMax, Source>;

    Var<typename Node::ExtOut> ext_var =
        detail::DerivedKeyAccess::GetOrAddDerivedVar<typename Node::ExtOut>(model, ext_key);
    Var<typename Node::ArgOut> arg_var =
        detail::DerivedKeyAccess::GetOrAddDerivedVar<typename Node::ArgOut>(model, arg_key);

    model.GetOrAddInvariant(
        detail::LibraryLabel(IsMax ? "max" : "min"), in, Out(ext_var, arg_var), Work(),
        [source = std::move(source)](VarAccessor& va, PropagationMode mode, const auto& refs, auto& out, const auto&) {
            auto& [ext_ref, arg_ref] = out;
            Node::Run(source, va, mode, Source::Input(refs), ext_ref, arg_ref);
        });

    return {ext_var, arg_var};
}

template <class Node, class Source>
struct ExtremumArrayCore {
    static constexpr std::size_t kCellOutputs = 2;

    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& [ext_refs, arg_refs] = outs;
        Node::Run(Source{}, va, PropagationMode::Full, block, ext_refs[k], arg_refs[k]);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& [ext_refs, arg_refs] = outs;
        Node::Run(Source{}, va, PropagationMode::Incremental, block, ext_refs[k], arg_refs[k]);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Build(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Full(va, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Clear(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block&) const {
        Reset(va, k, outs, works);
    }
    template <class BlockKey, class Outs, class Works>
    void Reset(VarAccessor& va, const BlockKey k, Outs& outs, const Works&) const {
        auto& [ext_refs, arg_refs] = outs;
        va.SetValue(ext_refs[k], std::nullopt);
        va.SetValue(arg_refs[k], std::nullopt);
    }
};

template <bool IsMax, class BlockKey, class Key, class Value, class In>
auto RegisterExtremumArray(Model& model, const InvariantKey& ext_key, const InvariantKey& arg_key, const In& in,
                           const std::size_t block_count) {
    using Source = SelectionExtremumSource<Key, Value>;
    using Node = ExtremumNode<IsMax, Source>;
    using T = typename Source::T;

    auto [ext_vars, arg_vars] = RegisterLiftedArray<BlockKey>(
        model, IsMax ? "max" : "min", in, block_count, ExtremumArrayCore<Node, Source>{},
        std::tuple{LiftedOutput<std::optional<T>>{ext_key}, LiftedOutput<std::optional<Key>>{arg_key}}, std::tuple{});
    return std::pair{std::move(ext_vars), std::move(arg_vars)};
}

template <IndexedExpr E>
using IndexedExtremumValueT = typename ExtremumNode<true, IndexedExtremumSource<E>>::ExtOut;

template <class Layout>
void ThrowIfEmptyWithoutValue(const std::size_t size, const std::string_view what) {
    constexpr bool kOutputMayBeEmpty = nacre::util::IsOptionalV<typename Layout::T> || Layout::kMayBeEmpty;
    if constexpr (!kOutputMayBeEmpty) {
        if (size == 0) [[unlikely]] {
            throw nacre::util::Exception(std::string(what) +
                                             " の配列が空です。空の配列には値が無く、出力の型 (optional でない) に表せ"
                                             "ません。空になりうる表の集約は MaybeEmpty(expr) で宣言してください。");
        }
    }
}

template <bool IsMax, IndexedExpr E>
std::pair<Var<IndexedExtremumValueT<E>>, Var<typename ExtremumNode<IsMax, IndexedExtremumSource<E>>::ArgOut>>
IndexedExtremumImpl(Model& model, const E& expr) {
    const auto binding = BindIndexedExpr(model, expr);
    ThrowIfEmptyWithoutValue<IndexedLayout<E>>(binding.size, IsMax ? "Max" : "Min");
    const InvariantKey ext_key = binding.MakeKey(model, detail::LibraryLabel(IsMax ? "max" : "min"));
    const InvariantKey arg_key = binding.MakeKey(model, detail::LibraryLabel(IsMax ? "argmax" : "argmin"));
    return RegisterExtremum<IsMax>(model, ext_key, arg_key, binding.in, IndexedExtremumSource<E>{binding.expr});
}

}  // namespace detail

namespace detail {

template <IndexedExpr E>
struct IndexedSumImpl {
    using Layout = IndexedLayout<E>;
    using T = nacre::util::UnwrapOptionalT<typename Layout::T>;
    using Key = typename Layout::Key;
    static constexpr bool kOptional = nacre::util::IsOptionalV<typename Layout::T>;

    template <class Refs>
    static T FullSum(const E& expr, const VarAccessor& va, const Refs& refs) {
        WrappingSum<T> acc;
        if constexpr (kOptional) {
            for (const Key key : Layout::Keys(expr, refs)) acc.Add(Layout::EvalCur(expr, va, refs, key));
        } else {
            bool first = true;
            for (const Key key : Layout::Keys(expr, refs)) {
                if (first) {
                    acc = WrappingSum<T>(Layout::EvalCur(expr, va, refs, key));
                    first = false;
                } else {
                    acc.Add(Layout::EvalCur(expr, va, refs, key));
                }
            }
        }
        return acc.Get();
    }

    template <class Refs>
    static void Accumulate(const E& expr, const VarAccessor& va, const Refs& refs, WrappingSum<T>& acc) {
        using V = typename Layout::T;
        for (const Key key : Layout::TransitionKeys(va, refs)) {
            const V prev = Layout::EvalPrev(expr, va, refs, key);
            acc.Apply(prev, Layout::EvalCur(expr, va, refs, key));
        }
    }
};

}  // namespace detail

/**
 * @brief 添字付きの式 (要素ごとの式) の全キーにわたる合計を 1 ノードで差分維持する。
 *
 * `Sum(model, Max(arrival[t] - due[t], 0.0))` のように、変数配列と定数配列を添字で引いた葉、
 * スカラー定数・スカラー変数 (キー全体へブロードキャスト) を組み合わせた式の合計を保つ。
 * nullopt の要素は寄与せず、空の配列の合計は `T{}`。
 * @pre `T{}` が加法単位元であること。
 * @throws nacre::util::Exception 配列の大きさが一致しない場合、式の定数が別モデルで発行された場合、式のキーの
 *   リテラルが宣言済みのキー空間の範囲外の場合 (登録時。Release でも)。
 *   また Debug ビルドでは評価時に、式の契約違反 (0 除算・非有限・オーバーフロー) と、合計が整数の値型に
 *   収まらないこと・浮動小数の非有限を検出した場合 (途中の和は値型を超えてよい)。
 * @complexity 初回 O(N × 式ノード数)、差分更新 O(Σ|変更キー| × 式ノード数)。
 *   スカラー変数の葉が変化した伝播は O(N × 式ノード数)。
 *   想定規模は配列の大きさ N = 10〜10⁵ (典型 10³)、変更キー数 1〜N (典型は数件、伝播の下流では多数)、
 *   葉の数 1〜8 (典型 1〜2)。
 * @note 浮動小数点 T では、差分更新は各変更毎の `(新 - 旧)` 加算 (Kahan 補正なし) を累積するため、全再計算
 *   との厳密一致は保証されない。高精度が要件の場合は周期的な全再計算を利用者の責務で組み込むこと。
 *   ずれは和の大きさでなく加減した項の大きさに比例するため、打ち消し合う大きな項を出し入れした小さな和では
 *   相対的に大きくなる ({1e16, 1} の 1e16 を 0 へ動かすと、差分の和は 0、全構築は 1)。
 */
template <IndexedExpr E>
    requires detail::SummableLeafValue<typename E::value_type>
Var<nacre::util::UnwrapOptionalT<typename E::value_type>> Sum(Model& model, const E& expr) {
    using Impl = detail::IndexedSumImpl<E>;
    using T = typename Impl::T;

    const auto binding = detail::BindIndexedExpr(model, expr);
    const detail::InvariantKey key = binding.MakeKey(model, detail::LibraryLabel("sum"));
    const bool already_built = detail::DerivedKeyAccess::HasVar<T>(model, key);
    Var<T> sum_var = detail::DerivedKeyAccess::GetOrAddDerivedVar<T>(model, key);
    if (already_built) return sum_var;

    model.GetOrAddInvariant(
        detail::LibraryLabel("sum"), binding.in, Out(sum_var), Work(),
        [expr = binding.expr](VarAccessor& va, PropagationMode mode, const auto& refs, auto& out, const auto&) {
            auto& [sum_ref] = out;
            if (mode == PropagationMode::Full || Impl::Layout::AnyScalarChanged(va, refs)) [[unlikely]] {
                const T acc = Impl::FullSum(expr, va, refs);
                detail::CheckFiniteResult(acc, "Sum の集計結果");
                va.SetValue(sum_ref, acc);
                return;
            }
            detail::WrappingSum<T> acc(va.GetValue(sum_ref));
            Impl::Accumulate(expr, va, refs, acc);
            const T sum = acc.Get();
            detail::CheckFiniteResult(sum, "Sum の集計結果");
            va.SetValue(sum_ref, sum);
        });

    return sum_var;
}

namespace detail {

struct SumByCellTag {};
using SumByCell = nacre::util::StrongId<SumByCellTag>;

template <class X>
concept SumByValueArgument =
    (KeyedValueTraits<std::remove_cvref_t<X>>::kValid || kKeyedValueUnindexed<std::remove_cvref_t<X>>) &&
    SummableLeafValue<KeyedValueTypeT<X>>;

template <class X>
concept SumByGroupArgument =
    (KeyedValueTraits<std::remove_cvref_t<X>>::kValid || kKeyedValueUnindexed<std::remove_cvref_t<X>>) &&
    AssignmentValue<KeyedValueTypeT<X>> && (!SetContainer<KeyedValueTypeT<X>> || kKeyedValueByReference<X>);

template <class X>
struct KeyedKeyOrVoid {
    using type = void;
};
template <class X>
    requires kKeyedValueIsArray<X>
struct KeyedKeyOrVoid<X> {
    using type = KeyedValueKeyT<X>;
};
template <class... Xs>
struct FirstKeyedKey {
    using type = void;
};
template <class X, class... Xs>
struct FirstKeyedKey<X, Xs...> {
    using type = std::conditional_t<kKeyedValueIsArray<X>, typename KeyedKeyOrVoid<X>::type,
                                    typename FirstKeyedKey<Xs...>::type>;
};
template <class... Xs>
using FirstKeyedKeyT = typename FirstKeyedKey<Xs...>::type;

template <class... Xs>
concept SumByKeyedForms =
    !std::is_void_v<FirstKeyedKeyT<Xs...>> && (KeyedValueArgument<Xs, FirstKeyedKeyT<Xs...>> && ...);

template <class... Xs>
std::size_t SumByKeyCount(const Xs&... xs) {
    std::optional<std::size_t> count;
    const auto take = [&](const auto& x) {
        const std::optional<std::size_t> size = KeyedValueSizeOf(x);
        if (!size.has_value()) return;
        if (count.has_value() && *count != *size) [[unlikely]] {
            throw nacre::util::Exception("SumBy の群の配列の大きさが値の配列のキー空間と一致しません。値 = " +
                                             std::to_string(*count) + " 群 = " + std::to_string(*size));
        }
        count = size;
    };
    (take(xs), ...);
    return count.value_or(0);
}

template <nacre::util::StrongIdType Group>
void CheckSumByGroupInRange(const Group group, const std::size_t extent) {
    if (!(group.ToIndex() < extent)) [[unlikely]] {
        throw nacre::util::Exception("SumBy の群が群のキー空間の範囲外です。group = " + group.ToString());
    }
}

template <class TableP>
void CheckConstGroupRange(const TableP& table, const std::size_t extent) {
    table.ForEachConstValue([extent](const auto& cell) {
        for (const auto g : GroupsOf(cell)) CheckSumByGroupInRange(g, extent);
    });
}

template <class T, class V, AssignmentValue... Gs>
struct SumByCore {
    static constexpr std::size_t kCellOutputs = 1;
    static constexpr std::size_t kGroupCount = sizeof...(Gs);
    static constexpr bool kSetGroups = (SetContainer<Gs> || ...);
    static_assert(!kSetGroups || kGroupCount == 1,
                  "集合値の群は群 1 つの SumBy で受けます (群の組の格子には置けません)。");
    using FirstGroup = AssignmentGroup<std::tuple_element_t<0, std::tuple<Gs...>>>;
    using work_types =
        std::conditional_t<kSetGroups, std::tuple<std::vector<FirstGroup>, std::vector<FirstGroup>>, std::tuple<>>;

    std::array<std::size_t, kGroupCount> strides;
    std::array<std::size_t, kGroupCount> extents;

    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        FullScan<true>(va, k, outs, works, block);
    }
    template <bool kCheckRange, class BlockKey, class Outs, class Works, class Block>
    void FullScan(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& dest = std::get<0>(outs)[k];
        using Cell = typename std::remove_cvref_t<decltype(dest)>::key_type;
        nacre::util::IdVector<Cell, WrappingSum<T>> acc(dest.size());
        for (const auto e : block.keys) {
            const auto& value = block.lookup.template Read<0>(va, e);
            ForEachCell<false, kCheckRange>(va, block.lookup, e, [&](const Cell cell) { acc[cell].Add(value); });
        }
        for (const Cell cell : dest.GetKeys()) {
            const T sum = acc[cell].Get();
            CheckFiniteResult(sum, "SumBy の集計結果");
            va.SetValue(dest[cell], sum);
        }
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        if (SelectionChanges::NeedsFullScanOf(va, block)) [[unlikely]] {
            FullScan<nacre::kIsDebug>(va, k, outs, works, block);
            return;
        }
        auto& dest = std::get<0>(outs)[k];
        TouchedCells<typename std::remove_cvref_t<decltype(dest)>::key_type> touched{};
        for (const auto e : block.TriggeredKeys(0, Block::kElemChannelCount)) {
            Transition(va, block.lookup, works, e, dest, touched);
        }
        if constexpr (nacre::kIsDebug) {
            for (const auto& [index, acc] : touched) CheckFiniteResult(acc.Get(), "SumBy の集計結果");
        }
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Build(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        FullScan<nacre::kIsDebug>(va, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Clear(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block&) const {
        Reset(va, k, outs, works);
    }
    template <class BlockKey, class Outs, class Works>
    void Reset(VarAccessor& va, const BlockKey k, Outs& outs, const Works&) const {
        auto& dest = std::get<0>(outs)[k];
        for (const auto cell : dest.GetKeys()) va.SetValue(dest[cell], T{});
    }

   private:
    struct NoTouchedCells {};
    template <class Cell>
    using TouchedCells =
        std::conditional_t<nacre::kIsDebug, std::unordered_map<std::size_t, WrappingSum<T>>, NoTouchedCells>;
    template <class Dest, class Cell, class Change, class Touched>
    static void AddToCell(VarAccessor& va, Dest& dest, const Cell cell, const Change& change,
                          [[maybe_unused]] Touched& touched) {
        if constexpr (nacre::kIsDebug) {
            auto it = touched.find(cell.ToIndex());
            if (it == touched.end())
                it = touched.emplace(cell.ToIndex(), WrappingSum<T>(va.GetValue(dest[cell]))).first;
            it->second.Add(change);
            va.SetValue(dest[cell], it->second.Wrapped());
        } else {
            WrappingSum<T> acc(va.GetValue(dest[cell]));
            acc.Add(change);
            va.SetValue(dest[cell], acc.Get());
        }
    }
    template <std::size_t I, bool kPrev, class Lookup, class Key>
    static decltype(auto) GroupValue(const VarAccessor& va, const Lookup& lookup, const Key e) {
        if constexpr (kPrev) {
            return lookup.template WrittenPrev<I + 1>(va, e);
        } else {
            return lookup.template WrittenCur<I + 1>(va, e);
        }
    }
    template <bool kPrev, bool kCheckRange, class Lookup, class Key, class Fn>
    void ForEachCell(const VarAccessor& va, const Lookup& lookup, const Key e, Fn&& fn) const {
        if constexpr (kGroupCount == 1) {
            const auto& group = GroupValue<0, kPrev>(va, lookup, e);
            for (const FirstGroup g : GroupsOf(group)) {
                if constexpr (kCheckRange) CheckSumByGroupInRange(g, extents[0]);
                fn(g);
            }
        } else {
            std::size_t index = 0;
            bool none = false;
            [&]<std::size_t... I>(std::index_sequence<I...>) {
                (Fold<I, kCheckRange>(index, none, GroupValue<I, kPrev>(va, lookup, e)), ...);
            }(std::make_index_sequence<kGroupCount>{});
            if (!none) fn(SumByCell::FromIndex(index));
        }
    }
    template <std::size_t I, bool kCheckRange, class G>
    void Fold(std::size_t& index, bool& none, const G& group) const {
        if constexpr (nacre::util::IsOptionalV<G>) {
            if (!group.has_value()) {
                none = true;
                return;
            }
            Fold<I, kCheckRange>(index, none, *group);
        } else {
            if constexpr (kCheckRange) CheckSumByGroupInRange(group, extents[I]);
            index += group.ToIndex() * strides[I];
        }
    }
    template <class Lookup, class Works, class Key, class Dest, class Touched>
    void Transition(VarAccessor& va, const Lookup& lookup, const Works& works, const Key e, Dest& dest,
                    Touched& touched) const {
        const auto& prev_value = lookup.template WrittenPrev<0>(va, e);
        const auto& cur_value = lookup.template WrittenCur<0>(va, e);
        if constexpr (kSetGroups) {
            auto& joined = va.MutateValue(std::get<0>(works));
            auto& left = va.MutateValue(std::get<1>(works));
            const auto& groups = lookup.template Read<1>(va, e);
            CollectNetMembershipChanges(groups, joined, left);
            if (!left.empty()) {
                const WrappingSum<T> leave = WrappingSum<T>::Transition(prev_value, V{});
                for (const FirstGroup g : left) AddToCell(va, dest, g, leave, touched);
            }
            for (const FirstGroup g : joined) AddToCell(va, dest, g, cur_value, touched);
            const WrappingSum<T> delta = WrappingSum<T>::Transition(prev_value, cur_value);
            if (delta.Wrapped() == T{}) return;
            for (const FirstGroup g : groups) {
                if (!std::binary_search(joined.begin(), joined.end(), g)) AddToCell(va, dest, g, delta, touched);
            }
        } else {
            static_cast<void>(works);
            using Cell = typename std::remove_cvref_t<Dest>::key_type;
            std::optional<Cell> prev_cell;
            std::optional<Cell> cur_cell;
            ForEachCell<true, false>(va, lookup, e, [&](const Cell cell) { prev_cell = cell; });
            ForEachCell<false, nacre::kIsDebug>(va, lookup, e, [&](const Cell cell) { cur_cell = cell; });
            if (prev_cell == cur_cell) {
                if (cur_cell.has_value()) {
                    AddToCell(va, dest, *cur_cell, WrappingSum<T>::Transition(prev_value, cur_value), touched);
                }
                return;
            }
            if (prev_cell.has_value()) {
                AddToCell(va, dest, *prev_cell, WrappingSum<T>::Transition(prev_value, V{}), touched);
            }
            if (cur_cell.has_value()) AddToCell(va, dest, *cur_cell, cur_value, touched);
        }
    }
};

template <class T, class G, class... Rest>
auto NestCells(const nacre::util::IdVector<SumByCell, Var<T>>& flat, const std::size_t* extents,
               std::size_t& next) {
    if constexpr (sizeof...(Rest) == 0) {
        nacre::util::IdVector<G, Var<T>> out;
        for (std::size_t i = 0; i < extents[0]; ++i) out.push_back(flat[SumByCell(next++)]);
        return out;
    } else {
        using Inner = decltype(NestCells<T, Rest...>(flat, extents + 1, next));
        nacre::util::IdVector<G, Inner> out;
        for (std::size_t i = 0; i < extents[0]; ++i) out.push_back(NestCells<T, Rest...>(flat, extents + 1, next));
        return out;
    }
}

template <SumByValueArgument E, SumByGroupArgument G1, SumByGroupArgument... Gs>
    requires SumByKeyedForms<E, G1, Gs...>
auto RegisterSumBy(Model& model, const E& values, const G1& g1, const Gs&... gs) {
    using Key = FirstKeyedKeyT<E, G1, Gs...>;
    using V = KeyedValueTypeT<E>;
    using T = nacre::util::UnwrapOptionalT<V>;
    using Core = SumByCore<T, V, KeyedValueTypeT<G1>, KeyedValueTypeT<Gs>...>;
    constexpr std::size_t kCount = 1 + sizeof...(Gs);
    const std::size_t key_count = SumByKeyCount(values, g1, gs...);
    const std::array<std::size_t, kCount> extents{model.GetKeySpace<AssignmentGroup<KeyedValueTypeT<G1>>>().size(),
                                                  model.GetKeySpace<AssignmentGroup<KeyedValueTypeT<Gs>>>().size()...};
    std::array<std::size_t, kCount> strides{};
    std::size_t cell_count = 1;
    for (std::size_t i = kCount; i > 0; --i) {
        if (extents[i - 1] == 0) [[unlikely]] {
            throw nacre::util::Exception("SumBy の群のキー空間が空です。");
        }
        strides[i - 1] = cell_count;
        cell_count *= extents[i - 1];
    }
    auto table = MakeTableBundle<Key>(KeyedValueTableOf<Key>(model, values, key_count),
                                      KeyedValueTableOf<Key>(model, g1, key_count),
                                      KeyedValueTableOf<Key>(model, gs, key_count)...);
    [&]<std::size_t... I>(std::index_sequence<I...>) {
        (CheckConstGroupRange(std::get<I + 1>(table.parts), extents[I]), ...);
    }(std::make_index_sequence<kCount>{});
    std::vector<Key> keys;
    keys.reserve(key_count);
    for (std::size_t i = 0; i < key_count; ++i) keys.push_back(Key::FromIndex(i));
    auto selection = MakeSelection(std::move(table), ConstKeys<Key>(std::move(keys), Issuer::Internal()));
    const Core core{strides, extents};
    if constexpr (kCount == 1) {
        using Group = AssignmentGroup<KeyedValueTypeT<G1>>;
        return LiftSelectionAs(model, "sum_by", std::move(selection), ArrayOutput<Group, T>{extents[0]}, core,
                               std::tuple{}, extents[0]);
    } else {
        const auto flat = [&]<std::size_t... I>(std::index_sequence<I...>) {
            return LiftSelectionAs(model, "sum_by", std::move(selection),
                                   ArrayOutput<SumByCell, T>{.extent = cell_count, .intermediate = true}, core,
                                   std::tuple{}, extents[I]...);
        }(std::make_index_sequence<kCount>{});
        std::size_t next = 0;
        return IssueOutputArray(
            model, NestCells<T, AssignmentGroup<KeyedValueTypeT<G1>>, AssignmentGroup<KeyedValueTypeT<Gs>>...>(
                       VarsOf(flat), extents.data(), next));
    }
}

}  // namespace detail

/**
 * @brief 値を群ごと (群が 2 つ以上なら群の組のセルごと) に合計する派生変数群を 1 ノードで差分維持する (scatter-add)。
 *
 * `SumBy(model, size_rows[t][assigns[t]], assigns[t])` のように、要素 k の値 `f_k` を `groups[k]` の群へ集め、
 * 群ごとの合計 `result[g] = Σ_{k : groups[k] == g} f_k` を維持する。
 * 値は要素 k で引き、群の値では引かない: `w[assigns[t]]` が表を群の値 `assigns[k]` で引くのに対し、
 * `SumBy(model, w[t], assigns[t])` は `w[k]` を群 `assigns[k]` へ集める。群の値で引いた値を集めるなら、値に
 * `表[割当[t]]` を渡す (上の例)。
 *
 * 添字付きの式の値と群は中間の変数を作らない。単一の形 (変数 `Var<U>`・定数 `Const<U>`・生の値・スカラーの式
 * `x[k]`) は全要素へ配る。値が「無」の要素は寄与せず、群が「無」の要素はどの群にも寄与しない。群が集合
 * (`Set<Group>` / `PartitionSet<Group>`) の要素は含む全ての群へ寄与する。
 * 全要素へ配る定数と生の値は、同じ値の定数配列の葉を渡したのと同じ結果になる
 * (`SumBy(model, 1, groups[t])` は群ごとの件数、`SumBy(model, v, groups[t])` は v × 件数)。
 *
 * 群が 2 つ以上なら、要素 k の値を群の組 `(g1[k], ..., gN[k])` のセルへ集め、`result[a1]...[aN]` を群の順の入れ子の
 * 変数配列で返す (部屋 × 時限の件数 `SumBy(model, 1, room, slot)`。`load[room][slot]` / `load[room_of[t]][slot_of[t]]`
 * と添字でそのまま引ける)。いずれかの群が「無」の要素はどのセルにも寄与しない。
 *
 * @return 群 1 つなら群ごとの合計を保持する変数群 (`VarArray<Group, T>`。要素数は Group のキー空間サイズ)、2 つ以上なら
 *   セルごとの合計を保持する変数の N 次元の表 (`IdVector<Group1, IdVector<Group2, ..., Var<T>>>`)。
 * @pre `T{}` が加法単位元であること (要素を持たない群の合計は `T{}` になる)。
 * @throws nacre::util::Exception
 * 登録時に、キーを持つ形の要素数が一致しない、配列・定数が未発行か別モデルで発行された、定数の群 (全要素へ配る
 *   生の値を含む) がキー空間の範囲外、群の式のキーのリテラルがキー空間の範囲外、またはいずれかの群のキー空間が未宣言か
 *   空の場合。初回の伝播 (Create / ImportSolution の全構築) で、変数・式の群がキー空間の範囲外の場合 (群が 2 つ以上なら
 *   軸ごとに、その軸の群のキー空間で検査する。他の群が「無」の要素でも有値の群は検査する。Release でも検査する)。
 *   Debug ビルドでは評価時 (初回と差分の伝播) に、式の契約違反、群の合計が整数の値型に収まらないこと・浮動小数の
 *   非有限を検出した場合 (途中の和は値型を超えてよい)。差分の伝播で群が範囲外の場合 (群が 2 つ以上なら軸ごと)。
 * @complexity 初回 O(N × 式ノード数 + Π|Group_i|)、差分更新 O(Σ|書かれた要素| × 式ノード数)。集合の群は書かれた要素
 *   ごとに操作履歴の整列 O(|操作| log |操作|) と含む群の数を足す。全要素へ配る変数と式のスカラーの葉が変化した
 *   伝播は O(N × 式ノード数 + Π|Group_i|)。
 *   想定規模は配列の大きさ N = 10〜10⁵ (典型 10³)、群の数 |Group| = 1〜10³ (典型 10〜10²) でセル数 Π|Group_i| ≤ 10⁶、
 *   書かれた要素の数 1〜N (典型は数件、伝播の下流では多数)、葉の数 1〜8 (典型 1〜2)。
 * @note 浮動小数点 T の差分更新は `Sum` と同じく加減算の累積で、全再計算との厳密一致は保証されない。
 */
template <detail::SumByValueArgument E, detail::SumByGroupArgument G1, detail::SumByGroupArgument... Gs>
    requires detail::SumByKeyedForms<E, G1, Gs...>
auto SumBy(Model& model, const E& values, const G1& g1, const Gs&... gs) {
    return detail::RegisterSumBy(model, values, g1, gs...);
}

/**
 * @brief 添字付きの式 (要素ごとの式) の全キーにわたる最大値を 1 ノードで差分維持する。
 *
 * `Max(model, arrival[t] - due[t])` のように、配列を添字で引いた葉・スカラー定数・スカラー変数 (ブロードキャスト)
 * を組み合わせた式の値の最大値を保つ。値型が optional の式は、有値が無ければ (空の配列を含む)
 * nullopt を返す。
 * @throws nacre::util::Exception 配列の大きさが一致しない場合、印 (`MaybeEmpty`) の無い非 optional の式の
 *   配列が空の場合 (空には値が無い)、式の定数が別モデルで発行された場合、式のキーのリテラルが宣言済みのキー空間の
 *   範囲外の場合 (登録時。Release でも)。
 *   また Debug ビルドでは評価時に、式の契約違反と非有限の評価値を検出した場合。
 * @complexity 初回 O(N × 式ノード数)、差分更新は通常 O(Σ|変更キー| × 式ノード数)、最悪 O(N × 式ノード数)。
 *   想定規模は配列の大きさ N = 10〜10⁵ (典型 10³)、変更キー数 1〜N (典型は数件、伝播の下流では多数)、
 *   葉の数 1〜8 (典型 1〜2)。
 */
template <IndexedExpr E>
    requires detail::OrderedLeafValue<typename E::value_type>
Var<detail::IndexedExtremumValueT<E>> Max(Model& model, const E& expr) {
    return detail::IndexedExtremumImpl<true>(model, expr).first;
}

/**
 * @brief 添字付きの式の値が最大となるキーを 1 ノードで差分維持する。同値が複数あるときは最小キーを返す。
 *
 * 返すのは配列のキー k である。`ArgMax(model, w[assigns[t]])` でも、表のキー (assigns[k] の値) ではなく
 * 値が最大の要素 k を返す。空の扱いは添字付きの式の `Max` と同じ。
 * @throws nacre::util::Exception 添字付きの式の `Max` に準ずる。
 * @complexity 添字付きの式の `Max` に準ずる。
 */
template <IndexedExpr E>
    requires detail::OrderedLeafValue<typename E::value_type>
auto ArgMax(Model& model, const E& expr) {
    return detail::IndexedExtremumImpl<true>(model, expr).second;
}

/**
 * @brief 添字付きの式 (要素ごとの式) の全キーにわたる最小値を 1 ノードで差分維持する。
 *
 * 空の扱いは添字付きの式の `Max` と同じ。
 * @throws nacre::util::Exception 添字付きの式の `Max` に準ずる。
 * @complexity 添字付きの式の `Max` に準ずる。
 */
template <IndexedExpr E>
    requires detail::OrderedLeafValue<typename E::value_type>
Var<detail::IndexedExtremumValueT<E>> Min(Model& model, const E& expr) {
    return detail::IndexedExtremumImpl<false>(model, expr).first;
}

/**
 * @brief 添字付きの式の値が最小となるキーを 1 ノードで差分維持する。同値が複数あるときは最小キーを返す。
 *
 * 返すのは配列のキー k である。`ArgMin(model, w[assigns[t]])` でも、表のキー (assigns[k] の値) ではなく
 * 値が最小の要素 k を返す。空の扱いは添字付きの式の `Max` と同じ。
 * @throws nacre::util::Exception 添字付きの式の `Max` に準ずる。
 * @complexity 添字付きの式の `Max` に準ずる。
 */
template <IndexedExpr E>
    requires detail::OrderedLeafValue<typename E::value_type>
auto ArgMin(Model& model, const E& expr) {
    return detail::IndexedExtremumImpl<false>(model, expr).second;
}

/**
 * @brief 添字付きの式 (要素ごとの式) の全キーにわたる平均値を差分維持する。
 *
 * 添字付きの式の `Sum` を、非 optional の式は要素数で、optional 値の式は有値の要素数で割る。有値が無い optional
 * 値の式と、要素数 0 の印 (`MaybeEmpty`) 付きの式は nullopt を返す。
 * @return optional 値の式と印の付いた式なら `Var<std::optional<double>>`、他は `Var<double>`。
 * @throws nacre::util::Exception 添字付きの式の `Sum` に準ずる。また印 (`MaybeEmpty`) の無い非 optional の式の
 *   配列が空の場合 (空には値が無い)、Debug ビルドでは評価時に、整数の和や有値の要素数が double で正確に表せない
 *   (2^53 を超える) 場合 (`Cast` の検査)。
 * @complexity 添字付きの式の `Sum` に準ずる (除算の式のノードは評価 O(1))。
 */
template <IndexedExpr E>
    requires detail::SummableLeafValue<typename E::value_type>
auto Average(Model& model, const E& expr) {
    const std::size_t size = detail::BindIndexedExpr(model, expr).size;
    detail::ThrowIfEmptyWithoutValue<detail::IndexedLayout<E>>(size, "Average");
    const auto sum_var = Sum(model, expr);
    if constexpr (nacre::util::IsOptionalV<typename E::value_type>) {
        const auto present = Sum(model, If(HasValue(expr), std::int64_t{1}, std::int64_t{0}));
        return ToVar(model, If(present > std::int64_t{0}, Cast<double>(sum_var) / Cast<double>(present), std::nullopt));
    } else if constexpr (detail::kMayBeEmptyV<E>) {
        const auto divisor = static_cast<double>(std::max<std::size_t>(size, 1));
        return ToVar(model, If(size > 0, Cast<double>(sum_var) / divisor, std::nullopt));
    } else {
        return ToVar(model, Cast<double>(sum_var) / static_cast<double>(size));
    }
}

/**
 * @brief 合計を差分更新する不変量ノードを登録する。
 *
 * 値型の要件は添字付きの式の `Sum` と同じ。
 * @throws nacre::util::Exception 添字付きの式の `Sum` に準ずる。array が既定構築した未発行の配列の場合も。
 * @complexity 配列版に準ずる (式ノード数は 1)。
 */
template <ArrayOperand F>
    requires detail::SummableLeafValue<detail::LeafValueT<F>>
auto Sum(Model& model, const F& array) {
    return Sum(model, detail::WrapOperand(array));
}

/**
 * @brief 最大値を差分更新する不変量ノードを登録する。
 *
 * 振る舞いは添字付きの式の `Max` と同じ。
 * @throws nacre::util::Exception 添字付きの式の `Max` に準ずる。array が既定構築した未発行の配列の場合も。
 * @complexity 配列版に準ずる (式ノード数は 1)。
 */
template <ArrayOperand F>
    requires detail::OrderedLeafValue<detail::LeafValueT<F>>
auto Max(Model& model, const F& array) {
    return Max(model, detail::WrapOperand(array));
}

/**
 * @brief 最大値を取るキーを差分更新する不変量ノードを登録する。
 *
 * 振る舞いは添字付きの式の `ArgMax` と同じ。同値が複数あるときは最小のキー。
 * @throws nacre::util::Exception 添字付きの式の `Max` に準ずる。array が既定構築した未発行の配列の場合も。
 * @complexity 添字付きの式の `Max` に準ずる (式ノード数は 1)。
 */
template <ArrayOperand F>
    requires detail::OrderedLeafValue<detail::LeafValueT<F>>
auto ArgMax(Model& model, const F& array) {
    return ArgMax(model, detail::WrapOperand(array));
}

/**
 * @brief 最小値を差分更新する不変量ノードを登録する。
 *
 * 振る舞いは添字付きの式の `Min` と同じ。
 * @throws nacre::util::Exception 添字付きの式の `Max` に準ずる。array が既定構築した未発行の配列の場合も。
 * @complexity 添字付きの式の `Max` に準ずる (式ノード数は 1)。
 */
template <ArrayOperand F>
    requires detail::OrderedLeafValue<detail::LeafValueT<F>>
auto Min(Model& model, const F& array) {
    return Min(model, detail::WrapOperand(array));
}

/**
 * @brief 最小値を取るキーを差分更新する不変量ノードを登録する。
 *
 * 振る舞いは添字付きの式の `ArgMin` と同じ。同値が複数あるときは最小のキー。
 * @throws nacre::util::Exception 添字付きの式の `Max` に準ずる。array が既定構築した未発行の配列の場合も。
 * @complexity 添字付きの式の `Max` に準ずる (式ノード数は 1)。
 */
template <ArrayOperand F>
    requires detail::OrderedLeafValue<detail::LeafValueT<F>>
auto ArgMin(Model& model, const F& array) {
    return ArgMin(model, detail::WrapOperand(array));
}

/**
 * @brief 平均値を計算する不変量ノードを登録する。
 *
 * 振る舞いは添字付きの式の `Average` と同じ。
 * @throws nacre::util::Exception 添字付きの式の `Average` に準ずる。array が既定構築した未発行の配列の場合も。
 * @complexity 添字付きの式の `Sum` に準ずる (除算の式のノードは評価 O(1))。
 */
template <ArrayOperand F>
    requires detail::SummableLeafValue<detail::LeafValueT<F>>
auto Average(Model& model, const F& array) {
    return Average(model, detail::WrapOperand(array));
}

namespace detail {

struct PresentAsOne {
    template <class V>
    std::int64_t operator()(const V& v) const noexcept {
        if constexpr (nacre::util::IsOptionalV<V>) {
            return v.has_value() ? 1 : 0;
        } else {
            return 1;
        }
    }
};

template <class Key, class Value, class Term = IdentityFn>
struct SelectionSum {
    using Acc = nacre::util::UnwrapOptionalT<std::remove_cvref_t<decltype(Term{}(std::declval<const Value&>()))>>;

    template <class Source>
    static void FullScan(VarAccessor& va, const Source& source, const VarWriteRef<Acc>& sum_ref) {
        WrappingSum<Acc> acc;
        for (const auto& [key, ref] : source) acc.Add(Term{}(va.GetValue(ref)));
        const Acc sum = acc.Get();
        CheckFiniteResult(sum, "Sum の集計結果");
        va.SetValue(sum_ref, sum);
    }

    template <class Source>
    static void Update(VarAccessor& va, const Source& source, const VarWriteRef<Acc>& sum_ref) {
        using Changes = SelectionChanges;
        WrappingSum<Acc> acc(va.GetValue(sum_ref));
        Changes::ForEachTransitionOf(
            va, source, [&](const Key, const Value& prev, const Value& cur) { acc.Apply(Term{}(prev), Term{}(cur)); });
        Changes::ForEachChurnedOf(
            source, [&](const Key key) { acc.Add(Term{}(Changes::CurOf(va, source, key))); },
            [&](const Key key) { acc.Sub(Term{}(Changes::CurOf(va, source, key))); });
        const Acc sum = acc.Get();
        CheckFiniteResult(sum, "Sum の集計結果");
        va.SetValue(sum_ref, sum);
    }
};

template <class Term, class InSel>
auto RegisterSelectionSum(Model& model, const char* const label, const InSel& in_selection) {
    using S = std::remove_cvref_t<std::tuple_element_t<0, decltype(in_selection.tuple_)>>;
    using Impl = SelectionSum<typename S::key_type, detail::SelectedValueT<S>, Term>;
    using Acc = typename Impl::Acc;
    const InvariantKey key = detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel(label), in_selection);
    const bool already_built = detail::DerivedKeyAccess::HasVar<Acc>(model, key);
    Var<Acc> sum_var = detail::DerivedKeyAccess::GetOrAddDerivedVar<Acc>(model, key);
    if (already_built) return sum_var;

    model.GetOrAddInvariant(
        detail::LibraryLabel(label), in_selection, Out(sum_var), Work(),
        [](VarAccessor& va, PropagationMode mode, const auto& inputs, auto& output_refs, const auto&) {
            const auto& source = std::get<0>(inputs);
            auto& [sum_ref] = output_refs;
            if (mode == PropagationMode::Full || SelectionChanges::NeedsFullScanOf(va, source)) [[unlikely]] {
                Impl::FullScan(va, source, sum_ref);
                return;
            }
            Impl::Update(va, source, sum_ref);
        });

    return sum_var;
}

template <class Impl>
struct SelectionSumArrayCore {
    static constexpr std::size_t kCellOutputs = 1;

    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        Impl::FullScan(va, block, std::get<0>(outs)[k]);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        Impl::Update(va, block, std::get<0>(outs)[k]);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Build(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Full(va, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Clear(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block&) const {
        Reset(va, k, outs, works);
    }
    template <class BlockKey, class Outs, class Works>
    void Reset(VarAccessor& va, const BlockKey k, Outs& outs, const Works&) const {
        va.SetValue(std::get<0>(outs)[k], typename Impl::Acc{});
    }
};

template <class Term, class InSel>
auto RegisterSelectionArraySum(Model& model, const char* const label, const InSel& in_selection,
                               const std::size_t block_count) {
    using S = std::remove_cvref_t<std::tuple_element_t<0, decltype(in_selection.tuple_)>>;
    using BlockKey = typename S::block_key_type;
    using Impl = SelectionSum<typename S::key_type, detail::SelectedValueT<S>, Term>;
    using Acc = typename Impl::Acc;
    const InvariantKey key = detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel(label), in_selection);
    return std::get<0>(RegisterLiftedArray<BlockKey>(model, label, in_selection, block_count,
                                                     SelectionSumArrayCore<Impl>{}, std::tuple{LiftedOutput<Acc>{key}},
                                                     std::tuple{}));
}

}  // namespace detail

/**
 * @brief キー集合で選んだ表の値の合計を計算する不変量ノードを登録する。
 *
 * result = Σ table[k] for k ∈ keys。
 * @pre `Value{}` が加法単位元 (ゼロ) であること。
 * @post キー集合が空のとき出力は `Value{}` となる。差分更新パス通過後に Erase で空集合へ到達した場合、
 *   浮動小数点 Value では累積誤差により near-zero となる (`double==` 比較同様の注意事項)。整数では常に厳密一致。
 * @throws nacre::util::Exception 登録時、添字付きの式の束縛検査に失敗した場合。Debug ビルドでは評価時に、
 *   キーが表の範囲外の場合、総和が整数の値型に収まらない場合 (途中の和は値型を超えてよい)、または浮動小数の
 *   集計結果が非有限となる場合に送出する。
 * @complexity 初回 O(|keys|)、差分更新 O(|ops| + |トリガ| log |keys|) (定数表は |トリガ| = 0)。
 *   添字付きの式のスカラーの葉が変化した伝播は全走査 O(|keys|)。変数表・添字付きの式の購読更新は
 *   初回 O(|keys|)、差分更新 O(|ops|)。
 *   想定規模は |keys| = 1〜10⁵ (典型 10³)、|ops| と |トリガ| は 1〜|keys| (典型は数件、伝播の下流では多数)。
 * @note 浮動小数点 Value では差分更新が `(新 - 旧)` 加算を累積するため全再計算との厳密一致は保証されない。
 */
template <Selection S>
    requires detail::SummableLeafValue<detail::SelectedValueT<S>>
Var<nacre::util::UnwrapOptionalT<detail::SelectedValueT<S>>> Sum(Model& model, S selection) {
    return detail::RegisterSelectionSum<detail::IdentityFn>(model, "sum",
                                                            In(detail::InternKeyed(model, std::move(selection))));
}

/**
 * @brief 選択の配列について、ブロックごとのキー集合で選んだ表の値の合計を 1 ノードで計算する不変量ノードを登録する。
 *
 * `result[k] = Σ table[e] for e ∈ S_k` (S_k はブロック k のキー集合)。
 * @return 選択の配列のブロックと同じキー空間の配列。束縛が動く配列 (`xs[a[t]]` など) はセルの出力への参照
 *   `CellRefArray`。
 * @pre `Value{}` が加法単位元であること (空のブロックの合計は `Value{}`)。
 * @throws nacre::util::Exception 登録時、添字付きの式の束縛検査に失敗した場合。Debug ビルドでは評価時に、キーが表の
 *   範囲外、総和が整数の値型に収まらないこと (途中の和は値型を超えてよい)、浮動小数の集計結果の非有限で送出する。
 * @complexity 初回 O(Σ_k |S_k|)、差分更新 O(|トリガ| + |対象ブロック| log |対象ブロック| + Σ_{対象 k} |ops_k|)
 *   (対象 k は所属が変わったブロックと値が書かれた要素のブロック)。添字付きの式のスカラーの葉が変化した伝播は
 *   全ブロックの全走査。
 *   想定規模はブロック数 K = 1〜10³ (典型 10〜10²)、|S_k| = 1〜10⁵ (典型 10〜10²)、
 *   |トリガ| と |ops_k| は 1〜|S_k| (典型は数件、伝播の下流では多数)、対象ブロック数 1〜K (典型 数件)。
 */
template <SelectionArray S>
    requires detail::SummableLeafValue<detail::SelectedValueT<S>>
auto Sum(Model& model, S selection) {
    const std::size_t block_count = selection.keys.Count();
    return detail::RegisterSelectionArraySum<detail::IdentityFn>(
        model, "sum", In(detail::InternKeyed(model, std::move(selection))), block_count);
}

namespace detail {

template <bool IsMax, Selection S>
std::pair<Var<std::optional<nacre::util::UnwrapOptionalT<detail::SelectedValueT<S>>>>,
          Var<std::optional<typename S::key_type>>>
SelectedExtremum(Model& model, S selection) {
    using Key = typename S::key_type;
    using Value = detail::SelectedValueT<S>;

    const auto in_selection = In(detail::InternKeyed(model, std::move(selection)));
    return RegisterExtremum<IsMax>(
        model, detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel(IsMax ? "max" : "min"), in_selection),
        detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel(IsMax ? "argmax" : "argmin"), in_selection),
        in_selection, SelectionExtremumSource<Key, Value>{});
}

template <bool IsMax, SelectionArray S>
auto SelectedExtremumArray(Model& model, S selection) {
    using BlockKey = typename S::block_key_type;
    using Key = typename S::key_type;
    using Value = detail::SelectedValueT<S>;
    const std::size_t block_count = selection.keys.Count();
    const auto in_selection = In(detail::InternKeyed(model, std::move(selection)));
    return RegisterExtremumArray<IsMax, BlockKey, Key, Value>(
        model, detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel(IsMax ? "max" : "min"), in_selection),
        detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel(IsMax ? "argmax" : "argmin"), in_selection),
        in_selection, block_count);
}

}  // namespace detail

/**
 * @brief キー集合で選んだ表の値の最大値を計算する不変量ノードを登録する。
 *
 * @return 空集合時は std::nullopt。
 * @throws nacre::util::Exception 登録時、添字付きの式の束縛検査に失敗した場合。Debug ビルドでは評価時に、
 *   キーが表の範囲外の場合に送出する。
 * @complexity 初回 O(|keys|)、差分更新 O(|ops| + |トリガ| log |keys|) (定数表は |トリガ| = 0)、極値を担うキーが劣化
 *   または離脱し delta 内に厳密な改善が無いときは全走査 O(|keys|)。変数表・添字付きの式は購読更新が初回 O(|keys|)、
 *   差分更新 O(|ops|)。
 *   想定規模は |keys| = 1〜10⁵ (典型 10³)、|ops| と |トリガ| は 1〜|keys| (典型は数件、伝播の下流では多数)。
 */
template <Selection S>
    requires detail::OrderedLeafValue<detail::SelectedValueT<S>>
Var<std::optional<nacre::util::UnwrapOptionalT<detail::SelectedValueT<S>>>> Max(Model& model, S selection) {
    return detail::SelectedExtremum<true>(model, std::move(selection)).first;
}

/**
 * @brief キー集合で選んだ表の値の最大値を取るキーを計算する不変量ノードを登録する。
 *
 * 同値が複数あるときは最小のキー。
 * 返すのは表のキー (キー集合の要素) である。
 * @return 空集合時は std::nullopt。
 * @throws nacre::util::Exception 選択版 `Max` に準ずる。
 * @complexity 選択版 `Max` に準ずる。
 */
template <Selection S>
    requires detail::OrderedLeafValue<detail::SelectedValueT<S>>
Var<std::optional<typename S::key_type>> ArgMax(Model& model, S selection) {
    return detail::SelectedExtremum<true>(model, std::move(selection)).second;
}

/**
 * @brief キー集合で選んだ表の値の最小値を計算する不変量ノードを登録する。
 *
 * @return 空集合時は std::nullopt。
 * @throws nacre::util::Exception 選択版 `Max` に準ずる。
 * @complexity 選択版 `Max` に準ずる。
 */
template <Selection S>
    requires detail::OrderedLeafValue<detail::SelectedValueT<S>>
Var<std::optional<nacre::util::UnwrapOptionalT<detail::SelectedValueT<S>>>> Min(Model& model, S selection) {
    return detail::SelectedExtremum<false>(model, std::move(selection)).first;
}

/**
 * @brief キー集合で選んだ表の値の最小値を取るキーを計算する不変量ノードを登録する。
 *
 * 同値が複数あるときは最小のキー。
 * 返すのは表のキー (キー集合の要素) である。
 * @return 空集合時は std::nullopt。
 * @throws nacre::util::Exception 選択版 `Min` に準ずる。
 * @complexity 選択版 `Max` に準ずる。
 */
template <Selection S>
    requires detail::OrderedLeafValue<detail::SelectedValueT<S>>
Var<std::optional<typename S::key_type>> ArgMin(Model& model, S selection) {
    return detail::SelectedExtremum<false>(model, std::move(selection)).second;
}

/**
 * @brief 選択の配列について、ブロックごとのキー集合で選んだ表の値の最大値を 1 ノードで計算する不変量ノードを登録する。
 *
 * `result[k]` はブロック k の最大値で、空のブロックは std::nullopt。
 * @return 選択の配列のブロックと同じキー空間の配列。束縛が動く配列 (`xs[a[t]]` など) はセルの出力への参照
 *   `CellRefArray`。
 * @throws nacre::util::Exception 登録時、添字付きの式の束縛検査に失敗した場合。Debug ビルドでは評価時に、キーが表の
 *   範囲外の場合。
 * @complexity 初回 O(Σ_k |S_k|)、差分更新 O(|トリガ| + |対象ブロック| log |対象ブロック| + Σ_{対象 k} |ops_k|)、
 *   極値を担う要素が劣化または離脱し delta 内に厳密な改善が無いブロックは全走査 O(|S_k|)。
 *   想定規模はブロック数 K = 1〜10³ (典型 10〜10²)、|S_k| = 1〜10⁵ (典型 10〜10²)、
 *   |トリガ| と |ops_k| は 1〜|S_k| (典型は数件、伝播の下流では多数)、対象ブロック数 1〜K (典型 数件)。
 */
template <SelectionArray S>
    requires detail::OrderedLeafValue<detail::SelectedValueT<S>>
auto Max(Model& model, S selection) {
    return detail::SelectedExtremumArray<true>(model, std::move(selection)).first;
}

/**
 * @brief 選択の配列について、ブロックごとの最大値を取るキーを 1 ノードで計算する不変量ノードを登録する。
 *
 * 同値が複数あるときは最小のキー。空のブロックは std::nullopt。
 * @return 束縛が動く配列 (`xs[a[t]]` など) はセルの出力への参照 `CellRefArray`。
 * @throws nacre::util::Exception 選択の配列版 `Max` に準ずる。
 * @complexity 選択の配列版 `Max` に準ずる。
 */
template <SelectionArray S>
    requires detail::OrderedLeafValue<detail::SelectedValueT<S>>
auto ArgMax(Model& model, S selection) {
    return detail::SelectedExtremumArray<true>(model, std::move(selection)).second;
}

/**
 * @brief 選択の配列について、ブロックごとのキー集合で選んだ表の値の最小値を 1 ノードで計算する不変量ノードを登録する。
 *
 * `result[k]` はブロック k の最小値で、空のブロックは std::nullopt。
 * @return 選択の配列のブロックと同じキー空間の配列。束縛が動く配列 (`xs[a[t]]` など) はセルの出力への参照
 *   `CellRefArray`。
 * @throws nacre::util::Exception 選択の配列版 `Max` に準ずる。
 * @complexity 選択の配列版 `Max` に準ずる。
 */
template <SelectionArray S>
    requires detail::OrderedLeafValue<detail::SelectedValueT<S>>
auto Min(Model& model, S selection) {
    return detail::SelectedExtremumArray<false>(model, std::move(selection)).first;
}

/**
 * @brief 選択の配列について、ブロックごとの最小値を取るキーを 1 ノードで計算する不変量ノードを登録する。
 *
 * 同値が複数あるときは最小のキー。空のブロックは std::nullopt。
 * @return 束縛が動く配列 (`xs[a[t]]` など) はセルの出力への参照 `CellRefArray`。
 * @throws nacre::util::Exception 選択の配列版 `Max` に準ずる。
 * @complexity 選択の配列版 `Max` に準ずる。
 */
template <SelectionArray S>
    requires detail::OrderedLeafValue<detail::SelectedValueT<S>>
auto ArgMin(Model& model, S selection) {
    return detail::SelectedExtremumArray<false>(model, std::move(selection)).second;
}

/**
 * @brief キー集合で選んだ表の値の平均値を計算する不変量ノードを登録する。
 *
 * 合計をキーの数 (optional 値の表は選択中の有値数) で割った値。空集合時は「無」を `std::nullopt` で返す。
 * @throws nacre::util::Exception 選択の `Sum` に準ずる。また Debug ビルドでは評価時に、整数の和や分母が double で
 *   正確に表せない (2^53 を超える) 場合 (`Cast` の検査)。
 * @complexity 選択の `Sum` に準ずる (キーの数と除算の式のノードは評価 O(1))。
 */
template <Selection S>
    requires detail::SummableLeafValue<detail::SelectedValueT<S>>
Var<std::optional<double>> Average(Model& model, S selection) {
    const auto in_selection = In(detail::InternKeyed(model, std::move(selection)));
    const auto& bound = std::get<0>(in_selection.tuple_);
    const auto sum_var = detail::RegisterSelectionSum<detail::IdentityFn>(model, "sum", in_selection);
    const Var<std::int64_t> size_var = [&] {
        if constexpr (nacre::util::IsOptionalV<detail::SelectedValueT<S>>) {
            return detail::RegisterSelectionSum<detail::PresentAsOne>(model, "present_count", in_selection);
        } else {
            return detail::SelectionCount(model, bound);
        }
    }();

    return ToVar(model, If(size_var > std::int64_t{0}, Cast<double>(sum_var) / Cast<double>(size_var), std::nullopt));
}

/**
 * @brief 選択の配列について、ブロックごとのキー集合で選んだ表の値の平均値を計算する不変量ノードを登録する。
 *
 * ブロックごとの合計をキーの数 (optional 値の表は有値数) で割った値。空のブロックは `std::nullopt`。
 * @throws nacre::util::Exception 選択の配列の `Sum` に準ずる。また Debug ビルドでは評価時に、整数の和や分母が
 *   double で正確に表せない (2^53 を超える) 場合 (`Cast` の検査)。
 * @complexity 選択の配列の `Sum` に準ずる (キーの数と割り算の式のノードは書かれたブロックごとに O(1))。
 */
template <SelectionArray S>
    requires detail::SummableLeafValue<detail::SelectedValueT<S>>
VarArray<typename S::block_key_type, std::optional<double>> Average(Model& model, S selection) {
    using BlockKey = typename S::block_key_type;
    const std::size_t block_count = selection.keys.Count();
    const auto in_selection = In(detail::InternKeyed(model, std::move(selection)));
    const auto& bound = std::get<0>(in_selection.tuple_);
    const auto sum_vars =
        detail::RegisterSelectionArraySum<detail::IdentityFn>(model, "sum", in_selection, block_count);
    const auto size_vars = [&] {
        if constexpr (nacre::util::IsOptionalV<detail::SelectedValueT<S>>) {
            return detail::RegisterSelectionArraySum<detail::PresentAsOne>(model, "present_count", in_selection,
                                                                           block_count);
        } else {
            return detail::SelectionCount(model, bound);
        }
    }();
    const auto b = model.Each<BlockKey>();
    return detail::IndexedToVar(model, If(size_vars[b] > std::int64_t{0},
                                          Cast<double>(sum_vars[b]) / Cast<double>(size_vars[b]), std::nullopt));
}

namespace detail {

struct IgnoreDistinctItems {
    template <class T>
    void Born(const T&) const {}
    template <class T>
    void Died(const T&) const {}
};

template <class T>
struct CollectDistinctItems {
    std::vector<T>& born;

    void Born(const T& value) const { born.push_back(value); }
    void Died(const T&) const {}
};

template <nacre::util::StrongIdType T>
struct CollectNetItems {
    NetTouches<T>& net;

    void Born(const T& value) const { net.Enter(value); }
    void Died(const T& value) const { net.Leave(value); }
};

template <class T, class Sink>
struct DistinctTally {
    ValueCounter<T>& counter;
    Sink sink;

    void Add(const T& value) const {
        if (counter.Add(value)) sink.Born(value);
    }
    void Add(const std::optional<T>& value) const {
        if (value.has_value()) Add(*value);
    }
    void Remove(const T& value) const {
        if (counter.Remove(value)) sink.Died(value);
    }
    void Remove(const std::optional<T>& value) const {
        if (value.has_value()) Remove(*value);
    }
    template <class V>
    void Transition(const V& prev, const V& cur) const {
        if (cur == prev) return;
        Remove(prev);
        Add(cur);
    }
};

template <class Value>
struct SelectionTally {
    template <class Source, class Tally>
    static void FullScan(const VarAccessor& va, const Source& source, const Tally& tally) {
        for (const auto& [key, ref] : source) tally.Add(va.GetValue(ref));
    }

    template <class Source, class Tally>
    static void RemoveAtStart(const VarAccessor& va, const Source& source, const Tally& tally) {
        using Key = typename Source::Key;
        source.keys.ForEachAtStart([&](const Key key) { tally.Remove(SelectionChanges::PrevOf(va, source, key)); });
    }

    template <class Source, class Tally>
    static void Apply(const VarAccessor& va, const Source& source, const Tally& tally) {
        using Key = typename Source::Key;
        using Changes = SelectionChanges;
        Changes::ForEachTransitionOf(
            va, source, [&](const Key, const Value& prev, const Value& cur) { tally.Transition(prev, cur); });
        Changes::ForEachChurnedOf(
            source, [&](const Key key) { tally.Add(Changes::CurOf(va, source, key)); },
            [&](const Key key) { tally.Remove(Changes::CurOf(va, source, key)); });
    }

    template <class Source, class Tally>
    static void ApplyAll(const VarAccessor& va, const Source& source, const Tally& tally) {
        using Key = typename Source::Key;
        using Changes = SelectionChanges;
        Changes::ForEachChurnedOf(
            source, [&](const Key key) { tally.Add(Changes::PrevOf(va, source, key)); },
            [&](const Key key) { tally.Remove(Changes::PrevOf(va, source, key)); });
        for (const auto& [key, ref] : source) {
            tally.Transition(Changes::PrevOf(va, source, key), va.GetValue(ref));
        }
    }
};

template <class OutT>
inline constexpr bool kChunkedOutputV = false;
template <class T>
inline constexpr bool kChunkedOutputV<Sequence<T, ChunkedOrderedStorage<T>>> = true;

template <class OutT>
inline constexpr bool kBitmapOutputV = false;
template <class T>
inline constexpr bool kBitmapOutputV<Set<T, BitmapSetStorage<T>>> = true;

template <class OutT>
InvariantKey OutputTypedKey(const InvariantKey& key) {
    if constexpr (kChunkedOutputV<OutT>) {
        return key.WithVariant("chunked");
    } else if constexpr (kBitmapOutputV<OutT>) {
        return key.WithVariant("bitmap");
    } else if constexpr (nacre::util::IsOptionalV<OutT>) {
        return key.WithVariant("optional");
    } else {
        return key;
    }
}

template <class Value, class Source, class S>
void RebuildDistinct(VarAccessor& va, const Source& source,
                     const VarWriteRef<Set<nacre::util::UnwrapOptionalT<Value>, S>> set_ref,
                     const VarWriteRef<ValueCounter<nacre::util::UnwrapOptionalT<Value>>> counter_ref) {
    using Bare = nacre::util::UnwrapOptionalT<Value>;
    std::vector<Bare> born;
    ValueCounter<Bare> counter;
    SelectionTally<Value>::FullScan(va, source, DistinctTally<Bare, CollectDistinctItems<Bare>>{counter, {born}});
    va.RebuildValue(set_ref, Set<Bare, S>(born));
    va.RebuildValue(counter_ref, counter);
}

template <IndexedExpr E>
struct IndexedTally {
    using Layout = IndexedLayout<E>;
    using V = typename Layout::T;
    using T = nacre::util::UnwrapOptionalT<V>;
    using Key = typename Layout::Key;

    template <class Refs, class Tally>
    static void FullScan(const E& expr, const VarAccessor& va, const Refs& refs, const Tally& tally) {
        for (const Key key : Layout::Keys(expr, refs)) tally.Add(Layout::EvalCur(expr, va, refs, key));
    }

    template <class Refs, class Tally>
    static void Apply(const E& expr, const VarAccessor& va, const Refs& refs, const Tally& tally) {
        for (const Key key : Layout::TransitionKeys(va, refs)) {
            const V prev = Layout::EvalPrev(expr, va, refs, key);
            tally.Transition(prev, Layout::EvalCur(expr, va, refs, key));
        }
    }

    template <class Refs, class Tally>
    static void ApplyAll(const E& expr, const VarAccessor& va, const Refs& refs, const Tally& tally) {
        for (const Key key : Layout::Keys(expr, refs)) {
            tally.Transition(Layout::EvalPrev(expr, va, refs, key), Layout::EvalCur(expr, va, refs, key));
        }
    }
};

}  // namespace detail

/**
 * @brief 添字付きの式 (要素ごとの式) の全キーにわたる相異なる値の数を 1 ノードで差分維持する。
 *
 * result = |{ f_k : k ∈ keys }|。
 * @throws nacre::util::Exception 配列の大きさが一致しない場合、式の定数が別モデルで発行された場合、式のキーの
 *   リテラルが宣言済みのキー空間の範囲外の場合 (登録時。Release でも)。
 *   Debug ビルドでは評価時に、式の契約違反、または評価値に非有限値 (NaN / ±Inf) が含まれる場合。
 * @complexity 初回 O(N × 式ノード数)、差分更新 O(Σ|変更キー| × 式ノード数) (ハッシュ操作は平均 O(1))。
 *   スカラー変数の葉が変化した伝播は O(N × 式ノード数)。
 *   想定規模は配列の大きさ N = 10〜10⁵ (典型 10³)、変更キー数 1〜N (典型は数件、伝播の下流では多数)、
 *   葉の数 1〜8 (典型 1〜2)。
 */
template <IndexedExpr E>
    requires detail::DistinctLeafValue<typename E::value_type>
Var<std::int64_t> CountDistinct(Model& model, const E& expr) {
    using Impl = detail::IndexedTally<E>;
    using T = typename Impl::T;
    using Tally = detail::DistinctTally<T, detail::IgnoreDistinctItems>;

    const auto binding = detail::BindIndexedExpr(model, expr);
    const detail::InvariantKey key = binding.MakeKey(model, detail::LibraryLabel("count_distinct"));
    const bool already_built = detail::DerivedKeyAccess::HasVar<std::int64_t>(model, key);
    Var<std::int64_t> distinct_var = detail::DerivedKeyAccess::GetOrAddDerivedVar<std::int64_t>(model, key);
    if (already_built) return distinct_var;
    Var<detail::ValueCounter<T>> counter_var =
        detail::DerivedKeyAccess::GetOrAddDerivedVar<detail::ValueCounter<T>>(model, key.Suffixed("counts"));

    model.GetOrAddInvariant(
        detail::LibraryLabel("count_distinct"), binding.in, Out(distinct_var, counter_var), Work(),
        [expr = binding.expr](VarAccessor& va, PropagationMode mode, const auto& refs, auto& out, const auto&) {
            const auto& [distinct_ref, counter_ref] = out;
            if (mode == PropagationMode::Full) [[unlikely]] {
                detail::ValueCounter<T> counter;
                Impl::FullScan(expr, va, refs, Tally{counter, {}});
                va.SetValue(distinct_ref, counter.DistinctCount());
                va.RebuildValue(counter_ref, counter);
                return;
            }
            detail::ValueCounter<T>& counter = va.MutateValue(counter_ref);
            if (Impl::Layout::AnyScalarChanged(va, refs)) [[unlikely]] {
                Impl::ApplyAll(expr, va, refs, Tally{counter, {}});
            } else {
                Impl::Apply(expr, va, refs, Tally{counter, {}});
            }
            va.SetValue(distinct_ref, counter.DistinctCount());
        });

    return distinct_var;
}

/**
 * @brief 相異なる値の数を差分更新する不変量ノードを登録する。
 *
 * 振る舞いは添字付きの式の `CountDistinct` と同じ。
 * @throws nacre::util::Exception 添字付きの式の `CountDistinct` に準ずる。array が既定構築した未発行の配列の
 *   場合も。
 * @complexity 配列版に準ずる (式ノード数は 1)。
 */
template <ArrayOperand F>
    requires detail::DistinctLeafValue<detail::LeafValueT<F>>
auto CountDistinct(Model& model, const F& array) {
    return CountDistinct(model, detail::WrapOperand(array));
}

/**
 * @brief 添字付きの式 (要素ごとの式) の全キーにわたる相異なる値の集合を 1 ノードで差分維持する。
 *
 * result = { f_k : k ∈ keys }。
 * @tparam OutSet `Set` か、記憶域をビット集合にした `BitmapSet`。出力の型ごとに別のノードになる。
 * @throws nacre::util::Exception 配列の大きさが一致しない場合、式の定数が別モデルで発行された場合、式のキーの
 *   リテラルが宣言済みのキー空間の範囲外の場合 (登録時。Release でも)。Debug ビルドでは評価時に式の契約
 *   違反を検出した場合。
 * @complexity 初回 O(N × 式ノード数 + D log D)、差分更新 O(Σ|変更キー| × 式ノード数 + b log b) と、生死した値が
 *   あれば O(D + b) の書き込み (b = 項目の生死の数、D = 相異なる値の数、ハッシュ操作は平均 O(1))。
 *   スカラー変数の葉が変化した伝播は O(N × 式ノード数 + D + b)。
 *   想定規模は配列の大きさ N = 10〜10⁵ (典型 10³)、変更キー数 1〜N (典型は数件、伝播の下流では多数)、
 *   D = 1〜N (典型 10〜10²)、葉の数 1〜8 (典型 1〜2)。
 */
template <template <class> class OutSet = detail::DefaultSet, IndexedExpr E>
    requires nacre::util::StrongIdType<nacre::util::UnwrapOptionalT<typename E::value_type>>
Var<OutSet<nacre::util::UnwrapOptionalT<typename E::value_type>>> Distinct(Model& model, const E& expr) {
    using Impl = detail::IndexedTally<E>;
    using T = typename Impl::T;
    using R = OutSet<T>;

    const auto binding = detail::BindIndexedExpr(model, expr);
    const detail::InvariantKey key =
        detail::OutputTypedKey<R>(binding.MakeKey(model, detail::LibraryLabel("distinct")));
    const bool already_built = detail::DerivedKeyAccess::HasVar<R>(model, key);
    Var<R> distinct_var = detail::DerivedKeyAccess::GetOrAddDerivedVar<R>(model, key);
    if (already_built) return distinct_var;
    Var<detail::ValueCounter<T>> counter_var =
        detail::DerivedKeyAccess::GetOrAddDerivedVar<detail::ValueCounter<T>>(model, key.Suffixed("counts"));

    model.GetOrAddInvariant(detail::LibraryLabel("distinct"), binding.in, Out(distinct_var, counter_var),
                            Work(model.AddWork<detail::NetTouches<T>>()),
                            [expr = binding.expr](VarAccessor& va, PropagationMode mode, const auto& refs, auto& out,
                                                  const auto& work_refs) {
                                auto& [set_ref, counter_ref] = out;
                                if (mode == PropagationMode::Full) [[unlikely]] {
                                    std::vector<T> born;
                                    detail::ValueCounter<T> counter;
                                    Impl::FullScan(
                                        expr, va, refs,
                                        detail::DistinctTally<T, detail::CollectDistinctItems<T>>{counter, {born}});
                                    va.RebuildValue(set_ref, R(born));
                                    va.RebuildValue(counter_ref, counter);
                                    return;
                                }
                                const auto& [changed_ref] = work_refs;
                                detail::NetTouches<T>& changed = va.MutateValue(changed_ref);
                                changed.touches.clear();
                                detail::ValueCounter<T>& counter = va.MutateValue(counter_ref);
                                const detail::DistinctTally<T, detail::CollectNetItems<T>> tally{counter, {changed}};
                                if (Impl::Layout::AnyScalarChanged(va, refs)) [[unlikely]] {
                                    Impl::ApplyAll(expr, va, refs, tally);
                                } else {
                                    Impl::Apply(expr, va, refs, tally);
                                }
                                detail::WriteNetOutputTouches(va, set_ref, changed);
                            });

    return distinct_var;
}

/**
 * @brief 相異なる値の集合を差分更新する不変量ノードを登録する。
 *
 * 振る舞いは添字付きの式の `Distinct` と同じ。
 * @tparam OutSet `Set` か、記憶域をビット集合にした `BitmapSet`。出力の型ごとに別のノードになる。
 * @throws nacre::util::Exception 添字付きの式の `Distinct` に準ずる。array が既定構築した未発行の配列の場合も。
 * @complexity 配列版に準ずる (式ノード数は 1)。
 */
template <template <class> class OutSet = detail::DefaultSet, ArrayOperand F>
    requires nacre::util::StrongIdType<nacre::util::UnwrapOptionalT<typename detail::WrappedT<F>::value_type>>
auto Distinct(Model& model, const F& array) {
    return Distinct<OutSet>(model, detail::WrapOperand(array));
}

/**
 * @brief キー集合で選んだ表の相異なる値の数を計算する不変量ノードを登録する。
 *
 * result = |{ table[k] : k ∈ keys }|。
 * @throws nacre::util::Exception 登録時、添字付きの式の束縛検査に失敗した場合。Debug ビルドでは評価時に、
 *   キーが表の範囲外の場合に送出する。
 * @complexity 初回 O(|keys|)、差分更新 O(|ops| + |トリガ| log |keys|) (定数表は |トリガ| = 0)。
 *   添字付きの式のスカラーの葉が変化した伝播は選択中の全キーの遷移 O(|keys|)。ハッシュ操作は平均 O(1)。
 *   想定規模は |keys| = 1〜10⁵ (典型 10³)、|ops| と |トリガ| は 1〜|keys| (典型は数件、伝播の下流では多数)。
 */
template <Selection S>
    requires detail::DistinctLeafValue<detail::SelectedValueT<S>>
Var<std::int64_t> CountDistinct(Model& model, S selection) {
    using Value = detail::SelectedValueT<S>;
    using Impl = detail::SelectionTally<Value>;
    using Bare = nacre::util::UnwrapOptionalT<Value>;
    using Tally = detail::DistinctTally<Bare, detail::IgnoreDistinctItems>;

    const auto in_selection = In(detail::InternKeyed(model, std::move(selection)));
    const detail::InvariantKey key =
        detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("count_distinct"), in_selection);
    const bool already_built = detail::DerivedKeyAccess::HasVar<std::int64_t>(model, key);
    Var<std::int64_t> distinct_var = detail::DerivedKeyAccess::GetOrAddDerivedVar<std::int64_t>(model, key);
    if (already_built) return distinct_var;
    Var<detail::ValueCounter<Bare>> counter_var =
        detail::DerivedKeyAccess::GetOrAddDerivedVar<detail::ValueCounter<Bare>>(model, key.Suffixed("counts"));

    model.GetOrAddInvariant(
        detail::LibraryLabel("count_distinct"), in_selection, Out(distinct_var, counter_var), Work(),
        [](VarAccessor& va, PropagationMode mode, const auto& inputs, auto& output_refs, const auto&) {
            const auto& source = std::get<0>(inputs);
            const auto& [distinct_ref, counter_ref] = output_refs;
            if (mode == PropagationMode::Full) [[unlikely]] {
                detail::ValueCounter<Bare> counter;
                Impl::FullScan(va, source, Tally{counter, {}});
                va.SetValue(distinct_ref, counter.DistinctCount());
                va.RebuildValue(counter_ref, counter);
                return;
            }
            detail::ValueCounter<Bare>& counter = va.MutateValue(counter_ref);
            if (detail::SelectionChanges::NeedsFullScanOf(va, source)) [[unlikely]] {
                Impl::ApplyAll(va, source, Tally{counter, {}});
            } else {
                Impl::Apply(va, source, Tally{counter, {}});
            }
            va.SetValue(distinct_ref, counter.DistinctCount());
        });

    return distinct_var;
}

/**
 * @brief キー集合で選んだ表の相異なる値の集合を差分維持する不変量ノードを登録する。
 *
 * result = { table[k] : k ∈ keys }。
 * @tparam OutSet `Set` か、記憶域をビット集合にした `BitmapSet`。出力の型ごとに別のノードになる。
 * @throws nacre::util::Exception 添字付きの式の束縛検査に失敗した場合。Debug ビルドでは評価時に、
 *   キーが表の範囲外の場合に送出する。
 * @complexity 初回 O(|keys| + D log D)、差分更新 O(|ops| + |トリガ| log |keys| + b log b) と、生死した値があれば
 *   O(D + b) の書き込み (b = 項目の生死の数、D = 相異なる値の数、定数表は |トリガ| = 0、ハッシュ操作は
 *   平均 O(1))。添字付きの式のスカラーの葉が変化した伝播は
 *   選択中の全キーの遷移 O(|keys|)。
 *   想定規模は |keys| = 1〜10⁵ (典型 10³)、|ops| と |トリガ| は 1〜|keys| (典型は数件、伝播の下流では多数)、
 *   D = 1〜|keys| (典型 10〜10²)。
 */
template <template <class> class OutSet = detail::DefaultSet, Selection S>
    requires nacre::util::StrongIdType<nacre::util::UnwrapOptionalT<detail::SelectedValueT<S>>>
Var<OutSet<nacre::util::UnwrapOptionalT<detail::SelectedValueT<S>>>> Distinct(Model& model, S selection) {
    using Value = detail::SelectedValueT<S>;
    using Impl = detail::SelectionTally<Value>;
    using Bare = nacre::util::UnwrapOptionalT<Value>;
    using R = OutSet<Bare>;

    const auto in_selection = In(detail::InternKeyed(model, std::move(selection)));
    const detail::InvariantKey key = detail::OutputTypedKey<R>(
        detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("distinct"), in_selection));
    const bool already_built = detail::DerivedKeyAccess::HasVar<R>(model, key);
    Var<R> distinct_var = detail::DerivedKeyAccess::GetOrAddDerivedVar<R>(model, key);
    if (already_built) return distinct_var;
    Var<detail::ValueCounter<Bare>> counter_var =
        detail::DerivedKeyAccess::GetOrAddDerivedVar<detail::ValueCounter<Bare>>(model, key.Suffixed("counts"));

    model.GetOrAddInvariant(
        detail::LibraryLabel("distinct"), in_selection, Out(distinct_var, counter_var),
        Work(model.AddWork<detail::NetTouches<Bare>>()),
        [](VarAccessor& va, PropagationMode mode, const auto& inputs, auto& output_refs, const auto& work_refs) {
            const auto& source = std::get<0>(inputs);
            auto& [set_ref, counter_ref] = output_refs;
            if (mode == PropagationMode::Full) [[unlikely]] {
                detail::RebuildDistinct<Value>(va, source, set_ref, counter_ref);
                return;
            }
            const auto& [changed_ref] = work_refs;
            detail::NetTouches<Bare>& changed = va.MutateValue(changed_ref);
            changed.touches.clear();
            detail::ValueCounter<Bare>& counter = va.MutateValue(counter_ref);
            const detail::DistinctTally<Bare, detail::CollectNetItems<Bare>> tally{counter, {changed}};
            if (detail::SelectionChanges::NeedsFullScanOf(va, source)) [[unlikely]] {
                Impl::ApplyAll(va, source, tally);
            } else {
                Impl::Apply(va, source, tally);
            }
            detail::WriteNetOutputTouches(va, set_ref, changed);
        });

    return distinct_var;
}

namespace detail {

template <class Value>
struct CountDistinctArrayCore {
    using Impl = SelectionTally<Value>;
    using Bare = nacre::util::UnwrapOptionalT<Value>;
    using Tally = DistinctTally<Bare, IgnoreDistinctItems>;
    static constexpr std::size_t kCellOutputs = 1;

    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& [distinct_refs, counter_refs] = outs;
        ValueCounter<Bare> counter;
        Impl::FullScan(va, block, Tally{counter, {}});
        va.SetValue(distinct_refs[k], counter.DistinctCount());
        va.RebuildValue(counter_refs[k], counter);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& [distinct_refs, counter_refs] = outs;
        ValueCounter<Bare>& counter = va.MutateValue(counter_refs[k]);
        Impl::Apply(va, block, Tally{counter, {}});
        va.SetValue(distinct_refs[k], counter.DistinctCount());
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Replace(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& [distinct_refs, counter_refs] = outs;
        ValueCounter<Bare>& counter = va.MutateValue(counter_refs[k]);
        Impl::ApplyAll(va, block, Tally{counter, {}});
        va.SetValue(distinct_refs[k], counter.DistinctCount());
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Build(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& [distinct_refs, counter_refs] = outs;
        ValueCounter<Bare>& counter = va.MutateValue(counter_refs[k]);
        Impl::FullScan(va, block, Tally{counter, {}});
        va.SetValue(distinct_refs[k], counter.DistinctCount());
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Clear(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& [distinct_refs, counter_refs] = outs;
        ValueCounter<Bare>& counter = va.MutateValue(counter_refs[k]);
        Impl::RemoveAtStart(va, block, Tally{counter, {}});
        va.SetValue(distinct_refs[k], counter.DistinctCount());
    }
    template <class BlockKey, class Outs, class Works>
    void Reset(VarAccessor& va, const BlockKey k, Outs& outs, const Works&) const {
        auto& [distinct_refs, counter_refs] = outs;
        va.RebuildValue(counter_refs[k], ValueCounter<Bare>{});
        va.SetValue(distinct_refs[k], std::int64_t{0});
    }
};

template <class Value, class S = SetStorage<nacre::util::UnwrapOptionalT<Value>>>
struct DistinctArrayCore {
    using Impl = SelectionTally<Value>;
    using Bare = nacre::util::UnwrapOptionalT<Value>;
    using Tally = DistinctTally<Bare, CollectNetItems<Bare>>;
    static constexpr std::size_t kCellOutputs = 1;

    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& [set_refs, counter_refs] = outs;
        RebuildDistinct<Value>(va, block, set_refs[k], counter_refs[k]);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Write(va, k, outs, works, [&](ValueCounter<Bare>& counter, NetTouches<Bare>& changed) {
            Impl::Apply(va, block, Tally{counter, {changed}});
        });
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Replace(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Write(va, k, outs, works, [&](ValueCounter<Bare>& counter, NetTouches<Bare>& changed) {
            Impl::ApplyAll(va, block, Tally{counter, {changed}});
        });
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Build(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Write(va, k, outs, works, [&](ValueCounter<Bare>& counter, NetTouches<Bare>& changed) {
            Impl::FullScan(va, block, Tally{counter, {changed}});
        });
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Clear(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Write(va, k, outs, works, [&](ValueCounter<Bare>& counter, NetTouches<Bare>& changed) {
            Impl::RemoveAtStart(va, block, Tally{counter, {changed}});
        });
    }
    template <class BlockKey, class Outs, class Works>
    void Reset(VarAccessor& va, const BlockKey k, Outs& outs, const Works&) const {
        auto& [set_refs, counter_refs] = outs;
        va.RebuildValue(set_refs[k], Set<Bare, S>{});
        va.RebuildValue(counter_refs[k], ValueCounter<Bare>{});
    }

   private:
    template <class BlockKey, class Outs, class Works, class Walk>
    static void Write(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Walk& walk) {
        auto& [set_refs, counter_refs] = outs;
        const auto& [changed_ref] = works;
        NetTouches<Bare>& changed = va.MutateValue(changed_ref);
        changed.touches.clear();
        walk(va.MutateValue(counter_refs[k]), changed);
        WriteNetOutputTouches(va, set_refs[k], changed);
    }
};

}  // namespace detail

/**
 * @brief 選択の配列について、ブロックごとのキー集合で選んだ表の相異なる値の数を 1 ノードで差分維持する不変量ノードを
 *        登録する。
 *
 * `result[k] = |{ table[e] : e ∈ S_k }|` (S_k はブロック k のキー集合)。
 * @return 選択の配列のブロックと同じキー空間の配列。束縛が動く配列 (`xs[a[t]]` など) はセルの出力への参照
 *   `CellRefArray`。
 * @throws nacre::util::Exception 登録時、添字付きの式の束縛検査に失敗した場合。Debug ビルドでは評価時に、キーが表の
 *   範囲外の場合。
 * @complexity 初回 O(Σ_k |S_k|)、差分更新 O(|トリガ| + |対象ブロック| log |対象ブロック| + Σ_{対象 k} |ops_k|)
 *   (対象 k は所属が変わったブロックと値が書かれた要素のブロック)。添字付きの式のスカラーの葉が変化した伝播は
 *   全ブロックの全キーの遷移。
 *   想定規模はブロック数 K = 1〜10³ (典型 10〜10²)、|S_k| = 1〜10⁵ (典型 10〜10²)、
 *   |トリガ| と |ops_k| は 1〜|S_k| (典型は数件、伝播の下流では多数)、対象ブロック数 1〜K (典型 数件)。
 */
template <SelectionArray S>
    requires detail::DistinctLeafValue<detail::SelectedValueT<S>>
auto CountDistinct(Model& model, S selection) {
    using BlockKey = typename S::block_key_type;
    using Value = detail::SelectedValueT<S>;
    using Bare = nacre::util::UnwrapOptionalT<Value>;
    const std::size_t block_count = selection.keys.Count();

    const auto in_selection = In(detail::InternKeyed(model, std::move(selection)));
    const detail::InvariantKey key =
        detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("count_distinct"), in_selection);
    return std::get<0>(detail::RegisterLiftedArray<BlockKey>(
        model, "count_distinct", in_selection, block_count, detail::CountDistinctArrayCore<Value>{},
        std::tuple{detail::LiftedOutput<std::int64_t>{key}},
        std::tuple{detail::LiftedState<detail::ValueCounter<Bare>>{"counts"}}));
}

/**
 * @brief 選択の配列について、ブロックごとのキー集合で選んだ表の相異なる値の集合を 1 ノードで差分維持する不変量
 *        ノードを登録する。
 *
 * `result[k] = { table[e] : e ∈ S_k }` (S_k はブロック k のキー集合)。
 * @tparam OutSet `Set` か、記憶域をビット集合にした `BitmapSet`。出力の型ごとに別のノードになる。
 * @return 選択の配列のブロックと同じキー空間の配列。束縛が動く配列 (`xs[a[t]]` など) はセルの出力への参照
 *   `CellRefArray`。
 * @throws nacre::util::Exception 添字付きの式の束縛検査に失敗した場合。Debug ビルドでは評価時に、
 *   キーが表の範囲外の場合。
 * @complexity 初回 O(Σ_k (|S_k| + D_k log D_k))、差分更新 O(|トリガ| + |対象ブロック| log |対象ブロック| +
 *   Σ_{対象 k} |ops_k|) と、対象ブロック k ごとに O(b_k log b_k)、生死した値があれば O(D_k + b_k) の書き込み (b_k は
 *   項目の生死の数、D_k はブロック k の相異なる値の数)。添字付きの式のスカラーの葉が変化した伝播は全ブロックの
 *   全キーの遷移。
 *   想定規模はブロック数 K = 1〜10³ (典型 10〜10²)、|S_k| = 1〜10⁵ (典型 10〜10²)、
 *   |トリガ| と |ops_k| は 1〜|S_k| (典型は数件、伝播の下流では多数)、対象ブロック数 1〜K (典型 数件)、
 *   D_k = 1〜|S_k| (典型 10〜10²)。
 */
template <template <class> class OutSet = detail::DefaultSet, SelectionArray S>
    requires nacre::util::StrongIdType<nacre::util::UnwrapOptionalT<detail::SelectedValueT<S>>>
auto Distinct(Model& model, S selection) {
    using BlockKey = typename S::block_key_type;
    using Value = detail::SelectedValueT<S>;
    using Bare = nacre::util::UnwrapOptionalT<Value>;
    using R = OutSet<Bare>;
    const std::size_t block_count = selection.keys.Count();

    const auto in_selection = In(detail::InternKeyed(model, std::move(selection)));
    const detail::InvariantKey key = detail::OutputTypedKey<R>(
        detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("distinct"), in_selection));
    return std::get<0>(detail::RegisterLiftedArray<BlockKey>(
        model, "distinct", in_selection, block_count,
        detail::DistinctArrayCore<Value, typename detail::SetStorageOf<R>::type>{},
        std::tuple{detail::LiftedOutput<R>{key}}, std::tuple{detail::LiftedState<detail::ValueCounter<Bare>>{"counts"}},
        model.AddWork<detail::NetTouches<Bare>>()));
}

namespace detail {

template <std::int64_t kMin>
class CheckedRankCount {
   public:
    CheckedRankCount(const std::int64_t k, const std::string_view name) : k_(k) {
        if (!(kMin <= k)) [[unlikely]] {
            throw nacre::util::Exception(std::string(name) + " の k は " + std::to_string(kMin) +
                                             " 以上でなければなりません。k = " + std::to_string(k));
        }
    }

    std::int64_t Get() const noexcept { return k_; }
    std::size_t Count() const noexcept { return static_cast<std::size_t>(k_); }

   private:
    std::int64_t k_;
};

}  // namespace detail

/**
 * @brief `Kth` の順位 k (昇順で k 番目。1 始まり)。整数から暗黙に作り、作る時点で 1 以上であることを検査する。
 * @throws nacre::util::Exception k が 1 未満の場合。
 */
class KthRank : public detail::CheckedRankCount<1> {
   public:
    KthRank(const std::int64_t k) : CheckedRankCount(k, "Kth") {}
};

/**
 * @brief `SumTopK` の件数 k (大きい順の上位 k 件)。整数から暗黙に作り、作る時点で 0 以上であることを検査する。
 *        0 なら上位 k 件の和は常に `T{}`。
 * @throws nacre::util::Exception k が負の場合。
 */
class TopCount : public detail::CheckedRankCount<0> {
   public:
    TopCount(const std::int64_t k) : CheckedRankCount(k, "SumTopK") {}
};

namespace detail {

template <class Rule>
struct RankSplitAggregate;

template <>
struct RankSplitAggregate<MedianSplit> {
    static constexpr std::string_view kLabel = "median";
    static constexpr std::string_view kName = "Median";

    template <class Result, class T>
    static Result Read(const RankSplitTracker<T, MedianSplit>& tracker) {
        using R = FloatingResultT<T>;
        if constexpr (nacre::util::IsOptionalV<Result>) {
            if (tracker.Empty()) return std::nullopt;
        }
        const R lower = static_cast<R>(tracker.LowerMax());
        const R upper = tracker.Size() % 2 == 1 ? lower : static_cast<R>(tracker.UpperMin());
        return std::midpoint(lower, upper);
    }
};

template <>
struct RankSplitAggregate<KthSplit> {
    static constexpr std::string_view kLabel = "kth";
    static constexpr std::string_view kName = "Kth";

    template <class Result, class T>
    static Result Read(const RankSplitTracker<T, KthSplit>& tracker) {
        if (tracker.Size() < tracker.GetRule().k) return std::nullopt;
        return tracker.LowerMax();
    }
};

template <>
struct RankSplitAggregate<SumTopKSplit> {
    static constexpr std::string_view kLabel = "sum_top_k";
    static constexpr std::string_view kName = "SumTopK";

    template <class Result, class T>
    static Result Read(const RankSplitTracker<T, SumTopKSplit>& tracker) {
        const T sum = tracker.UpperSum();
        CheckFiniteResult(sum, "SumTopK の集計結果");
        return sum;
    }
};

template <class T, class Rule>
struct RankSplitTally {
    RankSplitTracker<T, Rule>& tracker;

    void Add(const T& value) const { tracker.Add(value); }
    void Add(const std::optional<T>& value) const {
        if (value.has_value()) Add(*value);
    }
    void Remove(const T& value) const { tracker.Remove(value); }
    void Remove(const std::optional<T>& value) const {
        if (value.has_value()) Remove(*value);
    }
    void Transition(const T& prev, const T& cur) const {
        if (cur == prev) return;
        tracker.Replace(prev, cur);
    }
    void Transition(const std::optional<T>& prev, const std::optional<T>& cur) const {
        if (prev.has_value() && cur.has_value()) {
            Transition(*prev, *cur);
            return;
        }
        Remove(prev);
        Add(cur);
    }
};

template <class Result, class Rule, class Binding>
Var<Result> RegisterRankSplit(Model& model, const Binding& binding, const InvariantKey& key, const Rule& rule) {
    using Impl = IndexedTally<std::remove_cvref_t<decltype(binding.expr)>>;
    using T = typename Impl::T;
    using Aggregate = RankSplitAggregate<Rule>;
    using Tracker = RankSplitTracker<T, Rule>;
    using Tally = RankSplitTally<T, Rule>;

    const InvariantKey output_key = OutputTypedKey<Result>(key);
    const bool already_built = detail::DerivedKeyAccess::HasVar<Result>(model, output_key);
    Var<Result> result_var = detail::DerivedKeyAccess::GetOrAddDerivedVar<Result>(model, output_key);
    if (already_built) return result_var;
    Var<Tracker> tracker_var =
        detail::DerivedKeyAccess::GetOrAddDerivedVar<Tracker>(model, output_key.Suffixed("split"));

    model.GetOrAddInvariant(
        detail::LibraryLabel(Aggregate::kLabel), binding.in, Out(result_var, tracker_var), Work(),
        [expr = binding.expr, rule](VarAccessor& va, PropagationMode mode, const auto& refs, auto& out, const auto&) {
            const auto& [result_ref, tracker_ref] = out;
            if (mode == PropagationMode::Full) [[unlikely]] {
                Tracker tracker(rule);
                Impl::FullScan(expr, va, refs, Tally{tracker});
                va.SetValue(result_ref, Aggregate::template Read<Result>(tracker));
                va.RebuildValue(tracker_ref, tracker);
                return;
            }
            Tracker& tracker = va.MutateValue(tracker_ref);
            if (Impl::Layout::AnyScalarChanged(va, refs)) [[unlikely]] {
                Impl::ApplyAll(expr, va, refs, Tally{tracker});
            } else {
                Impl::Apply(expr, va, refs, Tally{tracker});
            }
            va.SetValue(result_ref, Aggregate::template Read<Result>(tracker));
        });

    return result_var;
}

template <class Result, class Value, class Rule, class InSelection>
Var<Result> RegisterSelectedRankSplit(Model& model, const InSelection& in_selection, const InvariantKey& key,
                                      const Rule& rule) {
    using Impl = SelectionTally<Value>;
    using Bare = nacre::util::UnwrapOptionalT<Value>;
    using Aggregate = RankSplitAggregate<Rule>;
    using Tracker = RankSplitTracker<Bare, Rule>;
    using Tally = RankSplitTally<Bare, Rule>;

    const bool already_built = detail::DerivedKeyAccess::HasVar<Result>(model, key);
    Var<Result> result_var = detail::DerivedKeyAccess::GetOrAddDerivedVar<Result>(model, key);
    if (already_built) return result_var;
    Var<Tracker> tracker_var = detail::DerivedKeyAccess::GetOrAddDerivedVar<Tracker>(model, key.Suffixed("split"));

    model.GetOrAddInvariant(
        detail::LibraryLabel(Aggregate::kLabel), in_selection, Out(result_var, tracker_var), Work(),
        [rule](VarAccessor& va, PropagationMode mode, const auto& inputs, auto& output_refs, const auto&) {
            const auto& source = std::get<0>(inputs);
            const auto& [result_ref, tracker_ref] = output_refs;
            if (mode == PropagationMode::Full) [[unlikely]] {
                Tracker tracker(rule);
                Impl::FullScan(va, source, Tally{tracker});
                va.SetValue(result_ref, Aggregate::template Read<Result>(tracker));
                va.RebuildValue(tracker_ref, tracker);
                return;
            }
            Tracker& tracker = va.MutateValue(tracker_ref);
            if (SelectionChanges::NeedsFullScanOf(va, source)) [[unlikely]] {
                Impl::ApplyAll(va, source, Tally{tracker});
            } else {
                Impl::Apply(va, source, Tally{tracker});
            }
            va.SetValue(result_ref, Aggregate::template Read<Result>(tracker));
        });

    return result_var;
}

template <class Result, class Value, class Rule>
struct RankSplitArrayCore {
    using Impl = SelectionTally<Value>;
    using Bare = nacre::util::UnwrapOptionalT<Value>;
    using Aggregate = RankSplitAggregate<Rule>;
    using Tracker = RankSplitTracker<Bare, Rule>;
    using Tally = RankSplitTally<Bare, Rule>;

    Rule rule;
    static constexpr std::size_t kCellOutputs = 1;

    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& [result_refs, tracker_refs] = outs;
        Tracker tracker(rule);
        Impl::FullScan(va, block, Tally{tracker});
        va.SetValue(result_refs[k], Aggregate::template Read<Result>(tracker));
        va.RebuildValue(tracker_refs[k], tracker);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& [result_refs, tracker_refs] = outs;
        Tracker& tracker = va.MutateValue(tracker_refs[k]);
        Impl::Apply(va, block, Tally{tracker});
        va.SetValue(result_refs[k], Aggregate::template Read<Result>(tracker));
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Replace(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& [result_refs, tracker_refs] = outs;
        Tracker& tracker = va.MutateValue(tracker_refs[k]);
        Impl::ApplyAll(va, block, Tally{tracker});
        va.SetValue(result_refs[k], Aggregate::template Read<Result>(tracker));
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Build(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& [result_refs, tracker_refs] = outs;
        Tracker& tracker = va.MutateValue(tracker_refs[k]);
        Impl::FullScan(va, block, Tally{tracker});
        va.SetValue(result_refs[k], Aggregate::template Read<Result>(tracker));
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Clear(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& [result_refs, tracker_refs] = outs;
        Tracker& tracker = va.MutateValue(tracker_refs[k]);
        Impl::RemoveAtStart(va, block, Tally{tracker});
        va.SetValue(result_refs[k], Aggregate::template Read<Result>(tracker));
    }
    template <class BlockKey, class Outs, class Works>
    void Reset(VarAccessor& va, const BlockKey k, Outs& outs, const Works&) const {
        auto& [result_refs, tracker_refs] = outs;
        const Tracker tracker(rule);
        va.RebuildValue(tracker_refs[k], tracker);
        va.SetValue(result_refs[k], Aggregate::template Read<Result>(tracker));
    }
};

template <class Result, class Value, class BlockKey, class Rule, class InSelection>
auto RegisterSelectedRankSplitArray(Model& model, const InSelection& in_selection, const InvariantKey& key,
                                    const Rule& rule, const std::size_t block_count) {
    using Bare = nacre::util::UnwrapOptionalT<Value>;
    using Aggregate = RankSplitAggregate<Rule>;
    using Tracker = RankSplitTracker<Bare, Rule>;

    return std::get<0>(RegisterLiftedArray<BlockKey>(
        model, Aggregate::kLabel, in_selection, block_count, RankSplitArrayCore<Result, Value, Rule>{rule},
        std::tuple{LiftedOutput<Result>{key}}, std::tuple{LiftedState<Tracker>{"split"}}));
}

}  // namespace detail

/**
 * @brief 添字付きの式 (要素ごとの式) の全キーにわたる中央値を 1 ノードで差分維持する。
 *
 * 要素数が偶数のときは中央の 2 値の平均を返す。
 * optional 値の添字付きの式は有値だけを数える。
 * @return 値型が optional のとき、数える値が 1 つも無ければ nullopt。
 * @throws nacre::util::Exception 配列の大きさが一致しない場合、印 (`MaybeEmpty`) の無い非 optional の式の
 *   配列が空の場合 (空には値が無い)、式の定数が別モデルで発行された場合、式のキーのリテラルが宣言済みのキー空間の
 *   範囲外の場合 (登録時。Release でも)。
 *   Debug ビルドでは評価時に、式の契約違反、または評価値に非有限値 (NaN / ±Inf) が含まれる場合。
 * @complexity 初回 O(N × 式ノード数 + N log N)、差分更新 O(Σ|変更キー| × (式ノード数 + log N))。
 *   スカラー変数の葉が変化した伝播は O(N × (式ノード数 + log N))。
 *   想定規模は配列の大きさ N = 10〜10⁵ (典型 10³)、変更キー数 1〜N (典型は数件、伝播の下流では多数)、
 *   葉の数 1〜8 (典型 1〜2)。
 */
template <IndexedExpr E>
    requires detail::RankLeafValue<typename E::value_type>
Var<detail::LiftIfT<detail::FloatingResultT<nacre::util::UnwrapOptionalT<typename E::value_type>>,
                    nacre::util::IsOptionalV<typename E::value_type> || detail::kMayBeEmptyV<E>>>
Median(Model& model, const E& expr) {
    using Result = detail::LiftIfT<detail::FloatingResultT<nacre::util::UnwrapOptionalT<typename E::value_type>>,
                                   nacre::util::IsOptionalV<typename E::value_type> || detail::kMayBeEmptyV<E>>;
    const auto binding = detail::BindIndexedExpr(model, expr);
    detail::ThrowIfEmptyWithoutValue<detail::IndexedLayout<E>>(binding.size, "Median");
    return detail::RegisterRankSplit<Result>(model, binding, binding.MakeKey(model, detail::LibraryLabel("median")),
                                             detail::MedianSplit{});
}

/**
 * @brief 中央値を差分更新する不変量ノードを登録する。
 *
 * 振る舞いは添字付きの式の `Median` と同じ。
 * @throws nacre::util::Exception 添字付きの式の `Median` に準ずる。array が既定構築した未発行の配列の場合も。
 * @complexity 配列版に準ずる (式ノード数は 1)。
 */
template <ArrayOperand F>
    requires detail::RankLeafValue<detail::LeafValueT<F>>
auto Median(Model& model, const F& array) {
    return Median(model, detail::WrapOperand(array));
}

/**
 * @brief キー集合で選んだ表の値の中央値を計算する不変量ノードを登録する。
 *
 * 要素数が偶数のときは中央の 2 値の平均を返す。
 * optional 値の表は有値だけを数える。
 * @post 選択中の有値が 1 つも無いとき出力は nullopt となる。
 * @throws nacre::util::Exception 登録時、添字付きの式の束縛検査に失敗した場合。Debug ビルドでは評価時に、
 *   キーが表の範囲外の場合に送出する。
 * @complexity 初回 O(|keys| log |keys|)、差分更新 O((|ops| + |トリガ|) log |keys|) (定数表は |トリガ| = 0)。
 *   添字付きの式のスカラーの葉が変化した伝播は選択中の全キーの遷移 O(|keys| log |keys|)。
 *   想定規模は |keys| = 1〜10⁵ (典型 10³)、|ops| と |トリガ| は 1〜|keys| (典型は数件、伝播の下流では多数)。
 */
template <Selection S>
    requires detail::RankLeafValue<detail::SelectedValueT<S>>
Var<std::optional<detail::FloatingResultT<nacre::util::UnwrapOptionalT<detail::SelectedValueT<S>>>>> Median(
    Model& model, S selection) {
    using Value = detail::SelectedValueT<S>;
    using Result = std::optional<detail::FloatingResultT<nacre::util::UnwrapOptionalT<Value>>>;
    const auto in_selection = In(detail::InternKeyed(model, std::move(selection)));
    return detail::RegisterSelectedRankSplit<Result, Value>(
        model, in_selection, detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("median"), in_selection),
        detail::MedianSplit{});
}

/**
 * @brief 選択の配列について、ブロックごとのキー集合で選んだ表の値の中央値を 1 ノードで差分維持する不変量ノードを
 *        登録する。
 *
 * `result[k] = median{ table[e] : e ∈ S_k }` (S_k はブロック k のキー集合)。
 * @return 選択の配列のブロックと同じキー空間の配列。束縛が動く配列 (`xs[a[t]]` など) はセルの出力への参照
 *   `CellRefArray`。値型は単一の選択版と同じ。
 * @post 有値が 1 つも無いブロックの評価時は nullopt になる。
 * @throws nacre::util::Exception 登録時、添字付きの式の束縛検査に失敗した場合。Debug ビルドでは評価時に、キーが表の
 *   範囲外の場合。
 * @complexity 初回 O(Σ_k |S_k| log |S_k|)、差分更新 O(|トリガ| + |対象ブロック| log |対象ブロック| +
 *   Σ_{対象 k} |ops_k| log |S_k|) (対象 k は所属が変わったブロックと値が書かれた要素のブロック)。添字付きの式の
 *   スカラーの葉が変化した伝播は全ブロックの全キーの遷移。
 *   想定規模はブロック数 K = 1〜10³ (典型 10〜10²)、|S_k| = 1〜10⁵ (典型 10〜10²)、
 *   |トリガ| と |ops_k| は 1〜|S_k| (典型は数件、伝播の下流では多数)、対象ブロック数 1〜K (典型 数件)。
 */
template <SelectionArray S>
    requires detail::RankLeafValue<detail::SelectedValueT<S>>
auto Median(Model& model, S selection) {
    using Value = detail::SelectedValueT<S>;
    using Result = std::optional<detail::FloatingResultT<nacre::util::UnwrapOptionalT<Value>>>;
    const std::size_t block_count = selection.keys.Count();
    const auto in_selection = In(detail::InternKeyed(model, std::move(selection)));
    return detail::RegisterSelectedRankSplitArray<Result, Value, typename S::block_key_type>(
        model, in_selection, detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("median"), in_selection),
        detail::MedianSplit{}, block_count);
}

/**
 * @brief 添字付きの式 (要素ごとの式) の全キーの値のうち、昇順で k 番目の値を 1 ノードで差分維持する。
 *
 * `Kth(x, 1)` は最小値、`Kth(x, N)` は最大値。
 * optional 値の添字付きの式は有値だけを数える。
 * @return 数える値が k 個未満のとき nullopt。
 * @throws nacre::util::Exception 配列の大きさが一致しない場合、式の定数が別モデルで発行された場合、
 *   式のキーのリテラルが宣言済みのキー空間の範囲外の場合 (登録時。Release でも)。Debug ビルドでは
 *   評価時に、式の契約違反、または評価値に非有限値 (NaN / ±Inf) が含まれる場合。
 * @complexity 添字付きの式の `Median` に準ずる。
 */
template <IndexedExpr E>
    requires detail::RankLeafValue<typename E::value_type>
Var<std::optional<nacre::util::UnwrapOptionalT<typename E::value_type>>> Kth(Model& model, const E& expr,
                                                                                 const KthRank k) {
    using Result = std::optional<nacre::util::UnwrapOptionalT<typename E::value_type>>;
    const detail::KthSplit rule{k.Count()};
    const auto binding = detail::BindIndexedExpr(model, expr);
    return detail::RegisterRankSplit<Result>(
        model, binding,
        detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("kth"), binding.leaf_in, binding.shape, k.Get()),
        rule);
}

/**
 * @brief 昇順で k 番目の値を差分更新する不変量ノードを登録する。
 *
 * 振る舞いは添字付きの式の `Kth` と同じ。
 * @throws nacre::util::Exception 添字付きの式の `Kth` に準ずる。array が既定構築した未発行の配列の場合も。
 * @complexity 添字付きの式の `Median` に準ずる (式ノード数は 1)。
 */
template <ArrayOperand F>
    requires detail::RankLeafValue<detail::LeafValueT<F>>
auto Kth(Model& model, const F& array, const KthRank k) {
    return Kth(model, detail::WrapOperand(array), k);
}

/**
 * @brief キー集合で選んだ表の値のうち、昇順で k 番目の値を計算する不変量ノードを登録する。
 *
 * optional 値の表は有値だけを数える。
 * @post 選択中の有値が k 個未満のとき出力は nullopt となる。
 * @throws nacre::util::Exception 登録時、添字付きの式の束縛検査に失敗した場合。Debug
 *   ビルドでは評価時に、キーが表の範囲外の場合に送出する。
 * @complexity 選択版 `Median` に準ずる。
 */
template <Selection S>
    requires detail::RankLeafValue<detail::SelectedValueT<S>>
Var<std::optional<nacre::util::UnwrapOptionalT<detail::SelectedValueT<S>>>> Kth(Model& model, S selection,
                                                                                    const KthRank k) {
    using Value = detail::SelectedValueT<S>;
    using Result = std::optional<nacre::util::UnwrapOptionalT<Value>>;
    const detail::KthSplit rule{k.Count()};
    const auto in_selection = In(detail::InternKeyed(model, std::move(selection)));
    return detail::RegisterSelectedRankSplit<Result, Value>(
        model, in_selection,
        detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("kth"), in_selection, k.Get()), rule);
}

/**
 * @brief 選択の配列について、ブロックごとのキー集合で選んだ表の値のうち昇順で k 番目の値を 1 ノードで差分維持する
 *        不変量ノードを登録する。
 *
 * `result[b] = 昇順 k 番目 { table[e] : e ∈ S_b }` (S_b はブロック b のキー集合)。
 * @return 選択の配列のブロックと同じキー空間の配列。束縛が動く配列 (`xs[a[t]]` など) はセルの出力への参照
 *   `CellRefArray`。値型は単一の選択版と同じ。
 * @post 有値が k 個未満のブロックの評価時は nullopt になる。
 * @throws nacre::util::Exception 登録時、添字付きの式の束縛検査に失敗した場合。Debug
 *   ビルドでは評価時に、キーが表の範囲外の場合。
 * @complexity 選択の配列版 `Median` に準ずる。
 */
template <SelectionArray S>
    requires detail::RankLeafValue<detail::SelectedValueT<S>>
auto Kth(Model& model, S selection, const KthRank k) {
    using Value = detail::SelectedValueT<S>;
    using Result = std::optional<nacre::util::UnwrapOptionalT<Value>>;
    const detail::KthSplit rule{k.Count()};
    const std::size_t block_count = selection.keys.Count();
    const auto in_selection = In(detail::InternKeyed(model, std::move(selection)));
    return detail::RegisterSelectedRankSplitArray<Result, Value, typename S::block_key_type>(
        model, in_selection,
        detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("kth"), in_selection, k.Get()), rule,
        block_count);
}

/**
 * @brief 添字付きの式 (要素ごとの式) の全キーの値のうち、大きい順に上位 k 件の和を 1 ノードで差分維持する。
 *
 * optional 値の添字付きの式は有値だけを数える。
 * @return 数える値が k 個未満なら全件の和、無ければ `T{}`。
 * @throws nacre::util::Exception 配列の大きさが一致しない場合、式の定数が別モデルで発行された場合、
 *   式のキーのリテラルが宣言済みのキー空間の範囲外の場合 (登録時。Release でも)。Debug ビルドでは評価時に、
 *   式の契約違反、評価値に非有限値 (NaN / ±Inf) が含まれる場合、上位 k 件の整数の和の溢れ、または浮動小数の和が
 *   非有限の場合。
 * @complexity 添字付きの式の `Median` に準ずる。
 * @note 浮動小数点 T では、和を上位へ出入りした値の加減で維持するため、全再計算との厳密一致は保証されない
 *   (`Sum` と同じ注意事項)。
 */
template <IndexedExpr E>
    requires detail::RankLeafValue<typename E::value_type>
Var<nacre::util::UnwrapOptionalT<typename E::value_type>> SumTopK(Model& model, const E& expr, const TopCount k) {
    using Result = nacre::util::UnwrapOptionalT<typename E::value_type>;
    const detail::SumTopKSplit rule{k.Count()};
    const auto binding = detail::BindIndexedExpr(model, expr);
    return detail::RegisterRankSplit<Result>(model, binding,
                                             detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("sum_top_k"),
                                                                               binding.leaf_in, binding.shape, k.Get()),
                                             rule);
}

/**
 * @brief 大きい順に上位 k 件の和を差分更新する不変量ノードを登録する。
 *
 * 振る舞いは添字付きの式の `SumTopK` と同じ。
 * @throws nacre::util::Exception 添字付きの式の `SumTopK` に準ずる。array が既定構築した未発行の配列の場合も。
 * @complexity 添字付きの式の `Median` に準ずる (式ノード数は 1)。
 */
template <ArrayOperand F>
    requires detail::RankLeafValue<detail::LeafValueT<F>>
auto SumTopK(Model& model, const F& array, const TopCount k) {
    return SumTopK(model, detail::WrapOperand(array), k);
}

/**
 * @brief キー集合で選んだ表の値のうち、大きい順に上位 k 件の和を計算する不変量ノードを登録する。
 *
 * optional 値の表は有値だけを数える。
 * @post 選択中の有値が k 個未満のとき出力はその全件の和、有値が無ければ `T{}` となる。
 * @throws nacre::util::Exception 登録時、添字付きの式の束縛検査に失敗した場合。Debug
 *   ビルドでは評価時に、キーが表の範囲外の場合、
 *   上位 k 件の整数の和の溢れ、または浮動小数の和が非有限の場合に送出する。
 * @complexity 選択版 `Median` に準ずる。
 * @note 浮動小数点 T では全再計算との厳密一致は保証されない (`Sum` と同じ注意事項)。
 */
template <Selection S>
    requires detail::RankLeafValue<detail::SelectedValueT<S>>
Var<nacre::util::UnwrapOptionalT<detail::SelectedValueT<S>>> SumTopK(Model& model, S selection, const TopCount k) {
    using Value = detail::SelectedValueT<S>;
    using Result = nacre::util::UnwrapOptionalT<Value>;
    const detail::SumTopKSplit rule{k.Count()};
    const auto in_selection = In(detail::InternKeyed(model, std::move(selection)));
    return detail::RegisterSelectedRankSplit<Result, Value>(
        model, in_selection,
        detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("sum_top_k"), in_selection, k.Get()), rule);
}

/**
 * @brief 選択の配列について、ブロックごとのキー集合で選んだ表の値のうち大きい順に上位 k 件の和を 1 ノードで差分維持
 *        する不変量ノードを登録する。
 *
 * `result[b] = 上位 k 件の和 { table[e] : e ∈ S_b }` (S_b はブロック b のキー集合)。
 * @return 選択の配列のブロックと同じキー空間の配列。束縛が動く配列 (`xs[a[t]]` など) はセルの出力への参照
 *   `CellRefArray`。値型は単一の選択版と同じ。
 * @post 有値が無いブロックの評価時は `T{}` になる。
 * @throws nacre::util::Exception 登録時、添字付きの式の束縛検査に失敗した場合。Debug ビルドでは
 *   評価時に、キーが表の範囲外の場合、上位 k 件の整数の和の溢れ、または浮動小数の和が
 *   非有限の場合。
 * @complexity 選択の配列版 `Median` に準ずる。
 * @note 浮動小数点 T では全再計算との厳密一致は保証されない (`Sum` と同じ注意事項)。
 */
template <SelectionArray S>
    requires detail::RankLeafValue<detail::SelectedValueT<S>>
auto SumTopK(Model& model, S selection, const TopCount k) {
    using Value = detail::SelectedValueT<S>;
    using Result = nacre::util::UnwrapOptionalT<Value>;
    const detail::SumTopKSplit rule{k.Count()};
    const std::size_t block_count = selection.keys.Count();
    const auto in_selection = In(detail::InternKeyed(model, std::move(selection)));
    return detail::RegisterSelectedRankSplitArray<Result, Value, typename S::block_key_type>(
        model, in_selection,
        detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("sum_top_k"), in_selection, k.Get()), rule,
        block_count);
}

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_AGGREGATE_H
