#ifndef NACRE_CBLS_DETAIL_SELECT_CELLS_H
#define NACRE_CBLS_DETAIL_SELECT_CELLS_H

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/cbls/cell_ref_array.h"
#include "nacre/cbls/detail/select_coordinates.h"
#include "nacre/cbls/input_descriptor.h"
#include "nacre/cbls/input_slot.h"
#include "nacre/cbls/select.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/util/strong_id.h"

namespace nacre::cbls::detail {
template <class S>
concept CellSelectable = CoordinateDecomposable<S>;

template <class Rows>
concept RowsWithElemVars =
    requires(const Rows& rows, const std::uint64_t r, const std::size_t e, void (*fn)(VarId, std::uint32_t)) {
        rows.template ForEachElemVar<kAtCurrent>(r, e, fn);
        rows.template ForEachElemVar<kAtTrialStart>(r, e, fn);
    };

template <class Rows>
concept RowsWithVaryingElemVars = RowsWithElemVars<Rows> && requires { requires Rows::kElemVarsVary; };

template <class Rows>
concept RowsWithScalars = requires(const Rows& rows, const VarAccessor& va) {
    { rows.AnyScalarChanged(va) } -> std::convertible_to<bool>;
};

inline std::size_t CellSlotCount(const std::uint64_t combo_count, const std::size_t position_count) {
    return static_cast<std::size_t>(std::min<std::uint64_t>(combo_count, position_count)) + 1;
}

template <nacre::util::StrongIdType BlockKey_, class Rows, class Containers, class Combos>
struct CellArraySource {
    using Key = typename Containers::Key;
    using BlockKey = BlockKey_;
    using KeysViewT = typename Containers::KeysView;
    using CellLookup = typename Rows::RowLookup;
    using Block = KeyedSource<CellLookup, KeysViewT, BlockSlots>;
    static constexpr std::uint32_t kElemChannelCount = CellLookup::kElemChannelCount;
    static constexpr bool kElemVarsVary = RowsWithVaryingElemVars<Rows>;
    static constexpr bool kFixedCombos = std::is_same_v<Combos, FixedCombos<BlockKey>>;
    static constexpr bool kKeysOnlyTriggers =
        kFixedCombos && kElemChannelCount == 0 && !RowsWithScalars<Rows> && !kElemVarsVary;

    Rows rows;
    Containers containers;
    Combos combos;
    const TriggerList* triggers;
    std::uint32_t channel_base;
    Subscriber* subscriber;
    std::uint64_t combo_count;
    std::size_t position_count;
    BlockSlotCodec codec;

    auto Positions() const noexcept { return nacre::util::KeyRange<BlockKey>(position_count); }
    std::size_t PositionCount() const noexcept { return position_count; }

    template <bool kPrev>
    std::uint64_t ComboAt(const BlockKey t) const {
        return combos.template At<kPrev>(t);
    }
    void CollectChangedPositions(std::vector<BlockKey>& out) const { combos.CollectChanged(out); }
    bool AnyScalarChanged(const VarAccessor&) const { return combos.AnyScalarChanged(); }
    KeysViewT KeysOf(const std::uint64_t combo) const { return containers.KeysOf(combos.ContainerOf(combo)); }
    bool RowsScalarChanged(const VarAccessor& va) const {
        if constexpr (RowsWithScalars<Rows>) {
            return rows.AnyScalarChanged(va);
        } else {
            return false;
        }
    }
    bool AnyRewiringScalarChanged(const VarAccessor& va) const {
        if constexpr (kElemVarsVary) {
            return rows.AnyRewiringScalarChanged(va);
        } else {
            return false;
        }
    }
    std::uint32_t ElemCode(const CellKey c, const Key e) const { return codec.Encode(c.ToIndex(), e.ToIndex()); }
    template <class Fn>
    void ForEachKeysTouchedCell(Fn&& fn) const {
        if constexpr (Containers::kContainerEdges) {
            for (const InputSlot slot : *triggers) {
                if (slot.Channel() == containers.channel) fn(slot.Index());
            }
        }
    }

    Block ForCell(const std::uint64_t combo, const std::span<const std::uint32_t> written = {}) const {
        return ForCell(combo, KeysOf(combo), written);
    }
    Block ForCell(const std::uint64_t combo, const KeysViewT& keys,
                  const std::span<const std::uint32_t> written) const {
        return {rows.ForRow(combos.RowOf(combo)), keys, triggers, channel_base, codec.table_size, BlockSlots{written}};
    }

    template <class OnElem, class OnKeys>
    void ForEachTrigger(OnElem&& on_elem, OnKeys&& on_keys) const {
        if constexpr (kElemChannelCount > 0 || Containers::kContainerEdges) {
            for (const InputSlot slot : *triggers) {
                if constexpr (kElemChannelCount > 0) {
                    if (InChannelBand(slot, channel_base, kElemChannelCount)) {
                        const auto [c, e] = codec.Decode(slot.Index());
                        on_elem(CellKey::FromIndex(c), Key::FromIndex(e));
                        continue;
                    }
                }
                if constexpr (Containers::kContainerEdges) {
                    if (slot.Channel() == containers.channel) on_keys(slot.Index());
                }
            }
        }
    }

    void SubscribeElem(const CellKey c, const std::uint64_t combo, const Key e) const {
        if constexpr (RowsWithElemVars<Rows>) {
            auto subscribe = [&](const VarId id, const std::uint32_t offset) {
                subscriber->Subscribe(id, ElemSlot(c, e, offset));
            };
            rows.template ForEachElemVar<kAtCurrent>(combos.RowOf(combo), e.ToIndex(), subscribe);
        } else if constexpr (Rows::kElemEdges) {
            subscriber->Subscribe(ElemVar(combo, e), ElemSlot(c, e, 0));
        }
    }
    template <bool kPrev>
    void UnsubscribeElem(const CellKey c, const std::uint64_t combo, const Key e) const {
        if constexpr (RowsWithElemVars<Rows>) {
            std::array<std::pair<VarId, std::uint32_t>, kElemChannelCount> held{};
            std::size_t count = 0;
            auto collect = [&](const VarId id, const std::uint32_t offset) { held[count++] = {id, offset}; };
            rows.template ForEachElemVar<kPrev>(combos.RowOf(combo), e.ToIndex(), collect);
            while (count > 0) {
                --count;
                subscriber->Unsubscribe(held[count].first, ElemSlot(c, e, held[count].second));
            }
        } else if constexpr (Rows::kElemEdges) {
            subscriber->Unsubscribe(ElemVar(combo, e), ElemSlot(c, e, 0));
        }
    }
    void RewireElem(const CellKey c, const std::uint64_t combo, const Key e) const
        requires kElemVarsVary
    {
        ElemVarList<kElemChannelCount> prev;
        ElemVarList<kElemChannelCount> cur;
        auto collect_prev = [&](const VarId id, const std::uint32_t offset) { prev.Add(id, offset); };
        auto collect_cur = [&](const VarId id, const std::uint32_t offset) { cur.Add(id, offset); };
        const std::uint64_t row = combos.RowOf(combo);
        rows.template ForEachElemVar<kAtTrialStart>(row, e.ToIndex(), collect_prev);
        rows.template ForEachElemVar<kAtCurrent>(row, e.ToIndex(), collect_cur);
        ReconcileElemEdges(*subscriber, prev, cur, [&](const std::uint32_t offset) { return ElemSlot(c, e, offset); });
    }
    void SubscribeKeys(const CellKey c, const std::uint64_t combo) const {
        if constexpr (Containers::kContainerEdges) {
            subscriber->Subscribe(containers.ContainerVar(combos.ContainerOf(combo)), KeysSlot(c));
        }
    }
    void UnsubscribeKeys(const CellKey c, const std::uint64_t combo) const {
        if constexpr (Containers::kContainerEdges) {
            subscriber->Unsubscribe(containers.ContainerVar(combos.ContainerOf(combo)), KeysSlot(c));
        }
    }

   private:
    VarId ElemVar(const std::uint64_t combo, const Key e) const {
        return rows.ElemVar(combos.RowOf(combo), e.ToIndex());
    }
    InputSlot ElemSlot(const CellKey c, const Key e, const std::uint32_t offset) const {
        return InputSlot(channel_base + offset, codec.Encode(c.ToIndex(), e.ToIndex()));
    }
    InputSlot KeysSlot(const CellKey c) const {
        return InputSlot(containers.channel, static_cast<std::uint32_t>(c.ToIndex()));
    }
};

template <class S, class Inner>
struct CellSelectionRef {
    Inner inner;
    std::shared_ptr<const CellLayout> layout;
    BlockSlotCodec codec;

    auto Bind(VarAccessor& va, Subscriber& sub, const PropagationMode mode, const TriggerList& triggers) const {
        auto parts = BindCoordinateParts<S>(inner, *layout, va, sub, mode, triggers);
        if (mode == PropagationMode::Full) [[unlikely]] {
            auto subscribe = [&](const VarId id, const InputSlot slot) { sub.Subscribe(id, slot); };
            ForEachCoordinateLeafSlot(inner, subscribe);
            ForEachRowScalarSlot(inner.table, subscribe);
        }
        using BlockKey = typename S::keys_type::block_key_type;
        return CellArraySource<BlockKey, decltype(parts.rows), decltype(parts.containers), decltype(parts.combos)>{
            std::move(parts.rows),
            std::move(parts.containers),
            std::move(parts.combos),
            &triggers,
            inner.channel_base,
            &sub,
            layout->combo_count,
            layout->position_count,
            codec};
    }
};

template <CellSelectable S>
struct CellSelection {
    S selection;
    std::shared_ptr<const CellLayout> layout;
};
}  // namespace nacre::cbls::detail

namespace nacre::cbls {
template <class S>
struct InputTraits<detail::CellSelection<S>> {
    using Descriptor = detail::CellSelection<S>;
    using Inner = detail::SelectionInputTraits<S>;

    static auto StaticInputs(const Descriptor& d) { return Inner::StaticInputs(d.selection); }
    static Descriptor Intern(Model& model, Descriptor d) {
        return {Inner::Intern(model, std::move(d.selection)), std::move(d.layout)};
    }
    static void AppendIdentity(detail::IdentityRecord& record, const Descriptor& d) {
        record.AddString("cells");
        Inner::AppendIdentity(record, d.selection);
    }
    static constexpr std::uint32_t kChannelCount = Inner::kChannelCount;
    static constexpr auto RewiringKeyChannels() { return Inner::RewiringKeyChannels(); }
    static auto ToRef(const Descriptor& d, const auto& make_ref, const std::uint32_t channel_base) {
        detail::CheckSelectionArrayShape(d.layout->row_size,
                                         detail::CellSlotCount(d.layout->combo_count, d.layout->position_count),
                                         S::table_type::kHasTriggers);
        auto inner = Inner::ToRef(d.selection, make_ref, channel_base);
        return detail::CellSelectionRef<S, decltype(inner)>{std::move(inner), d.layout,
                                                            detail::MakeBlockSlotCodec(d.layout->row_size)};
    }
};
}  // namespace nacre::cbls

#endif  // NACRE_CBLS_DETAIL_SELECT_CELLS_H
