#ifndef NACRE_CBLS_DETAIL_SELECT_COORDINATES_H
#define NACRE_CBLS_DETAIL_SELECT_COORDINATES_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "nacre/cbls/detail/rebound_keys.h"
#include "nacre/cbls/detail/select_keys.h"
#include "nacre/cbls/detail/select_ref.h"
#include "nacre/cbls/detail/select_tables.h"
#include "nacre/cbls/input_slot.h"
#include "nacre/cbls/select.h"
#include "nacre/cbls/subscription_manager.h"
#include "nacre/cbls/trigger_list.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/util/exception.h"
#include "nacre/util/strong_id.h"
#include "nacre/util/traits.h"

namespace nacre::cbls::detail {
inline constexpr std::uint64_t kNoCoordinate = std::numeric_limits<std::uint64_t>::max();

template <class TableP>
struct TableCoordinateTraits {
    static constexpr bool kDecomposable = false;
    static constexpr bool kConstant = false;
};
template <IndexedExpr E>
struct TableCoordinateTraits<ExprTable<E>> {
    static constexpr bool kDecomposable = true;
    static constexpr bool kConstant = true;
};
template <nacre::util::StrongIdType Key, class V, class... BoundPs>
struct TableCoordinateTraits<StridedTable<Key, V, BoundPs...>> {
    static constexpr bool kDecomposable = true;
    static constexpr bool kConstant = !StridedTable<Key, V, BoundPs...>::kAnyVariableBound;
};
template <nacre::util::StrongIdType Key>
struct TableCoordinateTraits<KeyTable<Key>> {
    static constexpr bool kDecomposable = true;
    static constexpr bool kConstant = true;
};

template <class T>
struct IsStridedTable : std::false_type {};
template <nacre::util::StrongIdType Key, class V, class... BoundPs>
struct IsStridedTable<StridedTable<Key, V, BoundPs...>> : std::true_type {};

template <class KeyP>
struct KeyCoordinateTraits {
    static constexpr bool kDecomposable = false;
    static constexpr bool kConstant = false;
};
template <nacre::util::StrongIdType BlockKey, KeyContainer C>
struct KeyCoordinateTraits<BlockKeys<BlockKey, C>> {
    static constexpr bool kDecomposable = true;
    static constexpr bool kConstant = true;
};
template <nacre::util::StrongIdType BlockKey, nacre::util::StrongIdType K, bool kOrdered>
struct KeyCoordinateTraits<ConstBlockKeys<BlockKey, K, kOrdered>> {
    static constexpr bool kDecomposable = true;
    static constexpr bool kConstant = true;
};
template <class Inner>
    requires(Inner::kShape == SelectShape::Indexed && IsStridedTable<typename Inner::table_type>::value)
struct KeyCoordinateTraits<SelectedKeys<Inner>> {
    static constexpr bool kDecomposable = true;
    static constexpr bool kConstant = false;
};

template <class S>
concept CoordinateDecomposable = SelectionArray<S> && TableCoordinateTraits<typename S::table_type>::kDecomposable &&
                                 KeyCoordinateTraits<typename S::keys_type>::kDecomposable;

struct CellLayout {
    std::size_t position_count = 0;
    std::size_t row_size = 0;
    std::uint64_t table_extent = 0;
    std::uint64_t key_extent = 0;
    std::uint64_t combo_count = 0;
    std::vector<std::uint64_t> table_strides;
    std::vector<std::uint64_t> table_of_position;
    std::vector<std::uint64_t> table_row_of_dense;
    std::vector<std::uint64_t> key_of_position;
    std::vector<std::uint64_t> key_container_of_dense;
    std::vector<std::uint64_t> combo_of_position;
    std::vector<std::uint64_t> combo_row;
    std::vector<std::uint64_t> combo_key;
};

inline void RenumberByFirstAppearance(const std::vector<std::uint64_t>& raw,
                                      std::vector<std::uint64_t>& dense_of_position,
                                      std::vector<std::uint64_t>& original_of_dense) {
    std::unordered_map<std::uint64_t, std::uint64_t> dense;
    dense_of_position.assign(raw.size(), kNoCoordinate);
    original_of_dense.clear();
    for (std::size_t t = 0; t < raw.size(); ++t) {
        if (raw[t] == kNoCoordinate) continue;
        const auto [it, inserted] = dense.try_emplace(raw[t], original_of_dense.size());
        if (inserted) original_of_dense.push_back(raw[t]);
        dense_of_position[t] = it->second;
    }
}

template <class BoundP, class BlockKey>
auto ConstBoundKeyOf(const BoundP& bound, const BlockKey t) {
    if constexpr (BoundP::kShape == SelectShape::Indexed) {
        return bound.ConstKeyAt(t);
    } else {
        return bound.key;
    }
}

template <nacre::util::StrongIdType Key, class V, class... BoundPs, class BlockKey>
std::uint64_t ConstRowOf(const StridedTable<Key, V, BoundPs...>& table, const BlockKey t) {
    std::uint64_t offset = 0;
    bool none = false;
    [&]<std::size_t... I>(std::index_sequence<I...>) {
        const auto accumulate = [&](const std::size_t axis, const auto& key) {
            if (none) return;
            if constexpr (nacre::util::IsOptionalV<std::remove_cvref_t<decltype(key)>>) {
                if (!key) {
                    none = true;
                    return;
                }
                nacre::util::CheckInvalid(*key, table.layout.bound_extents[axis]);
                offset += key->ToIndex() * table.layout.bound_strides[axis];
            } else {
                nacre::util::CheckInvalid(key, table.layout.bound_extents[axis]);
                offset += key.ToIndex() * table.layout.bound_strides[axis];
            }
        };
        static_cast<void>(accumulate);
        (accumulate(I, ConstBoundKeyOf(std::get<I>(table.bound_keys), t)), ...);
    }(std::index_sequence_for<BoundPs...>{});
    if (none) return kNoCoordinate;
    return RowOfOffset(*table.values, offset, table.layout.free.extent);
}
template <nacre::util::StrongIdType Key, class BlockKey>
std::uint64_t ConstRowOf(const KeyTable<Key>&, BlockKey) noexcept {
    return 0;
}
template <IndexedExpr E, class BlockKey>
std::uint64_t ConstRowOf(const ExprTable<E>&, BlockKey) noexcept {
    return 0;
}

template <nacre::util::StrongIdType Key, class V, class... BoundPs>
std::size_t RowSizeOf(const StridedTable<Key, V, BoundPs...>& table) {
    return table.layout.free.extent;
}
template <nacre::util::StrongIdType Key>
std::size_t RowSizeOf(const KeyTable<Key>&) noexcept {
    return 0;
}
template <IndexedExpr E>
std::size_t RowSizeOf(const ExprTable<E>& table) {
    return ArraySize(table.expr);
}

template <nacre::util::StrongIdType Key, class V, class... BoundPs>
std::vector<std::uint64_t> RowStridesOf(const StridedTable<Key, V, BoundPs...>& table) {
    std::vector<std::uint64_t> strides;
    for (const std::size_t stride : table.layout.bound_strides) {
        strides.push_back(RowOfOffset(*table.values, stride, table.layout.free.extent));
    }
    return strides;
}

template <nacre::util::StrongIdType Key, class V, class... BoundPs>
std::uint64_t RowCountOf(const StridedTable<Key, V, BoundPs...>& table) {
    std::uint64_t count = 1;
    for (const std::size_t extent : table.layout.bound_extents) count *= extent;
    return count;
}

template <nacre::util::StrongIdType BlockKey, KeyContainer C>
std::vector<std::uint64_t> ConstContainersOf(const BlockKeys<BlockKey, C>& keys) {
    std::vector<std::uint64_t> raw(keys.vars.size());
    std::unordered_map<std::size_t, std::uint64_t> first;
    for (const BlockKey t : keys.vars.GetKeys()) {
        raw[t.ToIndex()] = first.try_emplace(keys.vars[t].GetVarId().ToIndex(), t.ToIndex()).first->second;
    }
    return raw;
}
template <nacre::util::StrongIdType BlockKey, nacre::util::StrongIdType K, bool kOrdered>
std::vector<std::uint64_t> ConstContainersOf(const ConstBlockKeys<BlockKey, K, kOrdered>& keys) {
    std::vector<std::uint64_t> raw(keys.blocks.size());
    std::map<std::vector<K>, std::uint64_t> first;
    for (const BlockKey t : keys.blocks.GetKeys()) {
        raw[t.ToIndex()] = first.try_emplace(keys.blocks[t], t.ToIndex()).first->second;
    }
    return raw;
}

template <class Inner>
std::uint64_t ContainerCountOf(const SelectedKeys<Inner>& keys) {
    return keys.inner.table.values->size();
}

template <CoordinateDecomposable S>
CellLayout MakeCellLayout(const S& selection) {
    using TableTraits = TableCoordinateTraits<typename S::table_type>;
    using KeyTraits = KeyCoordinateTraits<typename S::keys_type>;
    using BlockKey = typename S::keys_type::block_key_type;
    CellLayout layout;
    layout.position_count = selection.keys.Count();
    layout.row_size = RowSizeOf(selection.table);
    if constexpr (TableTraits::kConstant) {
        std::vector<std::uint64_t> raw(layout.position_count);
        for (std::size_t t = 0; t < raw.size(); ++t) raw[t] = ConstRowOf(selection.table, BlockKey::FromIndex(t));
        RenumberByFirstAppearance(raw, layout.table_of_position, layout.table_row_of_dense);
        layout.table_extent = layout.table_row_of_dense.size();
    } else {
        layout.table_extent = RowCountOf(selection.table);
        layout.table_strides = RowStridesOf(selection.table);
    }
    if constexpr (KeyTraits::kConstant) {
        RenumberByFirstAppearance(ConstContainersOf(selection.keys), layout.key_of_position,
                                  layout.key_container_of_dense);
        layout.key_extent = layout.key_container_of_dense.size();
    } else {
        layout.key_extent = ContainerCountOf(selection.keys);
    }
    if constexpr (TableTraits::kConstant && KeyTraits::kConstant) {
        std::vector<std::uint64_t> raw(layout.position_count, kNoCoordinate);
        for (std::size_t t = 0; t < raw.size(); ++t) {
            const std::uint64_t row = layout.table_of_position[t];
            const std::uint64_t key = layout.key_of_position[t];
            if (row != kNoCoordinate && key != kNoCoordinate) raw[t] = row * layout.key_extent + key;
        }
        std::vector<std::uint64_t> pairs;
        RenumberByFirstAppearance(raw, layout.combo_of_position, pairs);
        layout.combo_count = pairs.size();
        for (std::uint64_t& combo : layout.combo_of_position) {
            if (combo == kNoCoordinate) combo = layout.combo_count;
        }
        for (const std::uint64_t pair : pairs) {
            layout.combo_row.push_back(layout.table_row_of_dense[pair / layout.key_extent]);
            layout.combo_key.push_back(layout.key_container_of_dense[pair % layout.key_extent]);
        }
    } else {
        layout.combo_count = layout.table_extent * layout.key_extent;
    }
    return layout;
}

template <nacre::util::StrongIdType BlockKey>
struct ConstCoordinate {
    const std::vector<std::uint64_t>* of_position;
    const std::vector<std::uint64_t>* original_of_dense;

    template <bool kPrev>
    std::uint64_t At(const BlockKey t) const noexcept {
        return (*of_position)[t.ToIndex()];
    }
    std::uint64_t OriginalOf(const std::uint64_t value) const noexcept { return (*original_of_dense)[value]; }
    static void CollectChanged(std::vector<BlockKey>&) noexcept {}
    static bool AnyScalarChanged() noexcept { return false; }
};

template <nacre::util::StrongIdType BlockKey, class... Views>
struct FoldedCoordinate {
    static constexpr std::size_t kAxisCount = sizeof...(Views);

    std::array<std::uint64_t, kAxisCount> strides;
    std::array<std::size_t, kAxisCount> extents;
    std::tuple<Views...> views;

    template <bool kPrev>
    std::uint64_t At(const BlockKey t) const {
        return AtImpl<kPrev>(t, std::index_sequence_for<Views...>{});
    }
    static std::uint64_t OriginalOf(const std::uint64_t value) noexcept { return value; }
    void CollectChanged(std::vector<BlockKey>& out) const {
        std::apply([&](const auto&... view) { (CollectChangedOf(view, out), ...); }, views);
    }
    bool AnyScalarChanged() const {
        return std::apply([](const auto&... view) { return (view.AnyScalarChanged() || ...); }, views);
    }

   private:
    template <bool kPrev, std::size_t... I>
    std::uint64_t AtImpl(const BlockKey t, std::index_sequence<I...>) const {
        std::uint64_t value = 0;
        bool none = false;
        (Accumulate<I>(value, none, kPrev ? std::get<I>(views).EvalPrev(t) : std::get<I>(views).EvalCur(t)), ...);
        return none ? kNoCoordinate : value;
    }
    template <std::size_t I, class KeyT>
    void Accumulate(std::uint64_t& value, bool& none, const KeyT& key) const {
        if constexpr (nacre::util::IsOptionalV<KeyT>) {
            if (!key) {
                none = true;
                return;
            }
            Accumulate<I>(value, none, *key);
        } else {
            if constexpr (nacre::kIsDebug) nacre::util::CheckInvalid(key, extents[I]);
            value += key.ToIndex() * strides[I];
        }
    }
    template <class View>
    static void CollectChangedOf(const View& view, std::vector<BlockKey>& out) {
        if constexpr (View::kIsIndexed) {
            view.ForEachChanged([&](const BlockKey k) { out.push_back(k); });
        }
    }
};

template <class BoundRef>
auto CoordinateViewOf(const BoundRef& bound, VarAccessor& va, Subscriber& sub, const PropagationMode mode,
                      const TriggerList& triggers) {
    if constexpr (BoundRef::kShape == SelectShape::Indexed) {
        if constexpr (BoundRef::Layout::kHasRewiringLeaf) {
            return bound.MakeView(va, sub, mode, triggers);
        } else {
            return bound.MakeView(std::as_const(va), triggers);
        }
    } else {
        using KeyT = std::remove_cvref_t<decltype(BoundKeyCur(va, bound))>;
        return ScalarBoundView<KeyT>{BoundKeyCur(va, bound), BoundKeyPrev(va, bound)};
    }
}

template <class BoundRef, class Fn>
void ForEachCoordinateSlot(const BoundRef& bound, Fn& fn) {
    if constexpr (BoundRef::kShape == SelectShape::Indexed) {
        bound.ForEachRetainedSlot(fn);
    } else {
        bound.ForEachOwnSlot(fn);
    }
}

template <class TableRef>
concept StridedTableRef = requires(const TableRef& ref) {
    ref.bound_keys;
    ref.layout;
    ref.values;
};

template <nacre::util::StrongIdType BlockKey, StridedTableRef TableRef, class... ExtraViews>
auto FoldBoundKeys(const TableRef& table, const std::vector<std::uint64_t>* row_strides, VarAccessor& va,
                   Subscriber& sub, const PropagationMode mode, const TriggerList& triggers, ExtraViews... extra) {
    constexpr std::size_t kBound = std::tuple_size_v<decltype(table.bound_keys)>;
    constexpr std::size_t kAxes = kBound + sizeof...(ExtraViews);
    std::array<std::uint64_t, kAxes> strides{};
    std::array<std::size_t, kAxes> extents{};
    for (std::size_t i = 0; i < kBound; ++i) {
        strides[i] = row_strides ? (*row_strides)[i] : table.layout.bound_strides[i];
        extents[i] = table.layout.bound_extents[i];
    }
    if constexpr (sizeof...(ExtraViews) > 0) {
        for (std::size_t i = 0; i < kBound; ++i) strides[i] *= table.layout.free.extent;
        strides[kBound] = 1;
        extents[kBound] = table.layout.free.extent;
    }
    return std::apply(
        [&](const auto&... bound) {
            return FoldedCoordinate<BlockKey, decltype(CoordinateViewOf(bound, va, sub, mode, triggers))...,
                                    ExtraViews...>{
                strides, extents, {CoordinateViewOf(bound, va, sub, mode, triggers)..., std::move(extra)...}};
        },
        table.bound_keys);
}

template <nacre::util::StrongIdType Key, class Value, bool kOptionalBound>
struct FlatRows {
    using RowLookup = StridedLookup<Key, Value, kOptionalBound>;
    static constexpr bool kElemEdges = kIsVarCellV<Value>;

    const RowCells<Value>* values;
    std::size_t row_size;

    RowLookup ForRow(const std::uint64_t r) const {
        const auto cursor = RowCursorAt(*values, static_cast<std::size_t>(r), row_size);
        return {cursor, cursor};
    }
    VarId ElemVar(const std::uint64_t r, const std::size_t e) const
        requires kElemEdges
    {
        return values->At(static_cast<std::size_t>(r), e).GetVarId();
    }
};

template <nacre::util::StrongIdType Key, class Value>
struct SingleRow {
    using RowLookup = detail::RowLookup<Key, Value>;
    static constexpr bool kElemEdges = kIsVarCellV<Value>;

    const nacre::util::IdVector<Key, Value>* row;

    RowLookup ForRow(std::uint64_t) const noexcept { return {row}; }
    VarId ElemVar(std::uint64_t, const std::size_t e) const
        requires kElemEdges
    {
        return (*row)[Key::FromIndex(e)].GetVarId();
    }
};

template <nacre::util::StrongIdType Key>
struct KeyRows {
    using RowLookup = KeyLookup<Key>;
    static constexpr bool kElemEdges = false;

    static RowLookup ForRow(std::uint64_t) noexcept { return {}; }
};

template <IndexedExpr E, class TableRef, class Views>
struct ExprRows {
    using RowLookup = IndexedExprLookup<E, Views>;
    using Key = IndexKeyOfT<E>;
    static constexpr bool kElemEdges = RowLookup::kElemChannelCount > 0;
    static constexpr bool kElemVarsVary = IndexedLayout<E>::kHasRewiringLeaf;

    const TableRef* table;
    Views views;

    RowLookup ForRow(std::uint64_t) const { return {&table->expr, views}; }
    template <bool kPrev, class Fn>
    void ForEachElemVar(std::uint64_t, const std::size_t e, Fn& fn) const {
        IndexedLayout<E>::template ForEachElemVar<kPrev>(views, Key::FromIndex(e), fn);
    }
    bool AnyScalarChanged(const VarAccessor& va) const { return table->AnyScalarChanged(va); }
    bool AnyRewiringScalarChanged(const VarAccessor& va) const { return table->AnyRewiringScalarChanged(va); }
};

template <class Cells>
decltype(auto) CellOfCoordinate(const Cells& cells, const std::uint64_t g) {
    return cells[Cells::key_type::FromIndex(static_cast<std::size_t>(g))];
}
template <class Cell>
const Cell& CellOfCoordinate(const RowCells<Cell>& cells, const std::uint64_t g) {
    const std::size_t width = cells.Width();
    return cells.At(static_cast<std::size_t>(g) / width, static_cast<std::size_t>(g) % width);
}

template <KeyContainer C, class Refs>
struct VarContainers {
    using Key = typename C::value_type;
    using KeysView = ContainerKeysView<C>;
    static constexpr bool kContainerEdges = true;

    const Refs* containers;
    const VarAccessor* va;
    std::uint32_t channel;

    KeysView KeysOf(const std::uint64_t g) const { return {&va->GetValue(Ref(g))}; }
    VarId ContainerVar(const std::uint64_t g) const { return Ref(g).GetVarId(); }

   private:
    VarReadRef<C> Ref(const std::uint64_t g) const { return ReadRefOf(CellOfCoordinate(*containers, g)); }
};

template <KeyContainer C, class Index>
struct ConstContainers {
    using Key = typename C::value_type;
    using KeysView = ContainerKeysView<C>;
    static constexpr bool kContainerEdges = false;

    const nacre::util::IdVector<Index, C>* containers;

    KeysView KeysOf(const std::uint64_t g) const {
        return {&(*containers)[Index::FromIndex(static_cast<std::size_t>(g))]};
    }
};

template <class BlocksView>
struct ConstKeyLists {
    using Key = typename BlocksView::Key;
    using KeysView = typename BlocksView::BlockView;
    static constexpr bool kContainerEdges = false;

    BlocksView blocks;

    KeysView KeysOf(const std::uint64_t g) const {
        return blocks.Block(BlocksView::block_key_type::FromIndex(static_cast<std::size_t>(g)));
    }
};

template <nacre::util::StrongIdType BlockKey, class TableCoord, class KeyCoord>
struct PairCombos {
    TableCoord table;
    KeyCoord keys;
    std::uint64_t key_extent;
    std::uint64_t combo_count;

    template <bool kPrev>
    std::uint64_t At(const BlockKey t) const {
        const std::uint64_t row = table.template At<kPrev>(t);
        if (row == kNoCoordinate) return combo_count;
        const std::uint64_t key = keys.template At<kPrev>(t);
        if (key == kNoCoordinate) return combo_count;
        return row * key_extent + key;
    }
    std::uint64_t RowOf(const std::uint64_t combo) const {
        return table.OriginalOf(key_extent == 1 ? combo : combo / key_extent);
    }
    std::uint64_t ContainerOf(const std::uint64_t combo) const {
        if (combo < key_extent) return keys.OriginalOf(combo);
        return keys.OriginalOf(key_extent == 1 ? 0 : combo % key_extent);
    }
    void CollectChanged(std::vector<BlockKey>& out) const {
        table.CollectChanged(out);
        keys.CollectChanged(out);
    }
    bool AnyScalarChanged() const { return table.AnyScalarChanged() || keys.AnyScalarChanged(); }
};

template <nacre::util::StrongIdType BlockKey>
struct FixedCombos {
    const CellLayout* layout;

    template <bool kPrev>
    std::uint64_t At(const BlockKey t) const noexcept {
        return layout->combo_of_position[t.ToIndex()];
    }
    std::uint64_t RowOf(const std::uint64_t combo) const noexcept { return layout->combo_row[combo]; }
    std::uint64_t ContainerOf(const std::uint64_t combo) const noexcept { return layout->combo_key[combo]; }
    static void CollectChanged(std::vector<BlockKey>&) noexcept {}
    static bool AnyScalarChanged() noexcept { return false; }
};

template <class Rows, class Containers, class Combos>
struct CoordinateParts {
    Rows rows;
    Containers containers;
    Combos combos;
};

template <class Policy, class... BoundKeyRefs>
auto RowsOf(const StridedRef<Policy, BoundKeyRefs...>& table) {
    using Key = typename Policy::key_type;
    using Value = typename Policy::cell_type;
    if constexpr (sizeof...(BoundKeyRefs) == 0) {
        return SingleRow<Key, Value>{table.values.get()};
    } else {
        return FlatRows<Key, Value, Policy::kOptionalBound>{table.values.get(), table.layout.free.extent};
    }
}
template <class Policy, class... BoundKeyRefs>
auto RowsOf(const StridedIndexedRef<Policy, BoundKeyRefs...>& table) {
    return FlatRows<typename Policy::key_type, typename Policy::cell_type, Policy::kOptionalBound>{
        table.values.get(), table.layout.free.extent};
}
template <nacre::util::StrongIdType Key>
KeyRows<Key> RowsOf(const KeyTableRef<Key>&) noexcept {
    return {};
}
template <IndexedExpr E, class LeafRefs>
auto RowsOf(const ExprTableRef<E, LeafRefs>& table, const VarAccessor& va, const TriggerList& triggers) {
    auto views = IndexedLayout<E>::BindLeaves(table.refs, va, triggers, table.channel_base);
    return ExprRows<E, ExprTableRef<E, LeafRefs>, decltype(views)>{&table, std::move(views)};
}

template <class TableRef>
auto BindRows(const TableRef& table, const VarAccessor& va, const TriggerList& triggers) {
    if constexpr (requires { RowsOf(table, va, triggers); }) {
        return RowsOf(table, va, triggers);
    } else {
        return RowsOf(table);
    }
}

template <class TableRef, class Fn>
void ForEachTableCoordinateSlot(const TableRef& table, Fn& fn) {
    if constexpr (StridedTableRef<TableRef>) {
        std::apply([&](const auto&... bound) { (ForEachCoordinateSlot(bound, fn), ...); }, table.bound_keys);
    }
}

template <nacre::util::StrongIdType BlockKey, KeyContainer C>
auto ContainersOf(const BlockKeysRef<BlockKey, C>& keys, const VarAccessor& va, const TriggerList&) {
    return VarContainers<C, std::remove_cvref_t<decltype(keys.refs)>>{&keys.refs, &va, keys.channel};
}
template <nacre::util::StrongIdType BlockKey, nacre::util::StrongIdType K, bool kOrdered>
auto ContainersOf(const ConstBlockKeysRef<BlockKey, K, kOrdered>& keys, const VarAccessor& va,
                  const TriggerList& triggers) {
    auto view = keys.MakeView(va, triggers);
    return ConstKeyLists<decltype(view)>{view};
}
template <class InnerRef, KeyContainer C, class BlockKey>
auto ContainersOf(const SelectedKeysRef<InnerRef, C, SelectShape::Blocks, BlockKey>& keys, const VarAccessor& va,
                  const TriggerList&) {
    const auto& table = keys.inner.table;
    using Values = std::remove_cvref_t<decltype(*table.values)>;
    using Index = typename Values::key_type;
    if constexpr (kIsVarCellV<typename Values::value_type>) {
        return VarContainers<C, Values>{table.values.get(), &va, keys.inner.channel_base};
    } else {
        return ConstContainers<C, Index>{table.values.get()};
    }
}

template <class KeyRef, class Fn>
void ForEachKeyCoordinateSlot(const KeyRef& keys, Fn& fn) {
    if constexpr (requires { keys.inner.keys; }) {
        ForEachTableCoordinateSlot(keys.inner.table, fn);
        keys.inner.keys.ForEachRetainedSlot(fn);
    }
}

template <CoordinateDecomposable S, class Ref>
auto BindCoordinateParts(const Ref& ref, const CellLayout& layout, VarAccessor& va, Subscriber& sub,
                         const PropagationMode mode, const TriggerList& triggers) {
    using BlockKey = typename S::keys_type::block_key_type;
    auto rows = BindRows(ref.table, va, triggers);
    auto containers = ContainersOf(ref.keys, va, triggers);
    if constexpr (TableCoordinateTraits<typename S::table_type>::kConstant &&
                  KeyCoordinateTraits<typename S::keys_type>::kConstant) {
        return CoordinateParts<decltype(rows), decltype(containers), FixedCombos<BlockKey>>{
            std::move(rows), std::move(containers), FixedCombos<BlockKey>{&layout}};
    } else {
        auto table = [&] {
            if constexpr (TableCoordinateTraits<typename S::table_type>::kConstant) {
                return ConstCoordinate<BlockKey>{&layout.table_of_position, &layout.table_row_of_dense};
            } else {
                return FoldBoundKeys<BlockKey>(ref.table, &layout.table_strides, va, sub, mode, triggers);
            }
        }();
        auto keys = [&] {
            if constexpr (KeyCoordinateTraits<typename S::keys_type>::kConstant) {
                return ConstCoordinate<BlockKey>{&layout.key_of_position, &layout.key_container_of_dense};
            } else {
                const auto& inner = ref.keys.inner;
                return FoldBoundKeys<BlockKey>(inner.table, nullptr, va, sub, mode, triggers,
                                               CoordinateViewOf(inner.keys, va, sub, mode, triggers));
            }
        }();
        using Combos = PairCombos<BlockKey, decltype(table), decltype(keys)>;
        return CoordinateParts<decltype(rows), decltype(containers), Combos>{
            std::move(rows), std::move(containers),
            Combos{std::move(table), std::move(keys), layout.key_extent, layout.combo_count}};
    }
}

template <class TableRef, class Fn>
void ForEachRowScalarSlot(const TableRef&, Fn&) noexcept {}
template <IndexedExpr E, class LeafRefs, class Fn>
void ForEachRowScalarSlot(const ExprTableRef<E, LeafRefs>& table, Fn& fn) {
    auto subscribe = [&](const VarId id) { fn(id, kNoInputSlot); };
    table.ForEachStaticVar(subscribe);
}

template <class Ref, class Fn>
void ForEachCoordinateLeafSlot(const Ref& ref, Fn& fn) {
    ForEachTableCoordinateSlot(ref.table, fn);
    ForEachKeyCoordinateSlot(ref.keys, fn);
}
}  // namespace nacre::cbls::detail

#endif  // NACRE_CBLS_DETAIL_SELECT_COORDINATES_H
