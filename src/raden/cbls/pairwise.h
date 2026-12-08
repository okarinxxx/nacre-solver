#ifndef RADEN_CBLS_PAIRWISE_H
#define RADEN_CBLS_PAIRWISE_H

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "raden/cbls/aggregate.h"
#include "raden/cbls/definition.h"
#include "raden/cbls/detail/aggregate_guards.h"
#include "raden/cbls/detail/aux_table_role.h"
#include "raden/cbls/detail/cell_lift.h"
#include "raden/cbls/detail/container_lift.h"
#include "raden/cbls/detail/derived_key_access.h"
#include "raden/cbls/detail/indexed_expr_binding.h"
#include "raden/cbls/detail/output_array.h"
#include "raden/cbls/detail/selection_changes.h"
#include "raden/cbls/detail/table_bundle.h"
#include "raden/cbls/diff.h"
#include "raden/cbls/membership_op.h"
#include "raden/cbls/model.h"
#include "raden/cbls/select.h"
#include "raden/cbls/set_op.h"
#include "raden/cbls/var_accessor.h"
#include "raden/cbls/var_expr.h"
#include "raden/cbls/var_ref.h"
#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/id_vector.h"
#include "raden/util/traits.h"

namespace raden::cbls {

namespace detail {

template <raden::util::StrongIdType T, class Value>
struct PairwiseSumImpl {
    using Matrix = raden::util::IdVector<T, raden::util::IdVector<T, Value>>;
    using Acc = raden::util::UnwrapOptionalT<Value>;

    template <class S>
    static Acc FullSum(const Matrix& cost, const S& set) {
        WrappingSum<Acc> acc;
        for (auto it = set.begin(); it != set.end(); ++it) {
            const auto& row = cost[*it];
            for (auto jt = std::next(it); jt != set.end(); ++jt) {
                acc.Add(row[*jt]);
            }
        }
        return acc.Get();
    }

    template <class S>
    static void Accumulate(const Matrix& cost, const S& set, std::vector<T>& inserted, std::vector<T>& erased,
                           WrappingSum<Acc>& acc) {
        CollectNetMembershipChangesOf(set, inserted, erased);

        for (const T x : inserted) {
            const auto& row = cost[x];
            for (const T y : set) {
                if (y != x) acc.Add(row[y]);
            }
        }
        SubtractPairsWithin(cost, inserted, acc);

        for (const T e : erased) {
            const auto& row = cost[e];
            for (const T y : set) {
                acc.Sub(row[y]);
            }
            for (const T x : inserted) {
                acc.Add(row[x]);
            }
        }
        SubtractPairsWithin(cost, erased, acc);
    }

    static void SubtractPairsWithin(const Matrix& cost, const std::vector<T>& elems, WrappingSum<Acc>& acc) {
        for (std::size_t i = 0; i < elems.size(); ++i) {
            const auto& row = cost[elems[i]];
            for (std::size_t j = i + 1; j < elems.size(); ++j) {
                acc.Sub(row[elems[j]]);
            }
        }
    }
};

template <raden::util::StrongIdType T, class V>
struct PairwiseSumCore {
    using Impl = PairwiseSumImpl<T, V>;
    using Acc = typename Impl::Acc;
    using work_types = std::tuple<std::vector<T>, std::vector<T>>;
    static constexpr std::size_t kCellOutputs = 1;

    std::tuple<std::shared_ptr<const typename Impl::Matrix>> cost;

    template <class View>
    Acc Value(const View& set) const {
        return Sum(*std::get<0>(cost), set);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        va.SetValue(std::get<0>(outs)[k], Sum(std::get<0>(AuxTablesOf(block, cost)), block.keys));
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        WrappingSum<Acc> acc(va.GetValue(std::get<0>(outs)[k]));
        Impl::Accumulate(std::get<0>(AuxTablesOf(block, cost)), block.keys, va.MutateValue(std::get<0>(works)),
                         va.MutateValue(std::get<1>(works)), acc);
        const Acc sum = acc.Get();
        CheckFiniteResult(sum, "PairwiseSum の集計結果");
        va.SetValue(std::get<0>(outs)[k], sum);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Replace(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        if (AuxTablesSwitched(block)) {
            Full(va, k, outs, works, block);
            return;
        }
        Update(va, k, outs, works, block);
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
        va.SetValue(std::get<0>(outs)[k], Acc{});
    }

   private:
    template <class View>
    static Acc Sum(const typename Impl::Matrix& matrix, const View& set) {
        const Acc acc = Impl::FullSum(matrix, set);
        CheckFiniteResult(acc, "PairwiseSum の集計結果");
        return acc;
    }
};

template <class X, class Costs>
using PairwiseCostArg = AuxTableArg<Costs, SquareConstMatrixOf, typename ContainerKeyPolicyT<X>::key_type>;

template <class X, class Costs>
concept PairwiseSumArgs =
    ContainerArgument<X> && AuxTableFor<Costs, SquareConstMatrixOf, typename ContainerKeyPolicyT<X>::key_type> &&
    PairwiseCostArg<X, Costs>::kSymmetric && SummableLeafValue<typename PairwiseCostArg<X, Costs>::elem_type>;

template <ContainerArgument X, class Costs>
auto LiftPairwiseSum(Model& model, const X& sets, const Costs& costs) {
    using T = typename ContainerKeyPolicyT<X>::key_type;
    using Arg = PairwiseCostArg<X, Costs>;
    RequireIndexedAuxTable<Arg>();
    using V = typename Arg::elem_type;
    using Acc = raden::util::UnwrapOptionalT<V>;
    using Matrix = typename Arg::raw_table;
    using Core = PairwiseSumCore<T, V>;
    return LiftContainerWithTables(
        sets,
        [&](auto cell_refs, const InternedConstant<Matrix>& cost) {
            return LiftContainer<Acc, decltype(cell_refs)::value>(model, "pairwise_sum", sets, Core{{cost.value}},
                                                                  std::tuple{}, cost.id);
        },
        [&](auto selection) {
            return LiftContainerAs(model, "pairwise_sum", sets, std::move(selection), ScalarOutput<Acc>{}, Core{},
                                   std::tuple{});
        },
        DecomposeAuxTable(model, costs));
}

template <raden::util::StrongIdType T, class V, class Policy>
struct PairwiseRangeImpl {
    using Result = typename Policy::result_type;

    struct Bounds {
        V lo;
        V hi;
    };

    template <class Source>
    struct WholeSide {
        const Source* src;

        template <bool Prev>
        decltype(auto) ValueOf(const VarAccessor& va, const T key) const {
            if constexpr (Prev) {
                return SelectionChanges::PrevOf(va, *src, key);
            } else {
                return SelectionChanges::CurOf(va, *src, key);
            }
        }
        bool AnyScalarChanged(const VarAccessor& va) const { return SelectionChanges::NeedsFullScanOf(va, *src); }
        template <class Fn>
        void ForEachChanged(const VarAccessor& va, Fn&& fn) const {
            SelectionChanges::ForEachChangedOf(va, *src, fn);
        }
    };

    template <class Source, std::size_t I>
    struct BundleSide {
        const Source* src;

        template <bool Prev>
        auto ValueOf(const VarAccessor& va, const T key) const {
            if constexpr (Prev) {
                return std::get<I>(SelectionChanges::PrevOf(va, *src, key));
            } else {
                return std::get<I>(SelectionChanges::CurOf(va, *src, key));
            }
        }
        bool AnyScalarChanged(const VarAccessor& va) const { return SelectionChanges::NeedsFullScanOf(va, *src); }
        template <class Fn>
        void ForEachChanged(const VarAccessor& va, Fn&& fn) const {
            SelectionChanges::ForEachChangedOf(va, *src, fn);
        }
    };

    template <class SideLo, class SideHi>
    struct Reader {
        SideLo lo;
        SideHi hi;

        template <bool Prev>
        bool Read(const VarAccessor& va, const T key, Bounds& out) const {
            if (!TryUnwrap(lo.template ValueOf<Prev>(va, key), out.lo)) return false;
            if (!TryUnwrap(hi.template ValueOf<Prev>(va, key), out.hi)) return false;
            if constexpr (raden::kIsDebug) {
                if (!(out.lo <= out.hi)) [[unlikely]] {
                    throw raden::util::Exception(std::string(Policy::kName) +
                                                     " の範囲が空です (lo > hi)。key = " + key.ToString());
                }
            }
            return true;
        }

        bool AnyScalarChanged(const VarAccessor& va) const {
            return lo.AnyScalarChanged(va) || hi.AnyScalarChanged(va);
        }

        void CollectChangedKeys(const VarAccessor& va, std::vector<T>& out) const {
            out.clear();
            lo.ForEachChanged(va, [&](const T key) { out.push_back(key); });
            hi.ForEachChanged(va, [&](const T key) { out.push_back(key); });
            std::sort(out.begin(), out.end());
            out.erase(std::unique(out.begin(), out.end()), out.end());
        }
    };

    struct Scratch {
        std::vector<T> inserted;
        std::vector<T> erased;
        std::vector<T> range_changed;
        std::vector<T> range_changed_members;
        std::vector<Bounds> olds;
        std::vector<Bounds> news;
        std::vector<T> news_keys;
        std::vector<Bounds> rest;
    };

    template <bool Prev, class R>
    static bool AppendRange(const R& reader, const VarAccessor& va, const T key, std::vector<Bounds>& out) {
        Bounds b{};
        if (!reader.template Read<Prev>(va, key, b)) return false;
        out.push_back(b);
        return true;
    }

    template <class R, class S>
    static Result FullSum(const R& reader, const VarAccessor& va, const S& set, Scratch& scratch) {
        scratch.rest.clear();
        for (const T e : set) AppendRange<false>(reader, va, e, scratch.rest);
        return PairsAmong(scratch.rest);
    }

    template <class R, class S>
    static void Accumulate(const R& reader, const VarAccessor& va, const S& set, Scratch& scratch,
                           WrappingSum<Result>& total) {
        std::vector<T>& inserted = scratch.inserted;
        std::vector<T>& members = scratch.range_changed_members;
        CollectNetMembershipChangesOf(set, inserted, scratch.erased);
        members.clear();
        for (const T d : scratch.range_changed) {
            if (set.contains(d) && !std::binary_search(inserted.begin(), inserted.end(), d)) members.push_back(d);
        }
        if (inserted.empty() && scratch.erased.empty() && members.empty()) return;

        std::vector<Bounds>& olds = scratch.olds;
        std::vector<Bounds>& news = scratch.news;
        std::vector<T>& news_keys = scratch.news_keys;
        olds.clear();
        news.clear();
        news_keys.clear();
        for (const T e : scratch.erased) AppendRange<true>(reader, va, e, olds);
        for (const T c : members) {
            AppendRange<true>(reader, va, c, olds);
            if (AppendRange<false>(reader, va, c, news)) news_keys.push_back(c);
        }
        for (const T i : inserted) {
            if (AppendRange<false>(reader, va, i, news)) news_keys.push_back(i);
        }

        WrappingSum<Result> removed(PairsAmong(olds));
        WrappingSum<Result> added(PairsAmong(news));
        if (olds.size() + news.size() <= kLocalChangeLimit) [[likely]] {
            AccumulateLocal(reader, va, set, scratch, removed, added);
        } else {
            std::vector<Bounds>& rest = scratch.rest;
            rest.clear();
            for (const T y : set) {
                if (std::binary_search(inserted.begin(), inserted.end(), y) ||
                    std::binary_search(members.begin(), members.end(), y))
                    continue;
                AppendRange<false>(reader, va, y, rest);
            }
            removed.Add(PairsAcross(olds, rest));
            added.Add(PairsAcross(news, rest));
        }
        total.Sub(removed.Get());
        total.Add(added.Get());
    }

    static constexpr std::size_t kLocalChangeLimit = 2;
    static_assert(kLocalChangeLimit == 2, "AccumulateLocal は 2 件までの (|X_old|, |X_new|) の組を列挙して振り分ける");

    template <class R, class S>
    static void AccumulateLocal(const R& reader, const VarAccessor& va, const S& set, const Scratch& scratch,
                                WrappingSum<Result>& removed, WrappingSum<Result>& added) {
        LocalBounds local{};
        std::copy(scratch.olds.begin(), scratch.olds.end(), local.olds.begin());
        std::copy(scratch.news.begin(), scratch.news.end(), local.news.begin());
        std::copy(scratch.news_keys.begin(), scratch.news_keys.end(), local.skipped.begin());
        switch (scratch.olds.size() * (kLocalChangeLimit + 1) + scratch.news.size()) {
            case 0:
                return;
            case 1:
                return LocalPass<0, 1>(reader, va, set, local, removed, added);
            case 2:
                return LocalPass<0, 2>(reader, va, set, local, removed, added);
            case kLocalChangeLimit + 1:
                return LocalPass<1, 0>(reader, va, set, local, removed, added);
            case kLocalChangeLimit + 2:
                return LocalPass<1, 1>(reader, va, set, local, removed, added);
            default:
                return LocalPass<2, 0>(reader, va, set, local, removed, added);
        }
    }

    struct LocalBounds {
        std::array<Bounds, kLocalChangeLimit> olds;
        std::array<Bounds, kLocalChangeLimit> news;
        std::array<T, kLocalChangeLimit> skipped;
    };

    template <std::size_t kOld, std::size_t kNew, class R, class S>
    static void LocalPass(const R& reader, const VarAccessor& va, const S& set, const LocalBounds& local,
                          WrappingSum<Result>& removed, WrappingSum<Result>& added) {
        const LocalBounds x = local;
        WrappingSum<Result> removed_local;
        WrappingSum<Result> added_local;
        for (const T y : set) {
            if constexpr (kNew >= 1) {
                if (y == x.skipped[0]) continue;
            }
            if constexpr (kNew >= 2) {
                if (y == x.skipped[1]) continue;
            }
            Bounds b{};
            if (!reader.template Read<false>(va, y, b)) continue;
            for (std::size_t i = 0; i < kOld; ++i) removed_local.Add(Policy::Contribution(x.olds[i], b));
            for (std::size_t i = 0; i < kNew; ++i) added_local.Add(Policy::Contribution(x.news[i], b));
        }
        removed.Add(removed_local.Get());
        added.Add(added_local.Get());
    }

    template <class R, class S>
    static Result Update(const R& reader, VarAccessor& va, const S& set, Scratch& scratch,
                         const VarWriteRef<Result>& value_ref) {
        WrappingSum<Result> total(va.GetValue(value_ref));
        Accumulate(reader, va, set, scratch, total);
        return total.Get();
    }

    static Result PairsAmong(const std::vector<Bounds>& xs) {
        WrappingSum<Result> n;
        const Bounds* const data = xs.data();
        const std::size_t size = xs.size();
        for (std::size_t i = 0; i < size; ++i) {
            const Bounds a = data[i];
            for (std::size_t j = i + 1; j < size; ++j) n.Add(Policy::Contribution(a, data[j]));
        }
        return n.Get();
    }

    static Result PairsAcross(const std::vector<Bounds>& xs, const std::vector<Bounds>& ys) {
        WrappingSum<Result> n;
        const Bounds* const data = ys.data();
        const std::size_t size = ys.size();
        for (const Bounds& a : xs) {
            for (std::size_t j = 0; j < size; ++j) n.Add(Policy::Contribution(a, data[j]));
        }
        return n.Get();
    }

    template <class R, class S>
    static Result Run(const R& reader, VarAccessor& va, const PropagationMode mode, const S& set, Scratch& scratch,
                      const VarWriteRef<Result>& value_ref) {
        if (mode == PropagationMode::Full || reader.AnyScalarChanged(va)) [[unlikely]] {
            return FullSum(reader, va, set, scratch);
        }
        reader.CollectChangedKeys(va, scratch.range_changed);
        return Update(reader, va, set, scratch, value_ref);
    }
};

struct NotNestedPair {
    static constexpr const char* kName = "AllNested";
    static constexpr const char* kLabel = "all_nested";
    static constexpr const char* kValueSuffix = "violations";
    using result_type = std::int64_t;
    template <class Bounds>
    static std::int64_t Contribution(const Bounds& a, const Bounds& b) {
        const bool a_in_b = b.lo <= a.lo && a.hi <= b.hi;
        const bool b_in_a = a.lo <= b.lo && b.hi <= a.hi;
        return (a_in_b || b_in_a) ? 0 : 1;
    }
};

struct OverlappingPair {
    static constexpr const char* kName = "AllDisjoint";
    static constexpr const char* kLabel = "all_disjoint";
    static constexpr const char* kValueSuffix = "overlaps";
    using result_type = std::int64_t;
    template <class Bounds>
    static std::int64_t Contribution(const Bounds& a, const Bounds& b) {
        return std::max(a.lo, b.lo) < std::min(a.hi, b.hi) ? 1 : 0;
    }
};

template <class V>
struct OverlapLength {
    static constexpr const char* kName = "TotalOverlap";
    static constexpr const char* kLabel = "total_overlap";
    static constexpr const char* kValueSuffix = "";
    using result_type = V;
    template <class Bounds>
    static V Contribution(const Bounds& a, const Bounds& b) {
        const V lo = std::max<V>(a.lo, b.lo);
        const V hi = std::min<V>(a.hi, b.hi);
        if constexpr (raden::util::OverflowCheckable<V>) {
            WrappingSum<V> length(hi);
            length.Sub(lo);
            return lo < hi ? length.Get() : V{};
        } else {
            return std::max<V>(V{}, hi - lo);
        }
    }
};

template <class SLo, class SHi>
void RequireSameKeys(Model& model, SLo& lo, SHi& hi) {
    lo.keys.Intern(model);
    hi.keys.Intern(model);
    detail::IdentityRecord lo_keys;
    lo.keys.AppendIdentity(lo_keys);
    detail::IdentityRecord hi_keys;
    hi.keys.AppendIdentity(hi_keys);
    if (!(lo_keys == hi_keys)) [[unlikely]] {
        throw raden::util::Exception("RangeBounds の lo と hi の選択は同じキー集合を指していなければなりません。");
    }
}

template <class X>
concept RangeSideArg = Selection<X> || SelectionArray<X> || DenseTable<X>;

template <RangeSideArg X>
auto RangeSideOf(Model& model, X x) {
    if constexpr (Selection<X> || SelectionArray<X>) {
        static_cast<void>(model);
        return AsUnordered(std::move(x));
    } else {
        static_assert(!IsVarArrayV<X>,
                      "区間の下限・上限の配列は添字で引いて渡してください (RangeBounds(model, lo[t], hi[t]) など。"
                      "t = model.Each<Key>())。");
        if constexpr (IsVarArrayLeafV<X>) {
            return AsUnordered(MakeSelection(BareLeafTableOf(x), DenseKeysOf(x)));
        } else if constexpr (IsConstArrayLeafV<X>) {
            CheckConstLeafModelId(x, model.GetModelId());
            return AsUnordered(MakeSelection(BareLeafTableOf(x), DenseKeysOf(x)));
        } else {
            static_cast<void>(model);
            return AsUnordered(Select(x, DenseKeysOf(x)));
        }
    }
}

template <RangeSideArg X>
using RangeSideT = decltype(RangeSideOf(std::declval<Model&>(), std::declval<X>()));

template <class SLo, class SHi>
concept RangeBoundsSides = ((Selection<SLo> && Selection<SHi>) ||
                            (SelectionArray<SLo> && SelectionArray<SHi> &&
                             std::same_as<typename SLo::block_key_type, typename SHi::block_key_type>)) &&
                           std::same_as<typename SLo::key_type, typename SHi::key_type> &&
                           std::same_as<typename SLo::keys_type, typename SHi::keys_type> &&
                           SameUnwrappedValueType<typename SLo::value_type, typename SHi::value_type> &&
                           RangeLeafValue<typename SLo::value_type>;

}  // namespace detail

/**
 * @brief 要素ごとの範囲 [lo_e, hi_e] を、同じキー集合を指す下限 lo と上限 hi の対として 1 度だけ検査して束ねる。
 *        範囲の対を数える `AllNested`・`AllDisjoint`・`OverlapCount`・`TotalOverlap` が受ける。
 *
 * lo / hi は同じ形で渡す。キー集合で選んだ選択 (`Select(lo, keys)`) は集合の要素をキーに読み、密な配列 (添字付きの式
 * `lo[t]` など) は全キーを選んだ選択と同じで、選択の配列はブロックごとのキー集合を読む。lo / hi のどちらかが nullopt の
 * 要素は範囲を持たず、どの対にも寄与しない。同じキー集合とは、変数なら同じ変数、定数なら同じキー列、キーで差し替わる
 * キー集合なら同じ内側の選択である。lo と hi は optional を剥がして同じ値型でなければならない (`Cast<T>()` で揃える)。
 * @pre 範囲を持つ全要素で `lo_e <= hi_e` (空の範囲は不可。Debug ビルドでは評価時に検出)。
 * @pre キー集合の要素が lo / hi の表のキー範囲に収まること (範囲外は Debug のみ検出)。
 * @throws raden::util::Exception 構築時、lo / hi が同じキー集合を指さない場合 (密な配列では大きさが一致しない
 *   場合)、または別モデルの定数を含む場合。範囲を受ける関数の登録時、未発行か別モデルの配列か定数を含む場合、または
 *   添字付きの式の束縛検査に失敗した場合。Debug ビルドでは評価時に、`lo > hi` の場合。
 * @complexity 構築 O(|S|) (S はキー集合。選択の配列ではブロックのキー集合の大きさの和)。
 */
template <class SLo, class SHi>
    requires detail::RangeBoundsSides<SLo, SHi>
class RangeBounds {
   public:
    template <class Lo, class Hi>
    RangeBounds(Model& model, Lo lo, Hi hi)
        : lo_(detail::RangeSideOf(model, std::move(lo))), hi_(detail::RangeSideOf(model, std::move(hi))) {
        detail::RequireSameKeys(model, lo_, hi_);
    }

    const SLo& GetLo() const noexcept { return lo_; }
    const SHi& GetHi() const noexcept { return hi_; }

   private:
    SLo lo_;
    SHi hi_;
};

template <detail::RangeSideArg Lo, detail::RangeSideArg Hi>
    requires detail::RangeBoundsSides<detail::RangeSideT<Lo>, detail::RangeSideT<Hi>>
RangeBounds(Model&, Lo, Hi) -> RangeBounds<detail::RangeSideT<Lo>, detail::RangeSideT<Hi>>;

namespace detail {

template <bool kWithFlag, class Result, class OutputRefs>
void StorePairwiseRange(VarAccessor& va, OutputRefs& output_refs, const Result value) {
    if constexpr (kWithFlag) {
        va.SetValue(std::get<0>(output_refs), value == Result{});
        va.SetValue(std::get<1>(output_refs), value);
    } else {
        va.SetValue(std::get<0>(output_refs), value);
    }
}

template <bool kWithFlag, class Result, class OutputRefs, class BlockKey>
void StorePairwiseRangeAt(VarAccessor& va, OutputRefs& output_refs, const BlockKey k, const Result value) {
    if constexpr (kWithFlag) {
        va.SetValue(std::get<0>(output_refs)[k], value == Result{});
        va.SetValue(std::get<1>(output_refs)[k], value);
    } else {
        va.SetValue(std::get<0>(output_refs)[k], value);
    }
}

template <class Policy, bool kWithFlag, Selection SLo, Selection SHi>
auto RegisterPairwiseRange(Model& model, const RangeBounds<SLo, SHi>& ranges) {
    using T = typename SLo::key_type;
    using Impl = PairwiseRangeImpl<T, raden::util::UnwrapOptionalT<typename SLo::value_type>, Policy>;
    using Result = typename Impl::Result;

    const auto in = InternInputs(model, In(ranges.GetLo(), ranges.GetHi()));
    const InvariantKey key = detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel(Policy::kLabel), in);
    const bool already_built =
        detail::DerivedKeyAccess::HasVar<std::conditional_t<kWithFlag, bool, Result>>(model, key);
    const auto vars = [&] {
        if constexpr (kWithFlag) {
            return std::pair{
                detail::DerivedKeyAccess::GetOrAddDerivedVar<bool>(model, key),
                detail::DerivedKeyAccess::GetOrAddDerivedVar<Result>(model, key.Suffixed(Policy::kValueSuffix))};
        } else {
            return detail::DerivedKeyAccess::GetOrAddDerivedVar<Result>(model, key);
        }
    }();
    if (already_built) return vars;

    const auto work_scratch = model.AddWork<typename Impl::Scratch>();
    const auto node = [](VarAccessor& va, PropagationMode mode, const auto& inputs, auto& output_refs,
                         const auto& work_refs) {
        const auto& [src_lo, src_hi] = inputs;
        const auto& [scratch_ref] = work_refs;
        using SideLo = typename Impl::template WholeSide<std::remove_cvref_t<decltype(src_lo)>>;
        using SideHi = typename Impl::template WholeSide<std::remove_cvref_t<decltype(src_hi)>>;
        const typename Impl::template Reader<SideLo, SideHi> reader{{&src_lo}, {&src_hi}};
        typename Impl::Scratch& scratch = va.MutateValue(scratch_ref);
        StorePairwiseRange<kWithFlag>(
            va, output_refs,
            Impl::Run(reader, va, mode, src_lo.keys, scratch, std::get<kWithFlag ? 1 : 0>(output_refs)));
    };
    const auto work = Work(work_scratch);
    if constexpr (kWithFlag) {
        model.GetOrAddInvariant(detail::LibraryLabel(Policy::kLabel), in, Out(vars.first, vars.second), work, node);
    } else {
        model.GetOrAddInvariant(detail::LibraryLabel(Policy::kLabel), in, Out(vars), work, node);
    }
    return vars;
}

template <class Impl, bool kWithFlag>
struct PairwiseRangeArrayCore {
    using Result = typename Impl::Result;
    static constexpr std::size_t kCellOutputs = kWithFlag ? 2 : 1;

    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Run(va, PropagationMode::Full, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Run(va, PropagationMode::Incremental, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Replace(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Run(va, PropagationMode::Incremental, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Build(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Run(va, PropagationMode::Full, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Clear(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block&) const {
        StorePairwiseRangeAt<kWithFlag>(va, outs, k, Result{});
    }
    template <class BlockKey, class Outs, class Works>
    void Reset(VarAccessor& va, const BlockKey k, Outs& outs, const Works&) const {
        StorePairwiseRangeAt<kWithFlag>(va, outs, k, Result{});
    }

   private:
    template <class BlockKey, class Outs, class Works, class Block>
    static void Run(VarAccessor& va, const PropagationMode mode, const BlockKey k, Outs& outs, const Works& works,
                    const Block& block) {
        const auto& [scratch_ref] = works;
        const auto& value_refs = std::get<kWithFlag ? 1 : 0>(outs);
        using SideLo = typename Impl::template BundleSide<Block, 0>;
        using SideHi = typename Impl::template BundleSide<Block, 1>;
        const typename Impl::template Reader<SideLo, SideHi> reader{{&block}, {&block}};
        StorePairwiseRangeAt<kWithFlag>(
            va, outs, k, Impl::Run(reader, va, mode, block.keys, va.MutateValue(scratch_ref), value_refs[k]));
    }
};

template <class Policy, bool kWithFlag, SelectionArray SLo, SelectionArray SHi>
auto RegisterPairwiseRangeArray(Model& model, const RangeBounds<SLo, SHi>& ranges) {
    using T = typename SLo::key_type;
    using BlockKey = typename SLo::block_key_type;
    using Impl = PairwiseRangeImpl<T, raden::util::UnwrapOptionalT<typename SLo::value_type>, Policy>;
    using Result = typename Impl::Result;
    const SLo& lo = ranges.GetLo();
    const std::size_t block_count = lo.keys.Count();

    auto bundle = MakeSelection(MakeTableBundle<T>(lo.table, ranges.GetHi().table), lo.keys);
    const auto in = InternInputs(model, In(std::move(bundle)));
    const InvariantKey key = detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel(Policy::kLabel), in);
    const PairwiseRangeArrayCore<Impl, kWithFlag> core{};
    if constexpr (kWithFlag) {
        const InvariantKey value_key = detail::DerivedKeyAccess::MakeKey(
            model, detail::LibraryLabel(std::string(Policy::kLabel) + "_" + Policy::kValueSuffix), in);
        auto outs = RegisterLiftedArray<BlockKey>(model, Policy::kLabel, in, block_count, core,
                                                  std::tuple{LiftedOutput<bool>{key}, LiftedOutput<Result>{value_key}},
                                                  std::tuple{}, model.AddWork<typename Impl::Scratch>());
        return std::pair{std::move(std::get<0>(outs)), std::move(std::get<1>(outs))};
    } else {
        return std::get<0>(RegisterLiftedArray<BlockKey>(model, Policy::kLabel, in, block_count, core,
                                                         std::tuple{LiftedOutput<Result>{key}}, std::tuple{},
                                                         model.AddWork<typename Impl::Scratch>()));
    }
}

template <class SLo>
using RangeValueT = raden::util::UnwrapOptionalT<typename SLo::value_type>;

}  // namespace detail

/**
 * @brief 集合内の全 2 要素組のコスト合計 `Σ_{ {i,j} ⊆ S, i ≠ j } cost[i][j]` を差分維持する不変量ノードを登録する。
 *        対角 `cost[i][i]` は読まない。
 * @note 定数の容器はノードを作らず定数で返す。
 * @tparam Costs Model::AddSymmetricConstArray で発行した対称な行列 (共有 1 枚の
 *         `Symmetric<ConstArray<T, ConstArray<T, Value>>>`) か、行列の入れ子の定数配列を前の軸から引いた形 (位置ごとの
 *         `costs[t]`・種類で選ぶ `costs[kind[t]]`・キー変数で選ぶ `costs[k]` など)。AddConstArray で発行した対称の印の
 *         無い行列は受けない。Value が optional なら nullopt の対は寄与しない。単一の主入力に位置の添字で引いた行列を
 *         添えると、位置ごとの対コスト和の配列を返す。
 * @param sets 順序容器は要素の集合として読む。
 * @return 単一の主入力なら対コスト和を保持する変数 (定数の集合なら定数)、配列なら位置ごとの対コスト和の
 *   `VarArray<位置, V>` (値型 V は optional を剥がした型。束縛が動く配列 (`xs[a[t]]` など) はセルの出力への参照
 *   `CellRefArray`)。
 * @pre `Value{}` (optional なら剥がした型の `{}`) が加法単位元であること。
 * @pre 集合の要素が `cost` のキー範囲 [0, n) (n は要素のキー空間の大きさ) に収まること (範囲外は Debug のみ検出)。
 * @throws raden::util::Exception 主入力かコスト行列が未発行か別モデルの配列の場合。入れ子のコスト行列の軸の幅が
 *   揃わない場合。行列を引く添字の位置の数が集合の配列の大きさと一致しない場合。
 *   Debug ビルドでは評価時に、対コスト和が整数の値型に収まらないこと (途中の和は値型を超えてよい)・浮動小数の
 *   非有限を検出した場合。
 * @complexity 初回 O(|S|²)、
 *   差分更新 O((|I| + |E|) × |S| + |I|² + |E|²) (I / E は正味で入った / 出た要素。束縛で容器が替わった位置は
 *   新旧の容器の要素が I / E に入る)。
 *   想定規模は |S| = 1〜10³ (典型 10〜10²)、|I| + |E| = 1〜|S| (典型は数件、伝播の下流では多数)。
 * @note 浮動小数点 Value の差分更新は加減算の累積で、全再計算との厳密一致は保証されない。
 * @note コスト行列を束縛キーで選ぶ形は、キーの引き直しで行列が替わった位置の全対を数え直す (O(|S|²))。
 *   位置ごとの行列 `costs[t]` の定数は位置の数 × n² で、種類で選ぶ `costs[kind[t]]` は種類の数 × n² である。
 */
template <detail::ContainerArgument X, class Costs>
    requires detail::PairwiseSumArgs<X, Costs>
auto PairwiseSum(Model& model, const X& sets, const Costs& costs) {
    return detail::LiftPairwiseSum(model, sets, costs);
}

/**
 * @brief キー集合の全 2 要素組の範囲が包含関係 (入れ子) にあるかを差分維持する不変量ノードを登録する。
 *
 * @note `result = ∀ {a,b} ⊆ S, a ≠ b : range(a) ⊆ range(b) ∨ range(b) ⊆ range(a)` を保持する (交差する対も離散な対も
 *   違反)。
 * @complexity 初回 O(|S|²)、差分更新 O((|I| + |E| + |C|) × |S| + |E|² + |D| log |D|) (I / E は正味で入った /
 *   出た要素、C は範囲が変わった在籍要素、D は範囲が変わりうる選択中の要素)。添字付きの式のスカラーの葉が変化した
 *   伝播は O(|S|²) で作り直す。
 *   想定規模は |S| = 1〜10³ (典型 10〜10²)、|I| + |E| + |C| = 1〜|S| (典型は数件、伝播の下流では多数)。
 */
template <Selection SLo, Selection SHi>
Var<bool> AllNested(Model& model, const RangeBounds<SLo, SHi>& ranges) {
    return detail::RegisterPairwiseRange<detail::NotNestedPair, true>(model, ranges).first;
}

/**
 * @brief 選択の配列について、ブロックごとに全 2 要素組の範囲が包含関係 (入れ子) にあるかを 1 ノードで差分維持する
 *        不変量ノードを登録する。
 *
 * @note 各ブロック k のキー集合 S_k に対する判定を `result[k]` に保持する。
 * @return ブロックごとの判定結果の bool の配列 (選択の配列のブロックと同じキー空間。束縛が動く配列はセルの出力への
 *   参照 `CellRefArray`)。
 * @complexity 初回 O(Σ_k |S_k|²)、差分更新
 *   O(Σ_{対象 k} ((|I_k| + |E_k| + |C_k|) × |S_k| + |E_k|²) + |D| log |D|)
 *   (D は範囲が変わった (ブロック, 要素)、対象 k は所属が変わったブロックと D のブロック)。
 *   想定規模はブロック数 K = 1〜10³ (典型 10〜10²)、|S_k| = 1〜10³ (典型 10〜10²)、
 *   |I_k| + |E_k| + |C_k| = 1〜|S_k| (典型は数件、伝播の下流では多数)。
 */
template <SelectionArray SLo, SelectionArray SHi>
auto AllNested(Model& model, const RangeBounds<SLo, SHi>& ranges) {
    return detail::RegisterPairwiseRangeArray<detail::NotNestedPair, true>(model, ranges).first;
}

/**
 * @brief キー集合の全 2 要素組の範囲が離散 (重ならない) かを差分維持する不変量ノードを登録する。
 *
 * @note `result = ∀ {a,b} ⊆ S, a ≠ b : max(lo_a, lo_b) >= min(hi_a, hi_b)` を保持する。重なりは重なり長が正である
 *   ことで、端点が接するだけの対 ([0, 3] と [3, 5]) や長さ 0 の範囲は重ならない。`OverlapCount` と同じノードを
 *   共有する。
 * @complexity 選択版 `AllNested` に準ずる。
 */
template <Selection SLo, Selection SHi>
Var<bool> AllDisjoint(Model& model, const RangeBounds<SLo, SHi>& ranges) {
    return detail::RegisterPairwiseRange<detail::OverlappingPair, true>(model, ranges).first;
}

/**
 * @brief 選択の配列について、ブロックごとに全 2 要素組の範囲が離散 (重ならない) かを 1 ノードで差分維持する不変量
 *        ノードを登録する。
 *
 * @note 各ブロック k のキー集合 S_k に対する判定を `result[k]` に保持する。ブロックごとの `OverlapCount` と同じノードを
 *   共有する。
 * @return ブロックごとの判定結果の bool の配列 (選択の配列のブロックと同じキー空間。束縛が動く配列はセルの出力への
 *   参照 `CellRefArray`)。
 * @complexity 選択の配列版 `AllNested` に準ずる。
 */
template <SelectionArray SLo, SelectionArray SHi>
auto AllDisjoint(Model& model, const RangeBounds<SLo, SHi>& ranges) {
    return detail::RegisterPairwiseRangeArray<detail::OverlappingPair, true>(model, ranges).first;
}

/**
 * @brief キー集合の全 2 要素組のうち範囲が重なる対の数を差分維持する不変量ノードを登録する。
 *
 * @note `result = |{ {a,b} ⊆ S, a ≠ b : max(lo_a, lo_b) < min(hi_a, hi_b) }|` を保持する (端点が接するだけの対は
 *   数えない)。`AllDisjoint` と同じノードを共有する。
 * @complexity 選択版 `AllNested` に準ずる。
 */
template <Selection SLo, Selection SHi>
Var<std::int64_t> OverlapCount(Model& model, const RangeBounds<SLo, SHi>& ranges) {
    return detail::RegisterPairwiseRange<detail::OverlappingPair, true>(model, ranges).second;
}

/**
 * @brief 選択の配列について、ブロックごとの範囲が重なる対の数を 1 ノードで差分維持する不変量ノードを登録する。
 *
 * @note 各ブロック k のキー集合 S_k の重なる対の数を `result[k]` に保持する。ブロックごとの `AllDisjoint` と同じ
 *   ノードを共有する。
 * @return ブロックごとの重なる対の数を保持する変数群 (選択の配列のブロックと同じキー空間。束縛が動く配列はセルの
 *   出力への参照 `CellRefArray`)。
 * @complexity 選択の配列版 `AllNested` に準ずる。
 */
template <SelectionArray SLo, SelectionArray SHi>
auto OverlapCount(Model& model, const RangeBounds<SLo, SHi>& ranges) {
    return detail::RegisterPairwiseRangeArray<detail::OverlappingPair, true>(model, ranges).second;
}

/**
 * @brief キー集合の全 2 要素組の範囲の重なり長の総和を差分維持する不変量ノードを登録する。
 *
 * @note `result = Σ_{ {a,b} ⊆ S, a ≠ b } max(0, min(hi_a, hi_b) - max(lo_a, lo_b))` を保持する。double の差分更新は
 *   加減の丸めが累積する。
 * @throws raden::util::Exception Debug ビルドでは評価時に、重なり長かその総和が整数の値型に収まらない場合、または
 *   浮動小数の総和が非有限の場合。
 * @complexity 選択版 `AllNested` に準ずる。
 */
template <Selection SLo, Selection SHi>
Var<detail::RangeValueT<SLo>> TotalOverlap(Model& model, const RangeBounds<SLo, SHi>& ranges) {
    return detail::RegisterPairwiseRange<detail::OverlapLength<detail::RangeValueT<SLo>>, false>(model, ranges);
}

/**
 * @brief 選択の配列について、ブロックごとの範囲の重なり長の総和を 1 ノードで差分維持する不変量ノードを登録する。
 *
 * @note 各ブロック k のキー集合 S_k の重なり長の総和を `result[k]` に保持する。
 * @return ブロックごとの重なり長の総和を保持する変数群 (選択の配列のブロックと同じキー空間。束縛が動く配列はセルの
 *   出力への参照 `CellRefArray`)。
 * @throws raden::util::Exception Debug ビルドでは評価時に、重なり長かブロックのその総和が整数の値型に収まらない
 *   場合、または浮動小数の総和が非有限の場合。
 * @complexity 選択の配列版 `AllNested` に準ずる。
 */
template <SelectionArray SLo, SelectionArray SHi>
auto TotalOverlap(Model& model, const RangeBounds<SLo, SHi>& ranges) {
    return detail::RegisterPairwiseRangeArray<detail::OverlapLength<detail::RangeValueT<SLo>>, false>(model, ranges);
}

}  // namespace raden::cbls

#endif  // RADEN_CBLS_PAIRWISE_H
