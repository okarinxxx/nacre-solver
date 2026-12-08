#ifndef RADEN_CBLS_DETAIL_INDEXED_EXPR_BINDING_H
#define RADEN_CBLS_DETAIL_INDEXED_EXPR_BINDING_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "raden/cbls/definition.h"
#include "raden/cbls/detail/derived_key_access.h"
#include "raden/cbls/detail/expr_label.h"
#include "raden/cbls/detail/invariant_key.h"
#include "raden/cbls/diff.h"
#include "raden/cbls/infeasibility_report.h"
#include "raden/cbls/input_slot.h"
#include "raden/cbls/subscription_manager.h"
#include "raden/cbls/trigger_list.h"
#include "raden/cbls/var_accessor.h"
#include "raden/cbls/var_expr.h"
#include "raden/cbls/var_ref.h"
#include "raden/util/display_format.h"
#include "raden/util/exception.h"
#include "raden/util/id_vector.h"
#include "raden/util/strong_id.h"
#include "raden/util/traits.h"

namespace raden::cbls::detail {

template <raden::util::StrongIdType Key, std::size_t Split, bool AllPrev = false>
struct ArrayReader {
    const VarAccessor& va;
    Key key;

    template <class T>
    const T& GetValue(const VarReadRef<T>& ref) const {
        if constexpr (AllPrev) {
            return va.GetPrevValue(ref);
        } else {
            return va.GetValue(ref);
        }
    }

    template <std::size_t Index, class ArrayRefs>
    decltype(auto) GetArrayValue(const ArrayRefs& refs) const {
        if constexpr (requires { refs.Cur(key); }) {
            if constexpr (!AllPrev && Index < Split) {
                return refs.Cur(key);
            } else {
                return refs.Prev(key);
            }
        } else {
            const auto& ref = refs[key];
            if constexpr (!AllPrev && Index < Split) {
                return va.GetValue(ref);
            } else {
                return va.GetPrevValue(ref);
            }
        }
    }

    template <class T>
    std::conditional_t<std::is_same_v<T, bool>, bool, const T&> GetConstant(
        const raden::util::IdVector<Key, T>& values) const {
        return values[key];
    }
};

template <raden::util::StrongIdType Key>
struct ConstArrayReader {
    Key key;

    template <std::size_t Index, class S>
    auto GetArrayValue(const S& selection) const {
        return selection.ConstValueAt(key);
    }
    template <class T>
    std::conditional_t<std::is_same_v<T, bool>, bool, const T&> GetConstant(
        const raden::util::IdVector<Key, T>& values) const {
        return values[key];
    }
};

template <class ModelT>
struct IndexedShapeResolver {
    ModelT& model;
    mutable std::optional<std::size_t> array_size;

    void Check(const std::size_t size) const {
        if (!array_size.has_value()) {
            array_size = size;
        } else if (*array_size != size) [[unlikely]] {
            throw raden::util::Exception("添字付きの式の要素数が一致しません。");
        }
    }

    template <class T>
    std::string operator()(const Var<T>& var) const {
        return VarIdToken(var.GetVarId());
    }

    template <raden::util::StrongIdType Key, class T>
    std::string operator()(const raden::util::IdVector<Key, Var<T>>& vars) const {
        Check(vars.size());
        if (vars.empty()) return "f[]";
        return "f" + std::to_string(vars.front().GetVarId().ToIndex());
    }

    template <raden::util::StrongIdType Key, class T>
    std::string operator()(const ConstArrayLeaf<Key, T>& leaf) const {
        Check(LeafValuesOf(leaf).size());
        CheckConstLeafModelId(leaf, model.GetModelId());
        return "c" + std::to_string(LeafConstantIdOf(leaf).ToIndex());
    }

    template <IndexedLeafDescriptor S>
    std::string operator()(const S& selection) const {
        Check(selection.keys.Count());
        return "s";
    }
};

struct IndexedLabelLeafOf {
    template <class T>
    ExprLabelPart operator()(const Var<T>& var) const {
        return var.GetVarId();
    }

    template <raden::util::StrongIdType Key, class T>
    ExprLabelPart operator()(const raden::util::IdVector<Key, Var<T>>& vars) const {
        ExprLabelArrayLeaf leaf{{}, raden::util::detail::TypeDisplayName<Key>()};
        leaf.var_ids.reserve(vars.size());
        for (const Var<T>& var : vars) leaf.var_ids.push_back(var.GetVarId());
        return leaf;
    }

    template <raden::util::StrongIdType Key, class T>
    ExprLabelPart operator()(const ConstArrayLeaf<Key, T>& leaf) const {
        return ExprLabelConstLeaf{LeafConstantIdOf(leaf), raden::util::detail::TypeDisplayName<Key>()};
    }

    template <IndexedLeafDescriptor S>
    ExprLabelPart operator()(const S&) const {
        return "s[" + std::string(raden::util::detail::TypeDisplayName<typename S::index_key_type>()) + "]";
    }
};

template <raden::util::StrongIdType Key, class T>
ArrayDiff<Key, T> DiffIfArray(const raden::util::IdVector<Key, Var<T>>& vars) {
    return Diff(vars);
}
template <class T>
const Var<T>& DiffIfArray(const Var<T>& var) {
    return var;
}
template <IndexedLeafDescriptor S>
const S& DiffIfArray(const S& selection) {
    return selection;
}

template <class D>
struct AliasedLeaf {
    D leaf;
    std::uint32_t channel_back;
};

template <IndexedExpr E>
struct IndexedLayout {
    using T = typename E::value_type;
    using Key = IndexKeyOfT<E>;
    using Leaves = decltype(CollectVars(std::declval<const E&>()));
    static constexpr std::size_t kLeaves = std::tuple_size_v<Leaves>;
    static constexpr bool kMayBeEmpty = kMayBeEmptyV<E>;

    template <std::size_t I>
    static constexpr bool kIsVarIdVectorAt = IsVarIdVector<std::tuple_element_t<I, Leaves>>::value;
    template <std::size_t I>
    static constexpr bool kIsSelectionLeafAt = IndexedLeafDescriptor<std::tuple_element_t<I, Leaves>>;
    template <std::size_t I>
    static constexpr bool kHasPerKeyValueAt = kIsVarIdVectorAt<I> || kIsSelectionLeafAt<I>;
    template <class Leaf>
    static constexpr bool LeafHasVariableInput() {
        if constexpr (IndexedLeafDescriptor<Leaf>) {
            return !Leaf::kIsConstant || Leaf::keys_type::kIsVariable;
        } else {
            return true;
        }
    }
    template <class Leaf>
    static constexpr bool IsRewiringLeaf() {
        if constexpr (IndexedLeafDescriptor<Leaf>) {
            return Leaf::kRewires;
        } else {
            return false;
        }
    }
    template <std::size_t I>
    static constexpr bool kHasVariableInputAt = LeafHasVariableInput<std::tuple_element_t<I, Leaves>>();
    template <std::size_t I>
    static constexpr bool kIsRewiringLeafAt = IsRewiringLeaf<std::tuple_element_t<I, Leaves>>();

    static constexpr bool kHasVariableInput = []<std::size_t... J>(std::index_sequence<J...>) {
        return (kHasVariableInputAt<J> || ... || false);
    }(std::make_index_sequence<kLeaves>{});
    static constexpr bool kHasRewiringLeaf = []<std::size_t... J>(std::index_sequence<J...>) {
        return (kIsRewiringLeafAt<J> || ... || false);
    }(std::make_index_sequence<kLeaves>{});

    template <std::size_t I>
    static constexpr std::uint32_t ChannelCountAt() {
        if constexpr (kIsVarIdVectorAt<I>) {
            return 1;
        } else if constexpr (kIsSelectionLeafAt<I>) {
            return InputTraits<std::tuple_element_t<I, Leaves>>::kChannelCount;
        } else {
            return 0;
        }
    }
    template <std::size_t I>
    static constexpr std::uint32_t ChannelOffset() {
        return []<std::size_t... J>(std::index_sequence<J...>) {
            return (ChannelCountAt<J>() + ... + std::uint32_t{0});
        }(std::make_index_sequence<I>{});
    }
    static constexpr std::uint32_t kChannelCount = ChannelOffset<kLeaves>();

    template <std::size_t I>
    static constexpr bool kIsAliasableAt =
        kIsVarIdVectorAt<I> || (kIsSelectionLeafAt<I> && !kIsRewiringLeafAt<I> && ChannelCountAt<I>() > 0);

    static std::array<std::uint32_t, kLeaves> ChannelBacks(const Leaves& leaves) {
        return ChannelBacksImpl(leaves, std::make_index_sequence<kLeaves>{});
    }
    template <std::size_t... I>
    static std::array<std::uint32_t, kLeaves> ChannelBacksImpl(const Leaves& leaves, std::index_sequence<I...>) {
        const std::array<IdentityRecord, kLeaves> records{LeafIdentityAt<I>(std::get<I>(leaves))...};
        return {ChannelBackAt<I>(records, std::make_index_sequence<I>{})...};
    }
    template <std::size_t I, class Leaf>
    static IdentityRecord LeafIdentityAt(const Leaf& leaf) {
        IdentityRecord record;
        if constexpr (kIsAliasableAt<I>) {
            AppendInputIdentity(record, DiffIfArray(leaf));
        }
        return record;
    }
    template <std::size_t I, std::size_t... J>
    static std::uint32_t ChannelBackAt(const std::array<IdentityRecord, kLeaves>& records, std::index_sequence<J...>) {
        std::uint32_t back = 0;
        ((back == 0 && SameLeafAt<I, J>(records) ? (back = ChannelOffset<I>() - ChannelOffset<J>(), 0) : 0), ...);
        return back;
    }
    template <std::size_t I, std::size_t J>
    static bool SameLeafAt(const std::array<IdentityRecord, kLeaves>& records) {
        if constexpr (kIsAliasableAt<I> &&
                      std::is_same_v<std::tuple_element_t<I, Leaves>, std::tuple_element_t<J, Leaves>>) {
            return records[I] == records[J];
        } else {
            return false;
        }
    }

    template <std::size_t I>
    static constexpr std::size_t PerKeyLeafCountBefore() {
        return []<std::size_t... J>(std::index_sequence<J...>) {
            return ((kHasPerKeyValueAt<J> ? std::size_t{1} : std::size_t{0}) + ... + std::size_t{0});
        }(std::make_index_sequence<I>{});
    }

    static constexpr std::size_t kPerKeyLeafCount = PerKeyLeafCountBefore<kLeaves>();

    static constexpr std::size_t FirstPerKeyLeaf() {
        return []<std::size_t... J>(std::index_sequence<J...>) {
            std::size_t first = kLeaves;
            ((kHasPerKeyValueAt<J> && first == kLeaves ? (first = J, 0) : 0), ...);
            return first;
        }(std::make_index_sequence<kLeaves>{});
    }

    static constexpr std::size_t FirstChanneled() {
        return []<std::size_t... J>(std::index_sequence<J...>) {
            std::size_t first = kLeaves;
            ((ChannelCountAt<J>() > 0 && first == kLeaves ? (first = J, 0) : 0), ...);
            return first;
        }(std::make_index_sequence<kLeaves>{});
    }

    template <class Refs>
    static raden::util::KeyRange<Key> Keys(const E& expr, const Refs& refs) {
        if constexpr (kPerKeyLeafCount >= 1) {
            return std::get<FirstPerKeyLeaf()>(refs).GetKeys();
        } else {
            return raden::util::KeyRange<Key>(ArraySize(expr));
        }
    }

    template <class MakeRef>
    static auto MakeRefs(const E& expr, const MakeRef& make_ref, const std::uint32_t channel_base) {
        return MakeRefsImpl(CollectVars(expr), make_ref, channel_base, std::make_index_sequence<kLeaves>{});
    }
    template <class MakeRef, std::size_t... I>
    static auto MakeRefsImpl(const Leaves& leaves, const MakeRef& make_ref, const std::uint32_t channel_base,
                             std::index_sequence<I...>) {
        return std::make_tuple(MakeRefAt<I>(std::get<I>(leaves), make_ref, channel_base)...);
    }
    template <std::size_t I, class Leaf, class MakeRef>
    static auto MakeRefAt(const Leaf& leaf, const MakeRef& make_ref, const std::uint32_t channel_base) {
        if constexpr (kIsSelectionLeafAt<I>) {
            return InputTraits<Leaf>::ToRef(leaf, make_ref, channel_base + ChannelOffset<I>());
        } else {
            return make_ref(leaf);
        }
    }

    template <class Refs>
    static auto BindLeaves(const Refs& refs, const VarAccessor& va, const TriggerList& triggers,
                           const std::uint32_t channel_base) {
        return BindLeavesImpl(refs, va, triggers, channel_base, std::make_index_sequence<kLeaves>{});
    }
    template <class Refs, std::size_t... I>
    static auto BindLeavesImpl(const Refs& refs, const VarAccessor& va, const TriggerList& triggers,
                               const std::uint32_t channel_base, std::index_sequence<I...>) {
        return std::make_tuple(BindLeafAt<I>(std::get<I>(refs), va, triggers, channel_base)...);
    }
    template <std::size_t I, class Ref>
    static auto BindLeafAt(const Ref& ref, const VarAccessor& va, const TriggerList& triggers,
                           const std::uint32_t channel_base) {
        if constexpr (kIsVarIdVectorAt<I>) {
            return DiffView(ref, triggers, channel_base + ChannelOffset<I>());
        } else if constexpr (kIsSelectionLeafAt<I>) {
            return ref.BindView(va, triggers);
        } else {
            return ref;
        }
    }

    template <class Refs>
    static auto BindLeaves(const Refs& refs, VarAccessor& va, Subscriber& sub, const PropagationMode mode,
                           const TriggerList& triggers, const std::uint32_t channel_base) {
        return BindLeavesImpl(refs, va, sub, mode, triggers, channel_base, std::make_index_sequence<kLeaves>{});
    }
    template <class Refs, std::size_t... I>
    static auto BindLeavesImpl(const Refs& refs, VarAccessor& va, Subscriber& sub, const PropagationMode mode,
                               const TriggerList& triggers, const std::uint32_t channel_base,
                               std::index_sequence<I...>) {
        return std::make_tuple(BindLeafAt<I>(std::get<I>(refs), va, sub, mode, triggers, channel_base)...);
    }
    template <std::size_t I, class Ref>
    static auto BindLeafAt(const Ref& ref, VarAccessor& va, Subscriber& sub, const PropagationMode mode,
                           const TriggerList& triggers, const std::uint32_t channel_base) {
        if constexpr (kIsRewiringLeafAt<I>) {
            return ref.Bind(va, sub, mode, triggers);
        } else {
            return BindLeafAt<I>(ref, std::as_const(va), triggers, channel_base);
        }
    }

    template <bool kSkipRewiring = false, class Refs, class Fn>
    static void ForEachStaticSlot(const Refs& refs, const std::uint32_t channel_base, Fn& fn) {
        ForEachStaticSlotImpl<kSkipRewiring>(refs, channel_base, fn, std::make_index_sequence<kLeaves>{});
    }
    template <bool kSkipRewiring, class Refs, class Fn, std::size_t... I>
    static void ForEachStaticSlotImpl(const Refs& refs, const std::uint32_t channel_base, Fn& fn,
                                      std::index_sequence<I...>) {
        (StaticSlotAt<I, kSkipRewiring>(std::get<I>(refs), channel_base, fn), ...);
    }
    template <std::size_t I, bool kSkipRewiring, class Ref, class Fn>
    static void StaticSlotAt(const Ref& ref, const std::uint32_t channel_base, Fn& fn) {
        if constexpr (kIsVarIdVectorAt<I>) {
            const std::uint32_t channel = channel_base + ChannelOffset<I>();
            for (const Key k : ref.GetKeys())
                fn(ref[k].GetVarId(), InputSlot(channel, static_cast<std::uint32_t>(k.ToIndex())));
        } else if constexpr (kIsSelectionLeafAt<I>) {
            if constexpr (!(kSkipRewiring && kIsRewiringLeafAt<I>)) ref.ForEachStaticSlot(fn);
        } else {
            fn(ref.GetVarId(), kNoInputSlot);
        }
    }

    template <bool kPrev, class Views, class Fn>
    static void ForEachElemVar(const Views& views, const Key e, Fn& fn) {
        ForEachElemVarImpl<kPrev>(views, e, fn, std::make_index_sequence<kLeaves>{});
    }
    template <bool kPrev, class Views, class Fn, std::size_t... I>
    static void ForEachElemVarImpl(const Views& views, const Key e, Fn& fn, std::index_sequence<I...>) {
        (ElemVarAt<I, kPrev>(std::get<I>(views), e, fn), ...);
    }
    template <std::size_t I, bool kPrev, class View, class Fn>
    static void ElemVarAt(const View& view, const Key e, Fn& fn) {
        if constexpr (kIsVarIdVectorAt<I>) {
            fn(view[e].GetVarId(), ChannelOffset<I>());
        } else if constexpr (kIsSelectionLeafAt<I>) {
            auto shifted = [&](const VarId id, const std::uint32_t offset) { fn(id, ChannelOffset<I>() + offset); };
            view.template ForEachElemVar<kPrev>(e, shifted);
        }
    }

    static constexpr std::array<bool, kChannelCount> RewiringKeyChannels() {
        return []<std::size_t... I>(std::index_sequence<I...>) {
            std::array<bool, kChannelCount> mask{};
            (MarkRewiringKeyChannelsAt<I>(mask), ...);
            return mask;
        }(std::make_index_sequence<kLeaves>{});
    }
    template <std::size_t I>
    static constexpr void MarkRewiringKeyChannelsAt(std::array<bool, kChannelCount>& mask) {
        if constexpr (kIsSelectionLeafAt<I>) {
            const auto leaf = InputTraits<std::tuple_element_t<I, Leaves>>::RewiringKeyChannels();
            for (std::size_t c = 0; c < leaf.size(); ++c) mask[ChannelOffset<I>() + c] = leaf[c];
        }
    }

    template <class Refs>
    static bool AnyRewiringScalarChanged(const VarAccessor& va, const Refs& refs) {
        return AnyRewiringScalarChangedImpl(va, refs, std::make_index_sequence<kLeaves>{});
    }
    template <class Refs, std::size_t... I>
    static bool AnyRewiringScalarChangedImpl(const VarAccessor& va, const Refs& refs, std::index_sequence<I...>) {
        return (RewiringScalarChangedAt<I>(va, refs) || ... || false);
    }
    template <std::size_t I, class Refs>
    static bool RewiringScalarChangedAt(const VarAccessor& va, const Refs& refs) {
        if constexpr (kIsSelectionLeafAt<I>) {
            return std::get<I>(refs).AnyRewiringScalarChanged(va);
        } else {
            return false;
        }
    }

    template <class Refs, class KeyRef, class Fn>
    static void ForEachDeclaredSlot(const Refs& refs, const KeyRef& keys, const std::uint32_t channel_base, Fn& fn,
                                    const std::array<std::uint32_t, kLeaves>& backs = {}) {
        ForEachDeclaredSlotImpl(refs, keys, channel_base, fn, backs, std::make_index_sequence<kLeaves>{});
    }
    template <class Refs, class KeyRef, class Fn, std::size_t... I>
    static void ForEachDeclaredSlotImpl(const Refs& refs, const KeyRef& keys, const std::uint32_t channel_base, Fn& fn,
                                        const std::array<std::uint32_t, kLeaves>& backs, std::index_sequence<I...>) {
        (DeclaredSlotAt<I>(std::get<I>(refs), keys, channel_base + ChannelOffset<I>() - backs[I], fn), ...);
    }
    template <std::size_t I, class Ref, class KeyRef, class Fn>
    static void DeclaredSlotAt(const Ref& ref, const KeyRef& keys, const std::uint32_t channel, Fn& fn) {
        if constexpr (kIsVarIdVectorAt<I>) {
            auto declare = [&](const std::uint32_t slot, const Key e) {
                fn(ref[e].GetVarId(), InputSlot(channel, slot));
            };
            keys.ForEachDeclaredSlot(ref.size(), declare);
        } else if constexpr (kIsSelectionLeafAt<I>) {
            ref.ForEachDeclaredSlot(keys, channel, fn);
        } else {
            fn(ref.GetVarId(), kNoInputSlot);
        }
    }

    template <class Refs>
    static void CollectScalarVars(const Refs& refs, std::vector<VarId>& out) {
        CollectScalarVarsImpl(refs, out, std::make_index_sequence<kLeaves>{});
    }
    template <class Refs, std::size_t... I>
    static void CollectScalarVarsImpl(const Refs& refs, std::vector<VarId>& out, std::index_sequence<I...>) {
        (ScalarVarAt<I>(std::get<I>(refs), out), ...);
    }
    template <std::size_t I, class Ref>
    static void ScalarVarAt(const Ref& ref, std::vector<VarId>& out) {
        if constexpr (kIsSelectionLeafAt<I>) {
            ref.CollectScalarVars(out);
        } else if constexpr (!kIsVarIdVectorAt<I>) {
            out.push_back(ref.GetVarId());
        }
    }

    template <class Refs>
    static DistinctIndices<Key, InputSlot> ChangedKeys(const Refs& refs) {
        if constexpr (kChannelCount > 0) {
            const auto& leaf = std::get<FirstChanneled()>(refs);
            const std::uint32_t band_start = leaf.FirstChannel() - ChannelOffset<FirstChanneled()>();
            return leaf.Triggers().template DistinctIndicesIn<Key>(band_start, kChannelCount, leaf.GetKeys().size());
        } else {
            return {};
        }
    }

    template <class Refs>
    static bool AnyScalarChanged(const VarAccessor& va, const Refs& refs) {
        return AnyScalarChangedImpl(va, refs, std::make_index_sequence<kLeaves>{});
    }
    template <class Refs, std::size_t... I>
    static bool AnyScalarChangedImpl(const VarAccessor& va, const Refs& refs, std::index_sequence<I...>) {
        return (ScalarChangedAt<I>(va, refs) || ...);
    }

    template <std::size_t I, class Refs>
    static bool ScalarChangedAt(const VarAccessor& va, const Refs& refs) {
        if constexpr (kIsVarIdVectorAt<I>) {
            return false;
        } else if constexpr (kIsSelectionLeafAt<I>) {
            return std::get<I>(refs).AnyScalarChanged(va);
        } else {
            return va.IsChanged(std::get<I>(refs));
        }
    }

    template <std::size_t Split, class Refs>
    static T Eval(const E& expr, const VarAccessor& va, const Refs& refs, const Key key) {
        return ExprEvaluator<E, 0>::Eval(expr, ArrayReader<Key, Split>{va, key}, refs);
    }

    template <class Refs>
    static T EvalCur(const E& expr, const VarAccessor& va, const Refs& refs, const Key key) {
        return Eval<kLeaves>(expr, va, refs, key);
    }

    template <class Refs>
    static T EvalPrev(const E& expr, const VarAccessor& va, const Refs& refs, const Key key) {
        return ExprEvaluator<E, 0>::Eval(expr, ArrayReader<Key, 0, true>{va, key}, refs);
    }

    template <class Refs>
    static DistinctIndices<Key, InputSlot> TransitionKeys(const VarAccessor& va, const Refs& refs) {
        if constexpr (raden::kIsDebug) {
            if (AnyScalarChanged(va, refs)) [[unlikely]] {
                throw raden::util::Exception("差分の遷移はスカラーの葉が変化した伝播では使えません。");
            }
        }
        return ChangedKeys(refs);
    }
};

template <std::size_t Offset, class Refs, std::size_t... I>
auto SliceRefsImpl(const Refs& refs, std::index_sequence<I...>) {
    return std::tie(std::get<Offset + I>(refs)...);
}
template <std::size_t Offset, std::size_t Count, class Refs>
auto SliceRefs(const Refs& refs) {
    return SliceRefsImpl<Offset>(refs, std::make_index_sequence<Count>{});
}

template <class E, class LeafIn, class In>
struct IndexedBinding {
    E expr;
    LeafIn leaf_in;
    std::string shape;
    In in;
    std::size_t size;
    std::vector<ExprLabelPart> label;

    template <class ModelT>
    InvariantKey MakeKey(ModelT& model, const Label label) const {
        return detail::DerivedKeyAccess::MakeKey(model, label, leaf_in, shape);
    }
};

template <IndexedExpr E, std::size_t I, class Leaf>
auto LeafInputAt(const Leaf& leaf, const std::uint32_t back) {
    if constexpr (IndexedLayout<E>::template kIsAliasableAt<I>) {
        using D = std::remove_cvref_t<decltype(DiffIfArray(leaf))>;
        return AliasedLeaf<D>{DiffIfArray(leaf), back};
    } else {
        return DiffIfArray(leaf);
    }
}

template <IndexedExpr E, class Leaves, std::size_t... I>
auto LeafInputs(const Leaves& leaves, const std::array<std::uint32_t, sizeof...(I)>& backs, std::index_sequence<I...>) {
    return In(LeafInputAt<E, I>(std::get<I>(leaves), backs[I])...);
}

template <class ModelT, IndexedExpr E>
auto BindIndexedExpr(ModelT& model, const E& expr) {
    E bound = expr;
    InternConstants(model, bound);
    const auto leaves = CollectVars(bound);
    std::string shape;
    const IndexedShapeResolver<ModelT> resolver{model};
    ExprToString(bound, shape, resolver);
    std::vector<ExprLabelPart> label = MakeExprLabel(bound, IndexedLabelLeafOf{});

    auto leaf_in = std::apply([](const auto&... leaf) { return In(leaf...); }, leaves);
    using Layout = IndexedLayout<E>;
    auto in = LeafInputs<E>(leaves, Layout::ChannelBacks(leaves), std::make_index_sequence<Layout::kLeaves>{});
    return IndexedBinding<E, decltype(leaf_in), decltype(in)>{
        std::move(bound), std::move(leaf_in),          std::move(shape),
        std::move(in),    resolver.array_size.value(), std::move(label)};
}

template <IndexedExpr E>
struct IndexedConstrImpl {
    using Layout = IndexedLayout<E>;
    using Key = typename Layout::Key;

    template <class Refs>
    static bool HoldsAll(const E& expr, const VarAccessor& va, const Refs& refs) {
        for (const Key key : Layout::Keys(expr, refs)) {
            if (!Layout::EvalCur(expr, va, refs, key)) return false;
        }
        return true;
    }

    template <class Refs>
    static bool HoldsChanged(const E& expr, const VarAccessor& va, const Refs& refs) {
        for (const Key key : Layout::ChangedKeys(refs)) {
            if (!Layout::EvalCur(expr, va, refs, key)) return false;
        }
        return true;
    }

    template <class Refs>
    static std::vector<ViolatedKeyRecord> ViolatedKeys(const E& expr, const VarAccessor& va, const Refs& refs) {
        std::vector<ViolatedKeyRecord> violated;
        for (const Key key : Layout::Keys(expr, refs)) {
            if (Layout::EvalCur(expr, va, refs, key)) {
                continue;
            }
            ViolatedKeyRecord record{key.ToIndex(), DescribeKey(key), {}};
            auto collect = [&record](const VarId var_id, std::uint32_t) {
                if (std::ranges::find(record.element_var_ids, var_id) == record.element_var_ids.end()) {
                    record.element_var_ids.push_back(var_id);
                }
            };
            Layout::template ForEachElemVar<false>(refs, key, collect);
            violated.push_back(std::move(record));
        }
        return violated;
    }
};

template <IndexedExpr E>
auto IndexedConstrFunc(E expr) {
    using Impl = IndexedConstrImpl<E>;
    return [expr = std::move(expr)](const VarAccessor& va, const PropagationMode mode, const auto& refs) -> bool {
        if (mode == PropagationMode::Full || Impl::Layout::AnyScalarChanged(va, refs)) [[unlikely]] {
            return Impl::HoldsAll(expr, va, refs);
        }
        return Impl::HoldsChanged(expr, va, refs);
    };
}

template <IndexedExpr E>
auto IndexedViolatedKeysFunc(E expr) {
    using Impl = IndexedConstrImpl<E>;
    return [expr = std::move(expr)](const VarAccessor& va, const auto& refs) {
        return Impl::ViolatedKeys(expr, va, refs);
    };
}

}  // namespace raden::cbls::detail

namespace raden::cbls {

template <class D>
struct InputTraits<detail::AliasedLeaf<D>> {
    using Descriptor = detail::AliasedLeaf<D>;

    static constexpr std::uint32_t kChannelCount = InputTraits<D>::kChannelCount;

    static auto StaticInputs(const Descriptor& aliased) { return InputTraits<D>::StaticInputs(aliased.leaf); }
    static void AppendIdentity(detail::IdentityRecord& record, const Descriptor& aliased) {
        InputTraits<D>::AppendIdentity(record, aliased.leaf);
    }
    static auto ToRef(const Descriptor& aliased, const auto& make_ref, const std::uint32_t channel_base) {
        return InputTraits<D>::ToRef(aliased.leaf, make_ref, channel_base - aliased.channel_back);
    }
};

}  // namespace raden::cbls

#endif  // RADEN_CBLS_DETAIL_INDEXED_EXPR_BINDING_H
