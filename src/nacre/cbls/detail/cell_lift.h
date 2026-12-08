#ifndef NACRE_CBLS_DETAIL_CELL_LIFT_H
#define NACRE_CBLS_DETAIL_CELL_LIFT_H

#include <algorithm>
#include <boost/unordered/unordered_flat_set.hpp>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/cbls/cell_ref_array.h"
#include "nacre/cbls/detail/binding_cells.h"
#include "nacre/cbls/detail/block_trigger_partition.h"
#include "nacre/cbls/detail/derived_key_access.h"
#include "nacre/cbls/detail/input_roles.h"
#include "nacre/cbls/detail/output_array.h"
#include "nacre/cbls/detail/select_cells.h"
#include "nacre/cbls/detail/selection_changes.h"
#include "nacre/cbls/model.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/strong_id.h"

namespace nacre::cbls::detail {

template <class Core>
concept DeclaresCellOutputs = requires {
    { Core::kCellOutputs } -> std::convertible_to<std::size_t>;
};

template <class Core, class Outs, class Works, class Block>
concept CellLiftCore = DeclaresCellOutputs<Core> && requires(const Core& core, VarAccessor& va, const CellKey c,
                                                             Outs& outs, const Works& works, const Block& block) {
    core.Full(va, c, outs, works, block);
    core.Update(va, c, outs, works, block);
    core.Build(va, c, outs, works, block);
    core.Clear(va, c, outs, works, block);
    core.Reset(va, c, outs, works);
};

template <class Core>
inline constexpr bool kCoreReadsOrder = requires { requires Core::kReadsOrder; };

template <class T>
struct LiftedOutput {
    using value_type = T;
    InvariantKey key;
};

template <nacre::util::StrongIdType Index, class T>
struct LiftedOutputArray {
    using value_type = T;
    InvariantKey key;
    std::size_t extent;
};

template <class T>
struct LiftedState {
    using value_type = T;
    std::string_view suffix;
};

template <nacre::util::StrongIdType Index, class T>
struct LiftedStateArray {
    using value_type = T;
    std::string_view suffix;
    std::size_t extent;
};

template <nacre::util::StrongIdType BlockKey>
struct CellScratch {
    std::vector<std::uint32_t> touched_epoch_of_cell;
    std::vector<std::uint64_t> start_combo_of_cell;
    std::vector<std::uint32_t> touched_cells;
    std::vector<BlockKey> moved_positions;
    std::vector<BlockKey> changed_positions;
    std::vector<std::uint32_t> keys_touched_cells;
    boost::unordered_flat_set<std::uint32_t> rewired_elem_codes;
    std::uint32_t propagation_epoch = 0;

    template <class Container>
    static void ClearSkippingMetadataWalkWhenEmpty(Container& container) {
        if (!container.empty()) container.clear();
    }

    void Begin(const std::size_t cell_count) {
        if (touched_epoch_of_cell.size() < cell_count) {
            touched_epoch_of_cell.resize(cell_count, 0);
            start_combo_of_cell.resize(cell_count, 0);
        }
        if (++propagation_epoch == 0) {
            std::fill(touched_epoch_of_cell.begin(), touched_epoch_of_cell.end(), 0);
            propagation_epoch = 1;
        }
        touched_cells.clear();
        moved_positions.clear();
        changed_positions.clear();
        keys_touched_cells.clear();
        ClearSkippingMetadataWalkWhenEmpty(rewired_elem_codes);
    }
    void Touch(const std::uint32_t c, const std::uint64_t combo) {
        if (touched_epoch_of_cell[c] == propagation_epoch) return;
        touched_epoch_of_cell[c] = propagation_epoch;
        start_combo_of_cell[c] = combo;
        touched_cells.push_back(c);
    }
};

template <nacre::util::StrongIdType BlockKey>
struct CellTouch {
    CellScratch<BlockKey>* scratch;
    const BindingCells<BlockKey>* cells;
    void operator()(const std::uint32_t c) const { scratch->Touch(c, cells->ComboOfCell(c)); }
};

template <class Core, bool kOutsRebuildable>
class CellLift {
   public:
    static constexpr std::size_t kOutputs = Core::kCellOutputs;

    template <class Inputs, class Outs, class WorkRefs>
    static void Run(const Core& core, VarAccessor& va, const PropagationMode mode, const Inputs& inputs, Outs& outs,
                    const WorkRefs& work_refs) {
        constexpr std::size_t kOutCount = std::tuple_size_v<std::remove_cvref_t<Outs>>;
        constexpr std::size_t kWorkCount = std::tuple_size_v<WorkRefs>;
        constexpr std::size_t kTrailingOutCount = 2;
        constexpr std::size_t kLeadingWorkCount = 2;
        const auto& source = std::get<0>(inputs);
        auto cell_outs = Slice<0>(outs, std::make_index_sequence<kOutCount - kTrailingOutCount>{});
        const auto& cell_of_ref = std::get<kOutCount - kTrailingOutCount>(outs);
        const auto& membership_ref = std::get<kOutCount - 1>(outs);
        const auto works =
            Slice<kLeadingWorkCount>(work_refs, std::make_index_sequence<kWorkCount - kLeadingWorkCount>{});
        static_assert(
            CellLiftCore<Core, decltype(cell_outs), decltype(works),
                         typename std::remove_cvref_t<decltype(source)>::Block>,
            "セルの核は kCellOutputs を申告し、Full / Update / Build / Clear / Reset を持たなければなりません。");
        if (mode == PropagationMode::Full) [[unlikely]] {
            BuildAll(core, va, source, cell_outs, cell_of_ref, works, membership_ref);
            return;
        }
        if constexpr (std::remove_cvref_t<decltype(source)>::kKeysOnlyTriggers) {
            PropagateKeysOnly(core, va, source, cell_outs, works, membership_ref);
        } else {
            Propagate(core, va, source, cell_outs, cell_of_ref, works, membership_ref,
                      va.MutateValue(std::get<0>(work_refs)), va.MutateValue(std::get<1>(work_refs)));
        }
    }

   private:
    template <std::size_t kFirst, class Tuple, std::size_t... I>
    static auto Slice(Tuple& tuple, std::index_sequence<I...>) {
        return std::forward_as_tuple(std::get<kFirst + I>(tuple)...);
    }

    template <class Source, class CellOuts, class CellOfRef, class Works, class MembershipRef>
    static void BuildAll(const Core& core, VarAccessor& va, const Source& source, CellOuts& cell_outs,
                         const CellOfRef& cell_of_ref, const Works& works, const MembershipRef& membership_ref) {
        using BlockKey = typename Source::BlockKey;
        std::vector<std::uint64_t> combos(source.PositionCount());
        for (const BlockKey t : source.Positions()) combos[t.ToIndex()] = source.template ComboAt<kAtCurrent>(t);
        const BindingCells<BlockKey> cells(combos, source.combo_count);
        va.RebuildValue(membership_ref, cells);
        for (std::uint32_t c = 0; c < cells.CellCount(); ++c) {
            const CellKey cell = CellKey::FromIndex(c);
            const std::uint64_t combo = cells.ComboOfCell(c);
            if (c != cells.NullCell() && combo != BindingCells<BlockKey>::kNoCombo) {
                for (const auto e : source.KeysOf(combo)) source.SubscribeElem(cell, combo, e);
                source.SubscribeKeys(cell, combo);
                core.Full(va, cell, cell_outs, works, source.ForCell(combo));
            } else {
                core.Reset(va, cell, cell_outs, works);
            }
        }
        for (const BlockKey t : source.Positions()) va.SetValue(cell_of_ref[t], CellKey::FromIndex(cells.CellOf(t)));
    }

    template <class Source, class CellOuts, class CellOfRef, class Works, class MembershipRef>
    static void Propagate(const Core& core, VarAccessor& va, const Source& source, CellOuts& cell_outs,
                          const CellOfRef& cell_of_ref, const Works& works, const MembershipRef& membership_ref,
                          BlockTriggerPartition<CellKey>& partition, CellScratch<typename Source::BlockKey>& scratch) {
        using BlockKey = typename Source::BlockKey;
        constexpr std::uint64_t kNoCombo = BindingCells<BlockKey>::kNoCombo;
        const BindingCells<BlockKey>& cells = va.GetValue(membership_ref);
        const std::size_t cell_slots = cells.CellCount();
        scratch.Begin(cell_slots);
        if constexpr (!Source::kFixedCombos) MovePositions(source, va, membership_ref, cells, scratch);
        partition.Clear(cell_slots);
        source.ForEachTrigger(
            [&](const CellKey c, const typename Source::Key e) {
                partition.Add(c, static_cast<std::uint32_t>(e.ToIndex()));
            },
            [&](const std::uint32_t c) { scratch.keys_touched_cells.push_back(c); });
        partition.Finish();
        for (const CellKey c : partition.Blocks()) {
            const auto index = static_cast<std::uint32_t>(c.ToIndex());
            scratch.Touch(index, cells.ComboOfCell(index));
        }
        for (const std::uint32_t c : scratch.keys_touched_cells) scratch.Touch(c, cells.ComboOfCell(c));
        const std::uint32_t null_cell = cells.NullCell();
        const bool rewiring_scalar_changed = source.AnyRewiringScalarChanged(va);
        const bool rows_scalar_changed = source.RowsScalarChanged(va);
        if (rows_scalar_changed) [[unlikely]] {
            for (std::uint32_t c = 0; c < cell_slots; ++c) {
                if (c != null_cell && cells.ComboOfCell(c) != kNoCombo) scratch.Touch(c, cells.ComboOfCell(c));
            }
        }
        for (const std::uint32_t c : scratch.touched_cells) {
            if (c == null_cell) continue;
            const CellKey cell = CellKey::FromIndex(c);
            const std::uint64_t end = cells.ComboOfCell(c);
            const std::uint64_t start = Source::kFixedCombos ? end : scratch.start_combo_of_cell[c];
            if (start == end) {
                if (end == kNoCombo) continue;
                const auto keys = source.KeysOf(end);
                const bool keys_changed = keys.Changed();
                const auto written = partition.Written(cell);
                if (keys_changed) Churn(source, cell, end, keys, &scratch);
                if constexpr (Source::kElemVarsVary) {
                    Rewire(source, rewiring_scalar_changed, cell, end, keys, written, scratch);
                }
                if (rows_scalar_changed) [[unlikely]] {
                    Replace(core, va, cell, cell_outs, works, source.ForCell(end, keys, written));
                    continue;
                }
                bool order_changed = false;
                if constexpr (kCoreReadsOrder<Core>) {
                    if constexpr (requires { keys.OrderTouched(); }) order_changed = keys.OrderTouched();
                }
                if (keys_changed || order_changed || !written.empty()) {
                    core.Update(va, cell, cell_outs, works, source.ForCell(end, keys, written));
                }
                continue;
            }
            if constexpr (!Source::kFixedCombos) {
                if (start != kNoCombo) {
                    source.KeysOf(start).ForEachAtStart(
                        [&](const auto e) { source.template UnsubscribeElem<kAtTrialStart>(cell, start, e); });
                    source.UnsubscribeKeys(cell, start);
                    core.Clear(va, cell, cell_outs, works, source.ForCell(start));
                }
                if (end != kNoCombo) {
                    for (const auto e : source.KeysOf(end)) source.SubscribeElem(cell, end, e);
                    source.SubscribeKeys(cell, end);
                    core.Build(va, cell, cell_outs, works, source.ForCell(end));
                    for (const BlockKey t : cells.Members(c)) va.SetValue(cell_of_ref[t], cell);
                }
            }
        }
        if constexpr (!Source::kFixedCombos) {
            for (const BlockKey t : scratch.moved_positions) {
                va.SetValue(cell_of_ref[t], CellKey::FromIndex(cells.CellOf(t)));
            }
        }
    }

    template <class Source, class CellOuts, class Works, class MembershipRef>
    static void PropagateKeysOnly(const Core& core, VarAccessor& va, const Source& source, CellOuts& cell_outs,
                                  const Works& works, const MembershipRef& membership_ref) {
        using BlockKey = typename Source::BlockKey;
        source.ForEachKeysTouchedCell([&](const std::uint32_t c) {
            const CellKey cell = CellKey::FromIndex(c);
            const std::uint64_t combo = c;
            if constexpr (nacre::kIsDebug) {
                if (va.GetValue(membership_ref).ComboOfCell(c) != combo) [[unlikely]] {
                    throw nacre::util::Exception("定数の座標の器を占める組が器の番号と一致しません。");
                }
            }
            const auto keys = source.KeysOf(combo);
            const bool keys_changed = keys.Changed();
            if (keys_changed) Churn(source, cell, combo, keys, static_cast<CellScratch<BlockKey>*>(nullptr));
            bool order_changed = false;
            if constexpr (kCoreReadsOrder<Core>) {
                if constexpr (requires { keys.OrderTouched(); }) order_changed = keys.OrderTouched();
            }
            if (keys_changed || order_changed) core.Update(va, cell, cell_outs, works, source.ForCell(combo, keys, {}));
        });
    }

    template <class Source, class Keys, class BlockKey>
    static void Churn(const Source& source, const CellKey cell, const std::uint64_t combo, const Keys& keys,
                      CellScratch<BlockKey>* scratch) {
        if constexpr (Source::kElemVarsVary) {
            keys.ForEachMembershipChange(
                [&](const auto e) {
                    source.SubscribeElem(cell, combo, e);
                    scratch->rewired_elem_codes.insert(source.ElemCode(cell, e));
                },
                [&](const auto e) {
                    if (scratch->rewired_elem_codes.insert(source.ElemCode(cell, e)).second) {
                        source.template UnsubscribeElem<kAtTrialStart>(cell, combo, e);
                    } else {
                        source.template UnsubscribeElem<kAtCurrent>(cell, combo, e);
                    }
                });
        } else {
            keys.ForEachMembershipChange(
                [&](const auto e) { source.SubscribeElem(cell, combo, e); },
                [&](const auto e) { source.template UnsubscribeElem<kAtCurrent>(cell, combo, e); });
        }
    }

    template <class Source, class Keys, class BlockKey>
    static void Rewire(const Source& source, const bool rewiring_scalar_changed, const CellKey cell,
                       const std::uint64_t combo, const Keys& keys, const std::span<const std::uint32_t> written,
                       CellScratch<BlockKey>& scratch) {
        using Key = typename Source::Key;
        auto rewire = [&](const Key e) {
            if (scratch.rewired_elem_codes.insert(source.ElemCode(cell, e)).second) source.RewireElem(cell, combo, e);
        };
        if (rewiring_scalar_changed) [[unlikely]] {
            for (const Key e : keys) rewire(e);
            return;
        }
        for (const std::uint32_t index : written) {
            const Key e = Key::FromIndex(index);
            if (keys.contains(e)) rewire(e);
        }
    }

    template <class CellOuts, class Works, class Block>
    static void Replace(const Core& core, VarAccessor& va, const CellKey cell, CellOuts& cell_outs, const Works& works,
                        const Block& block) {
        if constexpr (requires { core.Replace(va, cell, cell_outs, works, block); }) {
            core.Replace(va, cell, cell_outs, works, block);
        } else {
            static_assert(!kOutsRebuildable,
                          "値全体を置き換える出力を持つセルの核は、差分伝播の作り直し Replace を持たなければなりません "
                          "(Full の RebuildValue は差分伝播で使えません)。");
            core.Full(va, cell, cell_outs, works, block);
        }
    }

    template <class Source, class MembershipRef, class BlockKey>
    static void MovePositions(const Source& source, VarAccessor& va, const MembershipRef& membership_ref,
                              const BindingCells<BlockKey>& cells, CellScratch<BlockKey>& scratch) {
        const CellTouch<BlockKey> touch{&scratch, &cells};
        BindingCells<BlockKey>* mutable_cells = nullptr;
        const auto move = [&](const BlockKey t) {
            const std::uint64_t to = source.template ComboAt<kAtCurrent>(t);
            if (to == cells.ComboOf(t)) return;
            if (mutable_cells == nullptr) mutable_cells = &va.MutateValue(membership_ref);
            mutable_cells->Move(t, to, touch);
            scratch.moved_positions.push_back(t);
        };
        if (source.AnyScalarChanged(va)) [[unlikely]] {
            for (const BlockKey t : source.Positions()) move(t);
        } else {
            source.CollectChangedPositions(scratch.changed_positions);
            for (const BlockKey t : scratch.changed_positions) move(t);
        }
    }
};

template <nacre::util::StrongIdType Index, class T>
nacre::util::IdVector<Index, Var<T>> MakeIndexedVars(Model& model, const InvariantKey& key, const std::size_t count,
                                                         const std::string_view suffix = {}) {
    nacre::util::IdVector<Index, Var<T>> vars(count);
    for (const Index k : vars.GetKeys()) {
        const InvariantKey key_k = key.Indexed(k.ToIndex());
        vars[k] =
            detail::DerivedKeyAccess::GetOrAddDerivedVar<T>(model, suffix.empty() ? key_k : key_k.Suffixed(suffix));
    }
    return vars;
}

template <nacre::util::StrongIdType Owner, class T>
nacre::util::IdVector<Owner, Var<T>> MakeOutputVars(Model& model, const LiftedOutput<T>&, const InvariantKey& base,
                                                        const std::size_t count) {
    return MakeIndexedVars<Owner, T>(model, base, count);
}
template <nacre::util::StrongIdType Owner, nacre::util::StrongIdType Index, class T>
nacre::util::IdVector<Owner, nacre::util::IdVector<Index, Var<T>>> MakeOutputVars(
    Model& model, const LiftedOutputArray<Index, T>& output, const InvariantKey& base, const std::size_t count) {
    nacre::util::IdVector<Owner, nacre::util::IdVector<Index, Var<T>>> vars(count);
    for (const Owner owner : vars.GetKeys()) {
        vars[owner] = MakeIndexedVars<Index, T>(model, base.Indexed(owner.ToIndex()), output.extent);
    }
    return vars;
}

template <nacre::util::StrongIdType Owner, class T>
nacre::util::IdVector<Owner, Var<T>> MakeStateVars(Model& model, const InvariantKey& owner_key, const InvariantKey&,
                                                       const std::size_t count, const LiftedState<T>& state) {
    return MakeIndexedVars<Owner, T>(model, owner_key, count, state.suffix);
}
template <nacre::util::StrongIdType Owner, nacre::util::StrongIdType Index, class T>
nacre::util::IdVector<Owner, nacre::util::IdVector<Index, Var<T>>> MakeStateVars(
    Model& model, const InvariantKey&, const InvariantKey& first_key, const std::size_t count,
    const LiftedStateArray<Index, T>& state) {
    const InvariantKey array_key = first_key.Suffixed(state.suffix);
    nacre::util::IdVector<Owner, nacre::util::IdVector<Index, Var<T>>> vars(count);
    for (const Owner owner : vars.GetKeys()) {
        vars[owner] = MakeIndexedVars<Index, T>(model, array_key.Indexed(owner.ToIndex()), state.extent);
    }
    return vars;
}

inline InvariantKey MembershipKeyOf(const InvariantKey& first_key) { return first_key.Suffixed("cells"); }

template <nacre::util::StrongIdType BlockKey, class... Outputs>
struct CellVars {
    std::tuple<decltype(MakeOutputVars<CellKey>(std::declval<Model&>(), std::declval<const Outputs&>(),
                                                std::declval<const InvariantKey&>(), 0))...>
        cells;
    nacre::util::IdVector<BlockKey, Var<CellKey>> cell_of;
};

template <nacre::util::StrongIdType BlockKey, class... Outputs>
CellVars<BlockKey, Outputs...> MakeCellVars(Model& model, const std::tuple<Outputs...>& outputs,
                                            const std::size_t cell_slots, const std::size_t position_count) {
    return {
        std::apply(
            [&](const auto&... output) {
                return std::tuple{MakeOutputVars<CellKey>(model, output, output.key.Suffixed("cell"), cell_slots)...};
            },
            outputs),
        MakeIndexedVars<BlockKey, CellKey>(model, std::get<0>(outputs).key.Suffixed("cell_of"), position_count)};
}

template <nacre::util::StrongIdType BlockKey, class Core, class S, class... Outputs, class... States,
          class... WorkHandle>
void RegisterLiftedCells(Model& model, const std::string_view label, const S& selection,
                         const std::shared_ptr<const CellLayout>& layout, const Core& core,
                         const CellVars<BlockKey, Outputs...>& vars, const std::tuple<Outputs...>& outputs,
                         const std::tuple<States...>& states, const WorkHandle&... works) {
    const std::size_t cell_slots = CellSlotCount(layout->combo_count, layout->position_count);
    const InvariantKey cell_key = std::get<0>(outputs).key.Suffixed("cell");
    const auto cell_states = std::apply(
        [&](const auto&... state) {
            return std::tuple{MakeStateVars<CellKey>(model, cell_key, std::get<0>(outputs).key, cell_slots, state)...};
        },
        states);
    const Var<BindingCells<BlockKey>> membership = detail::DerivedKeyAccess::GetOrAddDerivedVar<BindingCells<BlockKey>>(
        model, MembershipKeyOf(std::get<0>(outputs).key));
    const auto outs =
        std::apply([](const auto&... output_vars) { return Out(output_vars...); },
                   std::tuple_cat(vars.cells, cell_states, std::tuple{vars.cell_of}, std::tuple{membership}));
    constexpr bool kOutsRebuildable = (VarAccessorRebuildable<typename Outputs::value_type> || ... || false) ||
                                      (VarAccessorRebuildable<typename States::value_type> || ... || false);
    using Lift = CellLift<Core, kOutsRebuildable>;
    model.GetOrAddInvariant(
        LibraryLabel(label), In(CellSelection<S>{selection, layout}), outs,
        Work(model.AddWork<BlockTriggerPartition<CellKey>>(), model.AddWork<CellScratch<BlockKey>>(), works...),
        [core](VarAccessor& va, PropagationMode mode, const auto& inputs, auto& output_refs, const auto& work_refs) {
            Lift::Run(core, va, mode, inputs, output_refs, work_refs);
        });
}

template <class CellElem>
auto IssueCellArray(Model& model, nacre::util::IdVector<CellKey, CellElem> vars) {
    return VarGroupEntry::IssueNewCellGroup(model, std::move(vars));
}

template <class Elem>
struct LiftedValueOf;
template <class T>
struct LiftedValueOf<Var<T>> {
    using type = T;
};
template <nacre::util::StrongIdType Index, class T>
struct LiftedValueOf<nacre::util::IdVector<Index, Var<T>>> {
    using type = VarArray<Index, T>;
};

template <nacre::util::StrongIdType BlockKey>
inline constexpr ArrayKeySpace kPositionKeySpace =
    std::is_same_v<BlockKey, FlatIndex> ? ArrayKeySpace::LeaveOuterUndeclared : ArrayKeySpace::Declare;

template <nacre::util::StrongIdType BlockKey, class CellOutputVars>
auto IssueCellRefArray(Model& model, CellOutputVars cell_vars,
                       const nacre::util::IdVector<BlockKey, Var<CellKey>>& cell_of) {
    using R = typename LiftedValueOf<typename CellOutputVars::value_type>::type;
    return CellRefArray<BlockKey, R>{IssueCellArray(model, std::move(cell_vars)),
                                     VarGroupEntry::IssueNewArrayGroup(model, cell_of, kPositionKeySpace<BlockKey>)};
}

template <nacre::util::StrongIdType BlockKey, class Elem>
auto IssuePositions(Model& model, nacre::util::IdVector<BlockKey, Elem> positions) {
    return IssueArrayWithoutGroup(model, std::move(positions), kPositionKeySpace<BlockKey>);
}

template <nacre::util::StrongIdType BlockKey, class CellOutputVars>
auto IssueAliasArray(Model& model, const CellOutputVars& cell_vars, const CellLayout& layout) {
    VarGroupEntry::IssueNewCellGroup(model, cell_vars);
    nacre::util::IdVector<BlockKey, typename CellOutputVars::value_type> positions(layout.position_count);
    for (const BlockKey t : positions.GetKeys()) {
        positions[t] = cell_vars[CellKey::FromIndex(static_cast<std::size_t>(layout.combo_of_position[t.ToIndex()]))];
    }
    return IssuePositions(model, std::move(positions));
}

template <nacre::util::StrongIdType BlockKey, bool kCellRefs = false, class Core, class InSel, class... Outputs,
          class... States, class... WorkHandle>
auto RegisterLiftedArray(Model& model, const std::string_view label, const InSel& in, const std::size_t count,
                         const Core& core, const std::tuple<Outputs...>& outputs, const std::tuple<States...>& states,
                         const WorkHandle&... works) {
    const InvariantKey& first_key = std::get<0>(outputs).key;
    using S = std::remove_cvref_t<std::tuple_element_t<0, decltype(in.tuple_)>>;
    static_assert(
        DeclaresCellOutputs<Core>,
        "持ち上げの核はセルの出力の数 kCellOutputs を申告しなければなりません (持ち上げの経路はセルの 1 つです)。");
    static_assert(CellSelectable<S>,
                  "持ち上げの入力は、表とキーを静的な配列と座標に分解できる選択の配列でなければなりません。");
    const S& selection = std::get<0>(in.tuple_);
    constexpr bool kFixedCombos = TableCoordinateTraits<typename S::table_type>::kConstant &&
                                  KeyCoordinateTraits<typename S::keys_type>::kConstant;
    const auto layout = std::make_shared<const CellLayout>(MakeCellLayout(selection));
    const auto register_cells = [&] {
        const std::size_t cell_slots = count == 0 ? 0 : CellSlotCount(layout->combo_count, layout->position_count);
        auto vars = MakeCellVars<BlockKey>(model, outputs, cell_slots, count);
        if (count != 0 &&
            !detail::DerivedKeyAccess::HasVar<BindingCells<BlockKey>>(model, MembershipKeyOf(first_key))) {
            RegisterLiftedCells<BlockKey>(model, label, selection, layout, core, vars, outputs, states, works...);
        }
        return vars;
    };
    if constexpr (kFixedCombos && !kCellRefs) {
        const auto vars = register_cells();
        VarGroupEntry::IssueNewArrayGroup(model, vars.cell_of, kPositionKeySpace<BlockKey>);
        return std::apply(
            [&](const auto&... cell_vars) {
                return std::tuple{IssueAliasArray<BlockKey>(model, cell_vars, *layout)...};
            },
            vars.cells);
    } else {
        auto vars = register_cells();
        return std::apply(
            [&](auto&... cell_vars) {
                return std::tuple{IssueCellRefArray<BlockKey>(model, std::move(cell_vars), vars.cell_of)...};
            },
            vars.cells);
    }
}

}  // namespace nacre::cbls::detail

#endif  // NACRE_CBLS_DETAIL_CELL_LIFT_H
