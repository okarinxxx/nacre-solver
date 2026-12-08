#ifndef RADEN_CBLS_MAPPING_H
#define RADEN_CBLS_MAPPING_H

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "raden/cbls/aggregate.h"
#include "raden/cbls/detail/aggregate_guards.h"
#include "raden/cbls/detail/cell_lift.h"
#include "raden/cbls/detail/container_bundle.h"
#include "raden/cbls/detail/container_lift.h"
#include "raden/cbls/detail/derived_key_access.h"
#include "raden/cbls/detail/indexed_expr_binding.h"
#include "raden/cbls/detail/keyed_value.h"
#include "raden/cbls/detail/ordered_inverse.h"
#include "raden/cbls/detail/output_array.h"
#include "raden/cbls/detail/partition_array.h"
#include "raden/cbls/detail/selection_changes.h"
#include "raden/cbls/detail/zip_array.h"
#include "raden/cbls/diff.h"
#include "raden/cbls/key_space.h"
#include "raden/cbls/membership_op.h"
#include "raden/cbls/model.h"
#include "raden/cbls/ordered_container.h"
#include "raden/cbls/ordered_op.h"
#include "raden/cbls/partition_set.h"
#include "raden/cbls/permutation.h"
#include "raden/cbls/select.h"
#include "raden/cbls/set.h"
#include "raden/cbls/var_expr.h"
#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/id_vector.h"
#include "raden/util/traits.h"

namespace raden::cbls {

namespace detail {

template <IndexedExpr E>
struct IndexedCumulativeImpl {
    using Layout = IndexedLayout<E>;
    using Key = typename Layout::Key;
    using T = raden::util::UnwrapOptionalT<typename E::value_type>;
    static constexpr bool kOptional = raden::util::IsOptionalV<typename E::value_type>;

    template <class Refs>
    static T Contribution(const E& expr, const VarAccessor& va, const Refs& refs, const Key key) {
        if constexpr (kOptional) {
            return OrZero(Layout::EvalCur(expr, va, refs, key));
        } else {
            return Layout::EvalCur(expr, va, refs, key);
        }
    }

    template <class Refs, class Dest>
    static void Rewrite(const E& expr, VarAccessor& va, const Refs& refs, Dest& dest, std::size_t start,
                        const std::size_t n) {
        if (start >= n) return;
        WrappingSum<T> running;
        T value{};
        if (start == 0) {
            running = WrappingSum<T>(Contribution(expr, va, refs, Key::FromIndex(0)));
            value = running.Get();
            va.SetValue(dest[Key::FromIndex(0)], value);
            start = 1;
        } else {
            value = va.GetValue(dest[Key::FromIndex(start - 1)]);
            running = WrappingSum<T>(value);
        }
        for (std::size_t i = start; i < n; ++i) {
            const Key key = Key::FromIndex(i);
            running.Add(Contribution(expr, va, refs, key));
            value = running.Get();
            va.SetValue(dest[key], value);
        }
        CheckFiniteResult(value, "Cumulative の累積結果");
    }

    template <class Refs>
    static std::size_t MinChanged(const Refs& refs, const std::size_t n) {
        std::size_t min_idx = n;
        for (const Key key : Layout::ChangedKeys(refs)) min_idx = std::min(min_idx, key.ToIndex());
        return min_idx;
    }
};

template <raden::util::StrongIdType Key, class Value>
struct SelectionCumulative {
    using T = raden::util::UnwrapOptionalT<Value>;
    static constexpr bool kOptional = raden::util::IsOptionalV<Value>;

    template <class Source>
    static T Contribution(const VarAccessor& va, const Source& source, const Key key) {
        if constexpr (kOptional) {
            return OrZero(SelectionChanges::CurOf(va, source, key));
        } else {
            return SelectionChanges::CurOf(va, source, key);
        }
    }

    template <class Source>
    static std::size_t RankOf(const Source& source, const Key key) {
        if constexpr (OrderedKeySource<Source>) {
            return source.keys.contains(key) ? source.keys.GetPosition(key) : source.size();
        } else if constexpr (requires { source.keys.Rank(key); }) {
            return source.keys.Rank(key);
        } else {
            return static_cast<std::size_t>(std::lower_bound(source.keys.begin(), source.keys.end(), key) -
                                            source.keys.begin());
        }
    }

    template <class Source, class Dest>
    static void Rewrite(VarAccessor& va, const Source& source, Dest& dest, const std::size_t start,
                        const std::size_t settled_after) {
        const std::size_t n = source.size();
        if (start >= n) return;
        auto it = KeysIteratorAt(source.keys, start == 0 ? 0 : start - 1);
        WrappingSum<T> running;
        T value{};
        if (start == 0) {
            running = WrappingSum<T>(Contribution(va, source, *it));
            value = running.Get();
            va.SetValue(dest[*it], value);
        } else {
            value = va.GetValue(dest[*it]);
            running = WrappingSum<T>(value);
        }
        ++it;
        for (std::size_t i = start == 0 ? 1 : start; i < n; ++i, ++it) {
            const Key key = *it;
            running.Add(Contribution(va, source, key));
            value = running.Get();
            if (i == settled_after + 1 && value == va.GetValue(dest[key])) break;
            va.SetValue(dest[key], value);
        }
        CheckFiniteResult(value, "Cumulative の累積結果");
    }

    template <class Source, class Dest>
    static void Full(VarAccessor& va, const Source& source, Dest& dest) {
        for (const Key key : dest.GetKeys()) va.SetValue(dest[key], T{});
        Rewrite(va, source, dest, 0, source.size());
    }

    template <class Source, class Dest>
    static void Update(VarAccessor& va, const Source& source, Dest& dest) {
        std::size_t start = source.size();
        std::size_t last = 0;
        const auto touch = [&](const Key key) {
            const std::size_t rank = RankOf(source, key);
            start = std::min(start, rank);
            last = std::max(last, rank);
        };
        SelectionChanges::ForEachChurnedOf(source, touch, [&](const Key key) {
            if (!source.contains(key)) va.SetValue(dest[key], T{});
            touch(key);
        });
        if (SelectionChanges::NeedsFullScanOf(va, source)) [[unlikely]] {
            Rewrite(va, source, dest, 0, source.size());
            return;
        }
        if constexpr (OrderedKeySource<Source>) {
            const AffectedIndexRange range = source.keys.OrderAffectedRange();
            start = std::min(start, range.min_index);
            last = std::max(last, range.max_index);
        }
        SelectionChanges::ForEachChangedOf(va, source, touch);
        Rewrite(va, source, dest, start, last);
    }
};

template <class InSel>
auto RegisterSelectionCumulative(Model& model, const InSel& in_selection) {
    using S = std::remove_cvref_t<std::tuple_element_t<0, decltype(in_selection.tuple_)>>;
    using Key = typename S::key_type;
    using Impl = SelectionCumulative<Key, detail::SelectedValueT<S>>;
    using T = typename Impl::T;
    const InvariantKey key = detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("cumulative"), in_selection);
    const std::size_t n = model.GetKeySpace<Key>().size();
    const bool already_built = detail::OutputArrayBuilt<T>(model, key, n);
    raden::util::IdVector<Key, Var<T>> dest_vars(n);
    for (const auto k : dest_vars.GetKeys()) {
        dest_vars[k] = detail::DerivedKeyAccess::GetOrAddDerivedVar<T>(model, key.Indexed(k.ToIndex()));
    }
    if (already_built) return IssueOutputArray(model, std::move(dest_vars));

    model.GetOrAddInvariant(
        detail::LibraryLabel("cumulative"), in_selection, Out(dest_vars), Work(),
        [](VarAccessor& va, PropagationMode mode, const auto& inputs, auto& output_refs, const auto&) {
            const auto& source = std::get<0>(inputs);
            auto& [dest] = output_refs;
            if (mode == PropagationMode::Full) [[unlikely]] {
                Impl::Full(va, source, dest);
                return;
            }
            Impl::Update(va, source, dest);
        });

    return IssueOutputArray(model, std::move(dest_vars));
}

template <class Impl>
struct SelectionCumulativeArrayCore {
    using T = typename Impl::T;
    static constexpr std::size_t kCellOutputs = 1;
    static constexpr bool kReadsOrder = true;

    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        Impl::Full(va, block, std::get<0>(outs)[k]);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        Impl::Update(va, block, std::get<0>(outs)[k]);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Replace(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Update(va, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Build(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        Impl::Rewrite(va, block, std::get<0>(outs)[k], 0, block.size());
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Clear(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& dest = std::get<0>(outs)[k];
        block.keys.ForEachAtStart([&](const typename Block::Key key) { va.SetValue(dest[key], T{}); });
    }
    template <class BlockKey, class Outs, class Works>
    void Reset(VarAccessor& va, const BlockKey k, Outs& outs, const Works&) const {
        auto& dest = std::get<0>(outs)[k];
        for (const auto key : dest.GetKeys()) va.SetValue(dest[key], T{});
    }
};

template <class InSel>
auto RegisterSelectionArrayCumulative(Model& model, const InSel& in_selection, const std::size_t block_count) {
    using S = std::remove_cvref_t<std::tuple_element_t<0, decltype(in_selection.tuple_)>>;
    using Key = typename S::key_type;
    using BlockKey = typename S::block_key_type;
    using Impl = SelectionCumulative<Key, detail::SelectedValueT<S>>;
    using T = typename Impl::T;
    const InvariantKey key = detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("cumulative"), in_selection);
    const std::size_t n = model.GetKeySpace<Key>().size();
    return std::get<0>(RegisterLiftedArray<BlockKey>(model, "cumulative", in_selection, block_count,
                                                     SelectionCumulativeArrayCore<Impl>{},
                                                     std::tuple{LiftedOutputArray<Key, T>{key, n}}, std::tuple{}));
}

}  // namespace detail

/**
 * @brief 添字付きの式 (要素ごとの式) の値を要素ごとの派生変数群として 1 ノードで維持する。
 *        スカラーの定数・変数の葉はキー全体へブロードキャストする。同一の式 (形・入力変数・定数の内容) に対して
 *        複数回呼んでもノード登録をスキップし既存の変数を返す。
 * @tparam E 添字付きの式の型。value_type は bool でもよい (条件の配列)。optional 値の
 *   添字付きの式は要素ごとの optional 変数に実体化する。
 * @param model 不変量ノードを登録するモデル。
 * @param expr 添字付きの式。全ての配列 (変数・定数) は同一サイズであること (空でもよい)。
 * @return 式の値を保持する派生変数群 (配列と同サイズ・同キー空間)。空の配列なら空の配列 (ノードは登録しない)。
 * @invariant 登録した不変量ノードは全 key で dest[key] == f_key を保持する。
 * @throws raden::util::Exception 配列の大きさが一致しない場合、式のキーのリテラルが宣言済みのキー空間の範囲外の
 *   場合 (登録時。Release でも)。
 *   また Debug ビルドでは評価時に式の契約違反 (0 除算・非有限・オーバーフロー) を検出した場合。
 * @complexity 初回 O(N × 式ノード数)、差分更新 O(Σ|変更キー| × 式ノード数)。
 *   想定規模は配列の大きさ N = 10〜10⁵ (典型 10³)、変更キー数 1〜N (典型は数件、伝播の下流では多数)、
 *   葉の数 1〜8 (典型 1〜2)。
 */
template <IndexedExpr E>
VarArray<IndexKeyOfT<E>, typename E::value_type> ToVar(Model& model, const E& expr) {
    return detail::IndexedToVar(model, expr);
}

/**
 * @brief 添字付きの式 (要素ごとの式) の前方累積を要素ごとの派生変数群として 1 ノードで維持する。
 *        result[i] = Σ_{j ≤ i} f_j (f_j はキー j の式の値)。スカラーの定数・変数の葉はキー全体へブロードキャスト
 *        する。同一の式 (形・入力変数・定数の内容) に対して複数回呼んでもノード登録をスキップし既存の変数を返す。
 * @tparam E 添字付きの式の型。変数配列を 1 つ以上含み、value_type は += が可能な算術型 (bool 不可) か、その optional
 *   (nullopt の要素は寄与 0 として無視し、出力は optional でない) であること。
 * @param model 不変量ノードを登録するモデル。
 * @param expr 添字付きの式。全ての配列 (変数・定数) は同一サイズであること (空でもよい)。
 * @return 累積の派生変数群 (配列と同サイズ・同キー空間)。空の配列なら空の配列。
 * @invariant 登録した不変量ノードは全 i で result[i] == Σ_{j ≤ i} f_j を保持する。
 * @throws raden::util::Exception 配列の大きさが一致しない場合。
 *   また Debug ビルドでは評価時に、ある位置の累積が整数の値型に収まらない場合、または浮動小数の累積結果が
 *   非有限 (NaN / ±Inf) となる場合。
 * @complexity 初回 O(N × 式ノード数)、差分更新 O((N - 変更キーの最小位置) × 式ノード数)。
 *   想定規模は配列の大きさ N = 10〜10⁵ (典型 10³)、葉の数 1〜8 (典型 1〜2)。
 */
template <IndexedExpr E>
    requires detail::AccumulableLeafValue<typename E::value_type>
VarArray<IndexKeyOfT<E>, raden::util::UnwrapOptionalT<typename E::value_type>> Cumulative(Model& model,
                                                                                              const E& expr) {
    using Impl = detail::IndexedCumulativeImpl<E>;
    using T = typename Impl::T;
    using Key = IndexKeyOfT<E>;

    const auto binding = detail::BindIndexedExpr(model, expr);
    const detail::InvariantKey key = binding.MakeKey(model, detail::LibraryLabel("cumulative"));
    const bool already_built = detail::OutputArrayBuilt<T>(model, key, binding.size);

    raden::util::IdVector<Key, Var<T>> result_vars(binding.size);
    for (const auto k : result_vars.GetKeys()) {
        result_vars[k] = detail::DerivedKeyAccess::GetOrAddDerivedVar<T>(model, key.Indexed(k.ToIndex()));
    }
    if (already_built) return detail::IssueOutputArray(model, std::move(result_vars));

    model.GetOrAddInvariant(detail::LibraryLabel("cumulative"), binding.in, Out(result_vars), Work(),
                            [expr = binding.expr, n = binding.size](VarAccessor& va, PropagationMode mode,
                                                                    const auto& refs, auto& out, const auto&) {
                                auto& [dest] = out;
                                if (mode == PropagationMode::Full || Impl::Layout::AnyScalarChanged(va, refs))
                                    [[unlikely]] {
                                    Impl::Rewrite(expr, va, refs, dest, 0, n);
                                    return;
                                }
                                Impl::Rewrite(expr, va, refs, dest, Impl::MinChanged(refs, n), n);
                            });

    return detail::IssueOutputArray(model, std::move(result_vars));
}

/**
 * @brief 配列の前方累積和を差分更新する不変量ノードを登録する。result[i] = Σ_{j ≤ i} array[j]。
 * @tparam F 平坦な変数配列 `VarArray<Key, T>` または定数配列 `ConstArray<Key, T>`。
 *   T は += が可能な算術型 (bool 不可)。
 * @param model 不変量ノードを登録するモデル。
 * @param array 入力の配列。
 * @return 累積和の変数配列 (入力と同サイズ・同キー空間)。
 * @throws raden::util::Exception 配列が未発行 (発行元モデルの不一致) の場合。
 */
template <ArrayOperand F>
    requires detail::AccumulableLeafValue<detail::LeafValueT<F>>
auto Cumulative(Model& model, const F& array) {
    return Cumulative(model, detail::WrapOperand(array));
}

/**
 * @brief 選択 (表 + キー集合) の前置累積を表のキー空間全体の派生変数群として 1 ノードで維持する。
 *        選択中のキーを走査順 (集合キーは昇順、Sequence / Permutation のキーと定数のキーの順序は容器の順) に並べた
 *        前置累積 `result[k] = Σ_{j ≤ k in 走査順, j ∈ keys} table[j]` を書き、選択外のキーは `T{}`。順列キーでは
 *        経路順の前置累積になる。表は変数表・定数表・添字付きの式のいずれでもよく、optional 値の nullopt は寄与 0
 *        として無視する。同一の選択に対して複数回呼んでもノード登録をスキップし既存の変数群を返す。
 * @tparam S 選択記述子型 (値型は += が可能な bool 以外の型、またはその optional)。
 * @param model 不変量ノードを登録するモデル。
 * @param selection 選択記述子。
 * @return 前置累積を保持する派生変数群 (表のキー空間全体)。
 * @pre 表のキー型のキー空間が宣言済みであること。
 * @throws raden::util::Exception Debug ビルドで、ある位置の累積が整数の値型に収まらないこと・非有限を検出した場合。
 * @complexity 初回 O(|キー空間| + |keys|)、差分更新 O(|keys| - 影響の先頭順位 + |出入り| log |keys|)。
 *   想定規模はキー空間のサイズ N = 10〜10⁵ (典型 10³)、|keys| = 1〜N (典型 N)、
 *   出入りの数 1〜|keys| (典型は数件、伝播の下流では多数)。
 */
template <Selection S>
    requires detail::AccumulableLeafValue<detail::SelectedValueT<S>>
auto Cumulative(Model& model, S selection) {
    return detail::RegisterSelectionCumulative(model, In(detail::InternKeyedInOrder(model, std::move(selection))));
}

/**
 * @brief 選択の配列について、ブロックごとの前置累積 (各ブロックは表のキー空間全体) を 1 ノードで維持する。
 *        各ブロックの値は単一の選択版と同じ。同一入力に対して複数回呼んでもノード登録をスキップし既存の変数群を返す。
 * @tparam S 選択の配列の記述子型。
 * @param model 不変量ノードを登録するモデル。
 * @param selection 選択の配列の記述子。
 * @return ブロックごとの前置累積の配列 (`VarArray<BlockKey, VarArray<Key, T>>`。束縛が動く配列 (`seqs[a[t]]` など) は
 *   セルの出力への参照 `CellRefArray<BlockKey, VarArray<Key, T>>`)。
 * @pre 表のキー型のキー空間が宣言済みであること。
 * @complexity 初回 O(ブロック数 × |キー空間|)。差分更新は対象ブロックごとに単一の選択版と同じ。
 *   想定規模はブロック数 K = 1〜10³ (典型 10〜10²)、キー空間のサイズ N = 10〜10⁵ (典型 10³) で K × N ≤ 10⁶。
 * @note 出力はブロックごとにキー空間全体の派生変数を持つ。K = 10³、N = 10⁵ では 10⁸ 変数となり、
 *   変数ごとの管理費 (名前・索引・値) で数十 GB に達する。
 */
template <SelectionArray S>
    requires detail::AccumulableLeafValue<detail::SelectedValueT<S>>
auto Cumulative(Model& model, S selection) {
    const std::size_t block_count = selection.keys.Count();
    return detail::RegisterSelectionArrayCumulative(model, detail::InternInputs(model, In(std::move(selection))),
                                                    block_count);
}

namespace detail {

template <class Key, class C, class RmapRefs>
struct ReverseMapInsertWriter {
    VarAccessor& va;
    const C& member;
    const Key key;
    RmapRefs& rmap_refs;

    void operator()(const typename C::value_type elem) const {
        if (member.contains(elem)) va.SetValue(rmap_refs[elem], key);
    }
};

struct IgnoreMembershipElem {
    template <class T>
    void operator()(const T) const noexcept {}
};

template <class Key, class C, class SetRefs, class RmapRefs>
void WriteReverseMapDiff(VarAccessor& va, const SetRefs& set_refs, RmapRefs& rmap_refs) {
    for (const Key key : set_refs.Changed()) {
        const C& member = va.GetValue(set_refs[key]);
        KeysViewOf(member).ForEachMembershipChange(ReverseMapInsertWriter<Key, C, RmapRefs>{va, member, key, rmap_refs},
                                                   IgnoreMembershipElem{});
    }
}

template <class Key, class C>
    requires PartitionArrayMember<C> && KeyContainer<C>
VarArray<typename C::value_type, Key> RegisterReverseMap(Model& model, const VarArray<Key, C>& vars) {
    using T = typename C::value_type;

    const KeySpace<T> elem_space = model.GetKeySpace<T>();
    const std::size_t elem_space_size = elem_space.size();
    if (elem_space_size == 0) [[unlikely]] {
        throw raden::util::Exception("要素のキー空間が空です。逆引きのドメインを構成できません。");
    }

    const InvariantKey key = detail::DerivedKeyAccess::MakeKey(model, LibraryLabel("reverse_map"), In(vars));

    raden::util::IdVector<T, Var<Key>> rmap_vars(elem_space_size);
    for (const auto elem : rmap_vars.GetKeys()) {
        rmap_vars[elem] = detail::DerivedKeyAccess::GetOrAddDerivedVar<Key>(model, key.Indexed(elem.ToIndex()));
    }

    model.GetOrAddInvariant(
        LibraryLabel("reverse_map"), In(Diff(vars)), Out(rmap_vars), Work(),
        [](VarAccessor& va, PropagationMode mode, const auto& input_refs, auto& output_refs, const auto&) {
            const auto& [set_refs] = input_refs;
            auto& [rmap_refs] = output_refs;

            if (mode == PropagationMode::Full) [[unlikely]] {
                for (const auto key : set_refs.GetKeys()) {
                    for (const T& elem : va.GetValue(set_refs[key])) {
                        va.SetValue(rmap_refs[elem], key);
                    }
                }
                return;
            }

            WriteReverseMapDiff<Key, C>(va, set_refs, rmap_refs);
        });

    return IssueOutputArray(model, std::move(rmap_vars));
}

}  // namespace detail

/**
 * @brief 分割の配列から要素→所属キーのスカラー逆引きを差分維持する不変量ノードを登録する。
 *        分割の配列は添字なしの変数配列 `VarArray<Key, C>` か素の葉 `parts[t]` で受け、どちらも同じノードになる。
 *        キーの部分集合で引く形 (`parts[ca[t]]` / `Select(parts, keys)`) と束縛が動く形 (`parts[a[t]]` / 容器値の
 *        If) は受けない。同一の配列に対して複数回呼んでもノード登録をスキップし既存の変数を返す。
 * @tparam X 分割の配列の形 (容器は PartitionSet / PartitionSequence)。
 * @param model 不変量ノードを登録するモデル。
 * @param vars 分割の配列 (Key→ブロック)。
 * @return 逆引きマッピングの変数 (要素→Key)。
 * @pre 要素 ID 型のキー空間が model に宣言済みであること。
 * @post 戻り値の要素数は要素のキー空間のサイズに等しい。各キー elem について rmap[elem] には
 *   elem を含むブロックのキーが格納される。
 * @throws raden::util::Exception vars が未発行 (発行元モデルの不一致)、または要素のキー空間が未宣言か空の場合。
 * @complexity 初回 O(全要素数)、差分更新 O(変更ブロックの操作数 × 在籍判定)。
 *   想定規模は要素数 N = 10〜10⁵ (典型 10³)、変更ブロックの操作数 1〜N (典型は数件、伝播の下流では多数)。
 */
template <detail::ContainerBundleArray X>
    requires(detail::kContainerBundleIsVar<X> && detail::kContainerBundleIsDense<X> &&
             PartitionArrayMember<detail::ContainerBundleContainerT<X>>)
VarArray<typename detail::ContainerBundleContainerT<X>::value_type, detail::ContainerBundleIndexT<X>> ReverseMap(
    Model& model, const X& vars) {
    return detail::RegisterReverseMap(model,
                                      detail::IssueArrayWithoutGroup(model, detail::BundleVarsOf(model, vars),
                                                                     detail::ArrayKeySpace::LeaveOuterUndeclared));
}

namespace detail {

template <class Order, class Write>
void ForEachPositionWrite(const Order& order, const bool full, Write&& write) {
    const std::size_t len = order.size();
    std::size_t first = 0;
    std::size_t last = len;
    if (!full) {
        if (len == 0 || !order.OrderTouched()) return;
        const AffectedIndexRange range = order.OrderAffectedRange();
        first = range.min_index;
        if (first >= len) return;
        last = order.SizeAtStart() == len ? std::min(range.max_index, len - 1) + 1 : len;
    }
    if (first >= last) return;
    auto it = KeysIteratorAt(order, first);
    for (std::size_t i = first; i < last; ++i, ++it) write(*it, i);
}

template <class X>
struct PositionContainer {
    using type = ContainerOfArgT<X>;
};
template <raden::util::StrongIdType K, class C>
struct PositionContainer<VarArray<K, C>> {
    using type = C;
};
template <raden::util::StrongIdType K, class C>
struct PositionContainer<ConstArray<K, C>> {
    using type = C;
};
template <class X>
using PositionContainerT = typename PositionContainer<X>::type;

template <class X>
using PositionValueT =
    std::conditional_t<PermutationContainer<PositionContainerT<X>> && !ContainerKeyPolicyT<X>::kIsOptional, std::size_t,
                       std::optional<std::size_t>>;

template <raden::util::StrongIdType Key, class T>
struct PositionCore {
    static constexpr std::size_t kCellOutputs = 1;
    static constexpr bool kReadsOrder = true;

    std::size_t max_elem;

    template <class View>
    raden::util::IdVector<Key, T> Value(const View& order) const {
        raden::util::IdVector<Key, T> values(max_elem, T{});
        ForEachPositionWrite(order, true, [&](const Key elem, const std::size_t i) { values[elem] = T{i}; });
        return values;
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Reset(va, k, outs, works);
        Build(va, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        const auto& order = block.keys;
        auto& targets = std::get<0>(outs)[k];
        order.ForEachMembershipChange([](Key) {},
                                      [&](const Key elem) {
                                          if (!order.contains(elem)) va.SetValue(targets[elem], T{});
                                      });
        ForEachPositionWrite(order, false,
                             [&](const Key elem, const std::size_t i) { va.SetValue(targets[elem], T{i}); });
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Replace(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Update(va, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Build(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& targets = std::get<0>(outs)[k];
        ForEachPositionWrite(block.keys, true,
                             [&](const Key elem, const std::size_t i) { va.SetValue(targets[elem], T{i}); });
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Clear(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& targets = std::get<0>(outs)[k];
        block.keys.ForEachAtStart([&](const Key elem) { va.SetValue(targets[elem], T{}); });
    }
    template <class BlockKey, class Outs, class Works>
    void Reset(VarAccessor& va, const BlockKey k, Outs& outs, const Works&) const {
        auto& targets = std::get<0>(outs)[k];
        for (const Key elem : targets.GetKeys()) va.SetValue(targets[elem], T{});
    }
};

template <OrderedContainerArgument X>
auto LiftPosition(Model& model, const X& order) {
    using Key = typename ContainerKeyPolicyT<X>::key_type;
    using T = PositionValueT<X>;
    const std::size_t max_elem = model.GetKeySpace<Key>().size();
    CheckContainerKeySpace(model, order, max_elem);
    return LiftContainerArray<Key, T>(model, "position", order, max_elem, PositionCore<Key, T>{max_elem}, std::tuple{});
}

template <class Key, class C>
    requires PartitionArrayMember<C> && OrderedContainer<C>
VarArray<typename C::value_type, std::size_t> RegisterPartitionPosition(Model& model, const VarArray<Key, C>& vars) {
    using T = typename C::value_type;

    const std::size_t elem_space_size = model.GetKeySpace<T>().size();
    const InvariantKey key = detail::DerivedKeyAccess::MakeKey(model, LibraryLabel("partition_position"), In(vars));

    raden::util::IdVector<T, Var<std::size_t>> position_vars(elem_space_size);
    for (const auto elem : position_vars.GetKeys()) {
        position_vars[elem] =
            detail::DerivedKeyAccess::GetOrAddDerivedVar<std::size_t>(model, key.Indexed(elem.ToIndex()));
    }
    if (elem_space_size == 0) return IssueOutputArray(model, std::move(position_vars));

    model.GetOrAddInvariant(
        LibraryLabel("partition_position"), In(Diff(vars)), Out(position_vars), Work(),
        [](VarAccessor& va, PropagationMode mode, const auto& input_refs, auto& output_refs, const auto&) {
            const auto& [set_refs] = input_refs;
            auto& [position_refs] = output_refs;
            const auto write = [&](const T elem, const std::size_t i) { va.SetValue(position_refs[elem], i); };

            if (mode == PropagationMode::Full) [[unlikely]] {
                for (const auto block : set_refs.GetKeys()) {
                    ForEachPositionWrite(KeysViewOf(va.GetValue(set_refs[block])), true, write);
                }
                return;
            }
            for (const Key block : set_refs.Changed()) {
                ForEachPositionWrite(KeysViewOf(va.GetValue(set_refs[block])), false, write);
            }
        });

    return IssueOutputArray(model, std::move(position_vars));
}

}  // namespace detail

/**
 * @brief 順序の各要素について、順序内の位置 (先頭が 0) を差分維持する不変量ノードを登録する。
 * @note 同じ入力に対して複数回呼んでもノード登録をスキップし、既存の変数を返す。定数の順序はノードを作らず定数配列で
 *   返す。キーが「無」の順序は空の順序として扱う。
 * @note 値は `Cumulative(model, Select(ones, order)) - 1` (ones は定数 1 の表) と同じだが、不在の要素は `-1` ではなく
 *   nullopt になる。
 * @tparam X 順序容器の役割 (`detail::OrderedContainerArgument`)。順序の変数 `Var<Permutation<K>>` /
 *   `Var<Sequence<K>>`、定数の順序、または順序の配列を位置・キーで引いた形 (`xs[t]` / `xs[a[t]]` / `cs[t]` /
 *   `If(...)` など)。分割の配列 (`PartitionSequence`) は別の多重定義で受ける。添字なしの順序の配列はコンパイル時に
 *   拒み、添字の形へ案内する。
 * @param model 不変量ノードを登録するモデル。
 * @param order 位置を読む順序。
 * @return 単一の順序なら要素ごとの位置の変数配列 (キー空間全体。定数の順序なら `ConstArray`)。値型は、順列で
 *   キーが「無」にならない形なら `std::size_t`、それ以外 (Sequence・キーが optional の形) なら
 *   `std::optional<std::size_t>`。順序の配列なら `VarArray<位置, VarArray<K, 上記の値型>>` (束縛が動く配列
 *   (`xs[a[t]]` など) はセルの出力への参照 `CellRefArray`)。
 * @pre 主入力が派生変数の順列 (配列のメンバー・キーで差し替わる候補を含む) なら、どれも長さが要素のキー空間の大きさと
 *   等しいこと。登録時に照合しない。
 * @post 順序に居る要素 e の出力は、順序の中での e の位置 (`GetPosition(e)`)。順序に居ない要素の出力は nullopt。
 * @invariant 登録したノードは伝播ごとに、全要素で pos[e] == (e が順序の何番目か) を保持する。
 * @throws raden::util::Exception 主入力の変数が未登録の場合。要素のキー空間が未宣言の場合 (変数の順序を含む)。
 *   主入力の順列 (派生変数の順列は除く) の長さが要素のキー空間の大きさと違う場合。
 * @complexity 登録 O(max_elem) (配列は位置またはセルごとに O(max_elem))、初回は Permutation で O(順序長)、
 *   Sequence で O(max_elem)。差分更新は O(max_idx - min_idx + 1)、順序の長さが変わる伝播では
 *   O(順序長 - min_idx)。いずれも操作履歴を読む O(操作件数) が加わる。
 *   想定規模は要素数 max_elem = 10〜10⁵ (典型 10³〜10⁴)、
 *   順序長 1〜max_elem (典型 max_elem、複数の順序では 1〜10³ で典型 10〜10²)、
 *   影響区間の幅 max_idx - min_idx = 1〜順序長 (典型 数件、一様な手では順序長/3)。
 *   束縛で順序が替わる形は、組の作り直しで O(新旧の順序長) が加わる。
 * @note 順序の配列のメモリは位置ごとに O(max_elem) 変数、つまりメンバー数 × 要素数 (位置の数 10³、
 *   max_elem = 3 × 10⁴ で 10 GB 前後)。
 */
template <detail::OrderedContainerArgument X>
    requires(!PartitionArrayMember<detail::PositionContainerT<X>>)
auto Position(Model& model, const X& order) {
    return detail::LiftPosition(model, order);
}

/**
 * @brief 分割の配列 (`PartitionSequence`) の各要素について、所属する経路の中での位置 (先頭が 0) を差分維持する不変量
 *        ノードを登録する。所属する経路は `ReverseMap` で読む。
 * @note 分割の配列は添字なしの変数配列 `VarArray<RouteKey, PartitionSequence<K>>` か素の葉 `parts[t]` で受け、どちらも
 *   同じノードになる。キーの部分集合で引く形 (`parts[ca[t]]` / `Select(parts, keys)`) と束縛が動く形 (`parts[a[t]]` /
 *   容器値の If) は `ReverseMap` と同様に受けない。同じ配列に対して複数回呼んでもノード登録をスキップし、既存の変数
 *   を返す。要素のキー空間が空なら、ノードを作らず空の配列を返す。
 * @param model 不変量ノードを登録するモデル。
 * @param routes 分割の配列 (RouteKey → 経路)。
 * @return 要素ごとの経路内の位置の変数配列 (`VarArray<K, std::size_t>`)。分割の不変条件で各要素はちょうど 1 本の経路に
 *   属するので、optional ではない。
 * @pre 要素 ID 型のキー空間が model に宣言済みであること。
 * @post 戻り値の要素数は要素のキー空間のサイズに等しい。各要素 e について pos[e] は、e を含む経路の中の e の位置。
 * @invariant 登録したノードは伝播ごとに、全要素で pos[e] == (e が所属する経路の何番目か) を保持する。
 * @throws raden::util::Exception routes が未発行 (発行元モデルの不一致)、または要素のキー空間が未宣言の場合。
 * @complexity 登録 O(max_elem)、初回 O(max_elem)。差分更新は、変更された経路ごとに O(max_idx - min_idx + 1)
 *   (経路の長さが変わる伝播では O(経路長 - min_idx)) と、その経路の操作件数を足したもの。
 *   想定規模は要素数 max_elem = 10〜10⁵ (典型 10³)、経路数 1〜10³ (典型 10〜10²)、
 *   経路長 1〜max_elem (典型 10〜10²)、変更された経路数 1〜経路数 (典型 1〜2)、
 *   影響区間の幅 max_idx - min_idx = 1〜経路長 (典型 数件、一様な手では経路長/3)。
 */
template <detail::ContainerBundleArray X>
    requires(detail::kContainerBundleIsVar<X> && detail::kContainerBundleIsDense<X> &&
             PartitionArrayMember<detail::ContainerBundleContainerT<X>> &&
             OrderedContainer<detail::ContainerBundleContainerT<X>>)
VarArray<typename detail::ContainerBundleContainerT<X>::value_type, std::size_t> Position(Model& model,
                                                                                          const X& routes) {
    return detail::RegisterPartitionPosition(
        model, detail::IssueArrayWithoutGroup(model, detail::BundleVarsOf(model, routes),
                                              detail::ArrayKeySpace::LeaveOuterUndeclared));
}

namespace detail {

template <class X>
concept InverseArgument = kKeyedValueIsArray<X> && AssignmentValue<KeyedValueTypeT<X>> &&
                          (!SetContainer<KeyedValueTypeT<X>> || kKeyedValueByReference<X>);

template <raden::util::StrongIdType Item, AssignmentValue A, class S = SetStorage<Item>>
struct InverseCore {
    using U = AssignmentGroup<A>;
    using work_types = std::tuple<std::vector<U>, std::vector<U>>;

    KeySpace<U> group_space;

    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& sets = std::get<0>(outs)[k];
        raden::util::IdVector<U, std::vector<Item>> buckets(sets.size());
        for (const Item e : block.keys) {
            const auto& value = block.lookup.template Read<0>(va, e);
            for (const U g : GroupsOf(value)) buckets.at(g).push_back(e);
        }
        for (const U g : sets.GetKeys()) va.RebuildValue(sets[g], Set<Item, S>(buckets[g]));
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        if (SelectionChanges::NeedsFullScanOf(va, block)) [[unlikely]] {
            Replace(va, k, outs, works, block);
            return;
        }
        auto& sets = std::get<0>(outs)[k];
        for (const Item e : block.TriggeredKeys(0, Block::kElemChannelCount))
            Transition(va, block.lookup, works, e, sets);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Replace(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        auto& sets = std::get<0>(outs)[k];
        for (const Item e : block.keys) Transition(va, block.lookup, works, e, sets);
    }

   private:
    template <class Lookup, class Works, class Sets>
    static void Transition(VarAccessor& va, const Lookup& lookup, const Works& works, const Item e, Sets& sets) {
        if constexpr (SetContainer<A>) {
            auto& joined = va.MutateValue(std::get<0>(works));
            auto& left = va.MutateValue(std::get<1>(works));
            CollectNetMembershipChanges(lookup.template Read<0>(va, e), joined, left);
            for (const U g : left) va.MutateValue(sets[g]).Erase(e);
            for (const U g : joined) va.MutateValue(sets[g]).Insert(e);
        } else {
            const A prev = lookup.template ReadPrev<0>(va, e);
            const A cur = lookup.template Read<0>(va, e);
            if (prev == cur) return;
            for (const U g : GroupsOf(prev)) va.MutateValue(sets[g]).Erase(e);
            for (const U g : GroupsOf(cur)) va.MutateValue(sets[g]).Insert(e);
        }
    }
};

template <template <class> class OutSet, InverseArgument X>
auto LiftInverse(Model& model, const X& assignment_arg) {
    using Item = KeyedValueKeyT<X>;
    using A = KeyedValueTypeT<X>;
    using U = AssignmentGroup<A>;
    using R = OutSet<Item>;
    static_assert(SetContainer<R>,
                  "順序を取らない Inverse の出力の型には集合の型 (Set / BitmapSet) を指定してください。");
    const KeySpace<U> group_space = model.GetKeySpace<U>();
    if (group_space.empty()) [[unlikely]] {
        throw raden::util::Exception("グループ数が 0 です。");
    }
    decltype(auto) assignment = AsKeyedCollection<Item>(model, assignment_arg);
    const std::size_t item_count = *KeyedValueSizeOf(assignment);
    auto table = MakeKeyedValueTable<Item>(model, item_count, assignment);
    std::vector<Item> keys;
    keys.reserve(item_count);
    for (std::size_t i = 0; i < item_count; ++i) keys.push_back(Item::FromIndex(i));
    return LiftSelectionAs(
        model, "inverse", MakeSelection(std::move(table), ConstKeys<Item>(std::move(keys), detail::Issuer::Internal())),
        ArrayOutput<U, R>{group_space.size()}, InverseCore<Item, A, typename SetStorageOf<R>::type>{group_space},
        std::tuple{}, group_space.size());
}

}  // namespace detail

/**
 * @brief 割当の逆像 (群 → その群に割り当てられた要素の集合) を差分維持する不変量ノードを登録する。
 *        割当は要素をキーとする添字付きの式 (素の葉 `assign[t]` / `cassign[t]`、二段の引き `定数表[assigns[t]]`、
 *        `Field` で射影した値、`If(flip, swapped[t], plain[t])` など) か、添字なしの変数配列 `VarArray<Item, A>`・
 *        定数配列 `ConstArray<Item, A>` で受ける。添字なしの配列は素の葉 `assign[t]` と同じノードになる。
 *        値型 A は単一の群のキー Agent (item は必ずどれかの集合に属する)、未割当を取りうる `std::optional<Agent>`
 *        (nullopt の item はどの集合にも属さない)、または複数の群への多対多割当 `Set<Agent>` / `PartitionSet<Agent>`
 *        (空集合の item はどの集合にも属さない。変数配列・定数配列・素の葉に限る)。
 *        同じ割当に対して複数回呼んでもノード登録をスキップし既存の変数を返す。
 * @tparam OutSet 出力の集合の型 (`Set` か、記憶域をビット集合にした `BitmapSet`)。既定は `Set`。出力の型ごとに
 *   別のノードになる。
 * @tparam X 割当の型 (`detail::InverseArgument`)。
 * @param model 不変量ノードを登録するモデル。
 * @param assignment 割当 (Item → A)。配列・式の要素数が Item の数 (要素 0 個でもよい)。
 * @return 逆像の変数 (Agent→Set<Item>)。要素数は Agent のキー空間サイズ。
 * @pre 群の ID 型 Agent のキー空間が model に宣言済みであること。
 * @post 登録後、伝播ごとに `item ∈ inverse[agent] ⟺ agent ∈ assignment[item]` が全 (item, agent) で成立する。
 * @throws raden::util::Exception assignment が未発行 (発行元モデルの不一致) か別モデルの定数を含む場合、または
 *   Agent のキー空間が未宣言か空の場合。初回の伝播で群が Agent のキー空間の範囲外の場合 (Debug では差分更新中も)。
 *   Debug ビルドでは評価時に式の契約違反を検出した場合。
 * @complexity 初回 O(Σ|assignment[item]| × 式ノード数 + M)、差分更新 O(Σ|書かれた item| × 式ノード数 + 遷移した
 *   (item, 群) の数 × 集合の要素数)。集合の割当は item ごとに操作履歴の整列 O(|操作| log |操作|) を足す。
 *   式のスカラーの葉が変化した伝播は全 item を評価する。全 item が少数の群の間を移ると O(N²) である。
 *   N は割当数、M は群数。
 *   想定規模は割当数 N = 10〜10⁵ (典型 10³)、群数 M = 1〜10³ (典型 10〜10²)、
 *   書かれた item の数 1〜N (典型は数件、伝播の下流では多数)、葉の数 1〜8 (典型 1〜2)。
 */
template <template <class> class OutSet = detail::DefaultSet, detail::InverseArgument X>
VarArray<detail::AssignmentGroup<detail::KeyedValueTypeT<X>>, OutSet<detail::KeyedValueKeyT<X>>> Inverse(
    Model& model, const X& assignment) {
    return detail::LiftInverse<OutSet>(model, assignment);
}

namespace detail {

template <template <class> class OutSeq, OrderedContainerArgument X, class Assignment>
auto LiftOrderedInverse(Model& model, const Assignment& assignment, const X& master) {
    using T = typename ContainerKeyPolicyT<X>::key_type;
    using A = AssignmentArgumentValueT<Assignment>;
    using U = AssignmentGroup<A>;
    const KeySpace<T> elem_space = model.GetKeySpace<T>();
    const KeySpace<U> group_space = model.GetKeySpace<U>();
    CheckKeyedValueSize(model, assignment, elem_space.size(), "割当変数", "要素キー空間のサイズ");
    if (group_space.empty()) [[unlikely]] {
        throw raden::util::Exception("グループ数が 0 です。");
    }
    CheckContainerKeySpace(model, master, elem_space.size());
    auto table = MakeKeyedValueTable<T>(model, elem_space.size(), assignment);
    return LiftContainerAs(
        model, "ordered_inverse", master, MakeSelection(std::move(table), KeyPolicyOf(master)),
        ArrayOutput<U, OutSeq<T>>{group_space.size()},
        OrderedInverseCore<T, A, typename OrderedStorageOf<OutSeq<T>>::type>{elem_space, group_space}, std::tuple{},
        group_space.size());
}

}  // namespace detail

/**
 * @brief 割当の逆像をマスター順序で並べたサブ列 (グループ別サブ列) として差分維持する不変量ノードを登録する。
 *        割当は単一グループ (値がグループキー) と複数グループ (値がグループキーの Set。1 要素が割当 Set の要素数ぶんの
 *        サブ列に多重所属する) の 2 形態を受ける。添字なしの配列の割当はコンパイル時に拒み、添字の形 `assign[t]` へ
 *        案内する。1 回の伝播でサブ列に書く操作は、サブ列ごとに高々 1 件 (EraseInsert、1 要素の位置替えは Move)
 *        である。同一入力に対して複数回呼んでもノード登録をスキップし既存の変数を返す。定数の順序と定数配列の
 *        割当は内容で比べるので、名前の違う同じ内容の定数でも同じノードになる。
 * @tparam Order マスター順序の型 (順序容器の役割 `detail::OrderedContainerArgument`)。順序の変数
 *   `Var<Permutation<T>>` (全要素在籍) / `Var<Sequence<T>>` (不在あり)、定数の順序 `Const<Permutation<T>>` /
 *   `Const<Sequence<T>>`、または順序の配列 (変数・定数) を引いた形。T は StrongIdType を満たす要素型。
 * @tparam Assignment 割当の型。T をキーとする添字付きの式: 割当の変数配列の葉 `assign[t]` (A はグループキー U、未割当を
 *   取りうる std::optional<U>、または Set<U> / PartitionSet<U>)、定数配列の葉 `cassign[t]`、またはその他の式
 *   (定数の葉と式の A は U か std::optional<U>)。
 * @param model 不変量ノードを登録するモデル。
 * @param assignment 各要素のグループ割当 (T→A)。要素数は要素型のキー空間サイズと一致すること。
 *   未割当 (nullopt) と空 Set はどのサブ列にも属さない。
 * @param master マスター順序。Permutation の変数は Move / Swap / Reverse / MoveRange、Sequence の変数はそれに加えて
 *   Insert / Erase (区間版を含む) を追随する。添字なしの順序の配列は受けず、添字の形へ案内する。
 * @return グループ別サブ列の変数 (U→Sequence<T>)。要素数はグループのキー空間サイズ。マスターが順序の配列を位置で
 *   引いた形なら位置ごとのグループ別サブ列 `VarArray<位置, VarArray<U, Sequence<T>>>` (束縛が動く配列 (`xs[a[t]]`
 *   など) はセルの出力への参照 `CellRefArray`)、単一のキーで引いた形は `VarArray<U, Sequence<T>>` (キーが無なら
 *   全群が空)。
 * @pre 要素型 T とグループ ID 型 U のキー空間が model に宣言済みであること。
 * @post 返した変数の各群の Sequence<T> は、その群へ割り当てられマスターに在籍する要素のみを
 *   マスターの順序を保って含む (不変量として以後も維持される)。
 * @invariant 各 result[g] は {elem ∈ master | g ∈ assignment[elem]} (単一グループ割当では
 *   assignment[elem] == g) を master 内の位置で昇順整列したものに一致する。
 * @throws raden::util::Exception 定数の順序が未発行の場合、assignment が未発行 (発行元モデルの不一致) の場合、
 *   定数配列か式が別モデルの定数を含む場合、割当の要素数が要素のキー空間の大きさと一致しない場合、マスターが順列
 *   (決定変数・定数の順列と、その配列のメンバー・キーで差し替わる候補。派生変数の順列は除く) で長さが要素のキー空間
 *   の大きさと違う場合、U のキー空間が未宣言または空の場合。初回の伝播で割当のグループが U のキー空間に属さない場合。
 * @complexity 初回 O(Σ|assignment[elem]| + グループ数 × N) (単一グループ割当は |assignment[elem]| = 1)。
 *   差分更新は、触れた (要素, グループ) の組の数を t として O(t log t) に、書いたサブ列ごとの
 *   O(M - 最小の変更位置) を足したもの (M はサブ列長)。触れた組は、割当変更では正味の増減グループ、
 *   マスター操作では位置が動き得た要素の全所属グループで数える。位置が動き得た要素は、全操作が
 *   Move / Swap / Insert / Erase (単一なら MoveRange も可) のとき名指しの要素、Reverse または複数操作中の
 *   MoveRange を含む場合は影響区間 [min_idx, max_idx] の全要素である。
 *   式の割当は、葉が書かれたキーごとに式を現在値と試行開始時の値で 2 回評価する (スカラーの葉が変わった伝播は N 要素)。
 *   順序の配列は位置 (束縛で順序が替わる形はセル) ごとに同じ費用で、割当の要素の変化はその要素を含む順序の位置にだけ
 *   届く。位置の順序が替わった位置は、全群を今の値との差分で揃える (O(グループ数 + 新旧のサブ列長))。
 *   想定規模は要素数 N = 10〜10⁵ (典型 10³)、グループ数 1〜10³ (典型 10〜10²)、サブ列長 M = 1〜N (典型 10〜10²)、
 *   触れた組の数 t = 1〜N (典型は数件、伝播の下流では多数)。
 */
template <template <class> class OutSeq = detail::DefaultSequence, detail::OrderedContainerArgument Order,
          class Assignment>
    requires detail::AssignmentArgument<Assignment, typename detail::ContainerKeyPolicyT<Order>::key_type>
auto Inverse(Model& model, const Assignment& assignment, const Order& master) {
    return detail::LiftOrderedInverse<OutSeq>(model, assignment, master);
}

}  // namespace raden::cbls

#endif  // RADEN_CBLS_MAPPING_H
