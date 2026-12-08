#ifndef NACRE_CBLS_DETAIL_CONTAINER_LIFT_H
#define NACRE_CBLS_DETAIL_CONTAINER_LIFT_H

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/cbls/cell_ref_array.h"
#include "nacre/cbls/detail/aux_table_role.h"
#include "nacre/cbls/detail/cell_lift.h"
#include "nacre/cbls/detail/const_order.h"
#include "nacre/cbls/detail/container_role.h"
#include "nacre/cbls/detail/derived_key_access.h"
#include "nacre/cbls/detail/node_work_types.h"
#include "nacre/cbls/detail/output_array.h"
#include "nacre/cbls/detail/select_keys.h"
#include "nacre/cbls/detail/select_tables.h"
#include "nacre/cbls/key_space.h"
#include "nacre/cbls/model.h"
#include "nacre/cbls/select.h"
#include "nacre/util/exception.h"
#include "nacre/util/traits.h"

namespace nacre::cbls::detail {

template <class KeyP>
using ConstKeysViewT = std::conditional_t<KeyP::kIsOrdered, ContainerKeysView<ConstOrder<typename KeyP::key_type>>,
                                          ConstKeysView<typename KeyP::key_type>>;

template <class Core, class KeyP>
concept FoldsConstantContainer = requires(const Core& core, const ConstKeysViewT<KeyP>& view) { core.Value(view); };

template <class KeyP, class Fn>
auto WithConstKeysView(const Model& model, const KeyP& keys, Fn&& fn) {
    using Key = typename KeyP::key_type;
    if constexpr (KeyP::kIsOrdered) {
        const ConstOrder<Key> order(model.GetKeySpace<Key>().size(), keys.keys);
        return fn(ContainerKeysView<ConstOrder<Key>>{&order});
    } else {
        return fn(ConstKeysView<Key>{&keys.keys});
    }
}

template <class Fn, class R>
struct ContainerScalarCore {
    static constexpr std::size_t kCellOutputs = 1;
    static constexpr bool kReadsOrder = requires { requires Fn::kReadsOrder; };
    static constexpr bool kRecomputesOnUpdate = true;

    Fn fn;
    R empty;

    template <class View>
    auto Value(const View& view) const {
        return fn(view);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        va.SetValue(std::get<0>(outs)[k], fn(block.keys));
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Full(va, k, outs, works, block);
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
        va.SetValue(std::get<0>(outs)[k], empty);
    }
};

struct UniqueNode {};

template <class In, class... Params>
InvariantKey LiftKeyOf(Model& model, const std::string_view label, const In& in, const Params&... params) {
    if constexpr ((std::is_same_v<Params, UniqueNode> || ...)) {
        return detail::DerivedKeyAccess::MakeUniqueKey(model, LibraryLabel(label), in);
    } else {
        return detail::DerivedKeyAccess::MakeKey(model, LibraryLabel(label), in, params...);
    }
}

template <class Core, class Outs, class Works, class Block>
void ApplyContainerCell(const Core& core, VarAccessor& va, const PropagationMode mode, Outs& outs, const Works& works,
                        const Block& block) {
    const CellKey cell = CellKey::FromIndex(0);
    if (mode == PropagationMode::Full) [[unlikely]] {
        core.Full(va, cell, outs, works, block);
        return;
    }
    if constexpr (requires { block.Replaced(); }) {
        if (block.Replaced()) {
            if constexpr (requires { core.Replace(va, cell, outs, works, block); }) {
                core.Replace(va, cell, outs, works, block);
            } else {
                core.Full(va, cell, outs, works, block);
            }
            return;
        }
    }
    core.Update(va, cell, outs, works, block);
}

template <class R, bool CellRefs = false>
struct ScalarOutput {
    static constexpr bool kCellRefs = CellRefs;

    LiftedOutput<R> Declare(const InvariantKey& key) const { return {key}; }
    auto Fold(Model& model, R value) const { return model.AddConst(std::move(value)); }
};

template <nacre::util::StrongIdType Index, class T, bool CellRefs = false>
struct ArrayOutput {
    static constexpr bool kCellRefs = CellRefs;

    std::size_t extent;
    bool intermediate = false;

    LiftedOutputArray<Index, T> Declare(const InvariantKey& key) const { return {key, extent}; }
    auto Fold(Model& model, nacre::util::IdVector<Index, T> value) const { return model.AddConstArray(value); }
};

template <class R>
Var<R> MakeSingleCellOutput(Model& model, const ScalarOutput<R>&, const InvariantKey& key) {
    return detail::DerivedKeyAccess::GetOrAddDerivedVar<R>(model, key);
}
template <nacre::util::StrongIdType Index, class T>
nacre::util::IdVector<Index, Var<T>> MakeSingleCellOutput(Model& model, const ArrayOutput<Index, T>& shape,
                                                              const InvariantKey& key) {
    return MakeIndexedVars<Index, T>(model, key, shape.extent);
}

template <class R>
bool SingleCellOutputBuilt(const Model& model, const Var<R>& out) {
    return model.HasInvariant(out);
}
template <nacre::util::StrongIdType Index, class T>
bool SingleCellOutputBuilt(const Model& model, const nacre::util::IdVector<Index, Var<T>>& out) {
    return out.empty() || model.HasInvariant(out[Index::FromIndex(0)]);
}

template <class R>
Var<R> IssueSingleCellOutput(Model&, const ScalarOutput<R>&, const Var<R>& out) {
    return out;
}
template <nacre::util::StrongIdType Index, class T>
auto IssueSingleCellOutput(Model& model, const ArrayOutput<Index, T>& shape,
                           const nacre::util::IdVector<Index, Var<T>>& out) {
    return shape.intermediate ? IssueArrayWithoutGroup(model, out, ArrayKeySpace::LeaveOuterUndeclared)
                              : IssueOutputArray(model, out);
}

template <class Shape, class Core, class InSel, class... States>
auto RegisterContainerCell(Model& model, const std::string_view label, const InSel& in, const InvariantKey& key,
                           const Shape& shape, const Core& core, const std::tuple<States...>& states) {
    const auto out = MakeSingleCellOutput(model, shape, key);
    if (SingleCellOutputBuilt(model, out)) return IssueSingleCellOutput(model, shape, out);
    nacre::util::IdVector<CellKey, std::remove_cvref_t<decltype(out)>> outs(1);
    outs[CellKey::FromIndex(0)] = out;
    const auto state_vars = std::apply(
        [&](const auto&... state) { return std::tuple{MakeStateVars<CellKey>(model, key, key, 1, state)...}; }, states);
    const auto out_spec = std::apply([&](const auto&... vars) { return Out(outs, vars...); }, state_vars);
    const auto works = AddCoreWorks(model, std::type_identity<typename CoreWorkTypes<Core>::type>{});
    model.GetOrAddInvariant(
        LibraryLabel(label), in, out_spec, WorkOf(works),
        [core](VarAccessor& va, PropagationMode mode, const auto& inputs, auto& output_refs, const auto& work_refs) {
            ApplyContainerCell(core, va, mode, output_refs, work_refs, std::get<0>(inputs));
        });
    return IssueSingleCellOutput(model, shape, out);
}

template <class TableP>
inline constexpr bool kTableBindsRows = false;
template <nacre::util::StrongIdType Key, class Tables, class... BoundPs>
inline constexpr bool kTableBindsRows<AuxTables<Key, Tables, BoundPs...>> = true;
template <nacre::util::StrongIdType Key, class V, class... BoundPs>
inline constexpr bool kTableBindsRows<StridedTable<Key, V, BoundPs...>> = sizeof...(BoundPs) > 0;

template <class S, class Shape, class Core, class... States, class... Params>
auto LiftSelectionAs(Model& model, const std::string_view label, S selection, const Shape& shape, const Core& core,
                     const std::tuple<States...>& states, const Params&... params) {
    if constexpr (S::kShape == SelectShape::One) {
        const auto in = In(InternKeyedInOrder(model, std::move(selection)));
        return RegisterContainerCell(model, label, in, LiftKeyOf(model, label, in, params...), shape, core, states);
    } else {
        using BlockKey = typename S::block_key_type;
        const std::size_t count = selection.keys.Count();
        const auto in = In(InternKeyedInOrder(model, std::move(selection)));
        const InvariantKey key = LiftKeyOf(model, label, in, params...);
        using Works = decltype(AddCoreWorks(model, std::type_identity<typename CoreWorkTypes<Core>::type>{}));
        const bool registers_new_node =
            count != 0 && !detail::DerivedKeyAccess::HasVar<BindingCells<BlockKey>>(model, MembershipKeyOf(key));
        const Works works = registers_new_node
                                ? AddCoreWorks(model, std::type_identity<typename CoreWorkTypes<Core>::type>{})
                                : Works{};
        return std::get<0>(std::apply(
            [&](const auto&... work) {
                return RegisterLiftedArray<BlockKey, Shape::kCellRefs>(model, label, in, count, core,
                                                                       std::tuple{shape.Declare(key)}, states, work...);
            },
            works));
    }
}

template <class Core>
concept RecomputesOnUpdate = requires { requires Core::kRecomputesOnUpdate; };

template <class KeyP>
struct EntryOfContainerTable : std::false_type {};
template <nacre::util::StrongIdType Key, class C, class EntryKeyP>
    requires(EntryKeyP::kShape == SelectShape::Entry && EntryKeyP::kIsVariable && !EntryKeyP::kIsOptional)
struct EntryOfContainerTable<SelectedKeys<TableSelection<StridedTable<Key, Var<C>>, EntryKeyP>>> : std::true_type {};

template <class S, class Shape, class Core>
inline constexpr bool kHoldsEveryContainer = false;
template <class S, class R, class Core>
inline constexpr bool kHoldsEveryContainer<S, ScalarOutput<R>, Core> =
    EntryOfContainerTable<typename S::keys_type>::value && !RecomputesOnUpdate<Core> && std::is_trivially_copyable_v<R>;

template <class S, class R, class Core, class... States, class... Params>
Var<R> LiftEveryContainerThenSelect(Model& model, const std::string_view label, S selection,
                                    const ScalarOutput<R>& shape, const Core& core, const std::tuple<States...>& states,
                                    const Params&... params) {
    using Entry = decltype(S::keys_type::inner);
    using Key = typename Entry::key_type;
    const Entry& entry = selection.keys.inner;
    auto every =
        MakeSelection(std::move(selection.table), BlockKeys<Key, typename Entry::value_type>{*entry.table.values});
    const auto results = LiftSelectionAs(model, label, std::move(every), shape, core, states, params...);
    StridedTable<Key, Var<R>> table{std::make_shared<const nacre::util::IdVector<Key, Var<R>>>(
                                        std::vector<Var<R>>(results.begin(), results.end())),
                                    entry.table.layout, entry.table.issuer};
    return LowerEntry(model,
                      TableSelection<decltype(table), typename Entry::keys_type>{{}, std::move(table), entry.keys});
}

template <ContainerArgument X, class S, class Shape, class Core, class... States, class... Params>
auto LiftContainerAs(Model& model, const std::string_view label, const X& container, S selection, const Shape& shape,
                     const Core& core, const std::tuple<States...>& states, const Params&... params) {
    static_assert(
        !IsVarArrayV<X> && !IsConstArrayV<X>,
        "容器の配列は添字で引いて渡してください (First(model, seqs[t]) など。t = model.Each<Key>())。"
        "式に載せるときは結果を受けてから添字で引いてください (const auto sizes = Size(model, sets[t]); の後に "
        "sizes[t])。");
    using KeyP = ContainerKeyPolicyT<X>;
    if constexpr (kTableBindsRows<typename S::table_type>) {
        return LiftSelectionAs(model, label, std::move(selection), shape, core, states, params...);
    } else if constexpr (kHoldsEveryContainer<S, Shape, Core>) {
        return LiftEveryContainerThenSelect(model, label, std::move(selection), shape, core, states, params...);
    } else if constexpr (KeyP::kShape == SelectShape::One && !KeyP::kIsVariable && FoldsConstantContainer<Core, KeyP>) {
        const auto keys = KeyPolicyOf(container);
        keys.CheckConstants(ConstCheck{model.GetModelId()});
        return shape.Fold(model,
                          WithConstKeysView(model, keys, [&core](const auto& view) { return core.Value(view); }));
    } else {
        return LiftSelectionAs(model, label, std::move(selection), shape, core, states, params...);
    }
}

template <class X, bool kIndexed>
inline constexpr bool kAuxFoldable = kContainerArrayInput<X> || (ContainerKeyPolicyT<X>::kIsVariable && !kIndexed);

template <ContainerArgument X, class LiftShared, class LiftBound, class... Parts>
auto LiftContainerWithTables(const X& container, LiftShared&& lift_shared, LiftBound&& lift_bound, Parts... parts) {
    using KeyP = ContainerKeyPolicyT<X>;
    using Key = typename KeyP::key_type;
    if constexpr (!(AuxPartTraits<Parts>::kBound || ...)) {
        return lift_shared(std::false_type{}, parts.rows.front()...);
    } else {
        auto keys = KeyPolicyOf(container);
        const auto lift_unfolded = [&] {
            return lift_bound(MakeAuxSelection(MakeAuxTables<Key>(std::move(parts)...), std::move(keys)));
        };
        if constexpr (kAuxFoldable<X, (AuxPartTraits<Parts>::kIndexed || ...)>) {
            constexpr bool kCellRefs = IsCellRefArrayV<decltype(lift_unfolded())>;
            if (((!parts.rows.empty() && AuxPartUniform(parts)) && ...)) {
                return lift_shared(std::bool_constant<kCellRefs>{}, parts.rows.front()...);
            }
        }
        return lift_unfolded();
    }
}

template <class R, bool kCellRefs = false, ContainerArgument X, class S, class Core, class... States, class... Params>
auto LiftContainerSelection(Model& model, const std::string_view label, const X& container, S selection,
                            const Core& core, const std::tuple<States...>& states, const Params&... params) {
    return LiftContainerAs(model, label, container, std::move(selection), ScalarOutput<R, kCellRefs>{}, core, states,
                           params...);
}

template <class R, bool kCellRefs = false, ContainerArgument X, class Core, class... States, class... Params>
auto LiftContainer(Model& model, const std::string_view label, const X& container, const Core& core,
                   const std::tuple<States...>& states, const Params&... params) {
    return LiftContainerSelection<R, kCellRefs>(model, label, container, ContainerSelectionOf(container), core, states,
                                                params...);
}

template <nacre::util::StrongIdType Index, class T, bool kCellRefs = false, ContainerArgument X, class Core,
          class... States, class... Params>
auto LiftContainerArray(Model& model, const std::string_view label, const X& container, const std::size_t extent,
                        const Core& core, const std::tuple<States...>& states, const Params&... params) {
    return LiftContainerAs(model, label, container, ContainerSelectionOf(container),
                           ArrayOutput<Index, T, kCellRefs>{extent}, core, states, params...);
}

template <class R, ContainerArgument X, class Fn, class... Params>
auto LiftContainerScalar(Model& model, const std::string_view label, const X& container, const Fn& fn, R empty,
                         const Params&... params) {
    return LiftContainer<R>(model, label, container, ContainerScalarCore<Fn, R>{fn, std::move(empty)}, std::tuple{},
                            params...);
}

}  // namespace nacre::cbls::detail

#endif  // NACRE_CBLS_DETAIL_CONTAINER_LIFT_H
