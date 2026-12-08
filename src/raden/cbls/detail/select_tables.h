#ifndef RADEN_CBLS_DETAIL_SELECT_TABLES_H
#define RADEN_CBLS_DETAIL_SELECT_TABLES_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "raden/cbls/cell_ref_array.h"
#include "raden/cbls/detail/constant_pool.h"
#include "raden/cbls/detail/indexed_expr_binding.h"
#include "raden/cbls/detail/invariant_key.h"
#include "raden/cbls/detail/select_shape.h"
#include "raden/cbls/input_slot.h"
#include "raden/cbls/model.h"
#include "raden/cbls/trigger_list.h"
#include "raden/cbls/var.h"
#include "raden/cbls/var_accessor.h"
#include "raden/cbls/var_expr.h"
#include "raden/cbls/var_ref.h"
#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/id_vector.h"
#include "raden/util/strong_id.h"
#include "raden/util/traits.h"

namespace raden::cbls::detail {
template <class Value>
using ConstValueT = std::conditional_t<std::is_same_v<Value, bool>, bool, const Value&>;

template <class Cell>
inline constexpr bool kIsVarCellV = false;
template <class C>
inline constexpr bool kIsVarCellV<Var<C>> = true;

template <class Cell>
struct CellValue {
    using type = Cell;
};
template <class C>
struct CellValue<Var<C>> {
    using type = C;
};
template <class Cell>
using CellValueT = typename CellValue<Cell>::type;

template <raden::util::StrongIdType Key, class Value>
struct RowLookup {
    static constexpr bool kIsVar = kIsVarCellV<Value>;
    using value_type = CellValueT<Value>;
    using ReadT = std::conditional_t<kIsVar, const value_type&, ConstValueT<Value>>;
    static constexpr std::uint32_t kElemChannelCount = kIsVar ? 1 : 0;
    static constexpr bool kBlockRowsVary = false;
    static constexpr bool kPositional = false;
    static constexpr bool kHasPositionVars = false;
    static constexpr bool kSwitchesRows = false;

    const raden::util::IdVector<Key, Value>* row;

    auto operator()(const Key key) const {
        if constexpr (kIsVar) {
            return ReadRefOf((*row)[key]);
        } else if constexpr (std::is_same_v<Value, bool>) {
            return ConstValue<bool>{(*row)[key]};
        } else {
            return ConstRef<Value>{&(*row)[key]};
        }
    }
    ReadT Cur(const VarAccessor& va, const Key key) const {
        if constexpr (kIsVar) {
            return va.GetValue(ReadRefOf((*row)[key]));
        } else {
            return (*row)[key];
        }
    }
    ReadT Prev(const VarAccessor& va, const Key key) const {
        if constexpr (kIsVar) {
            return va.GetPrevValue(ReadRefOf((*row)[key]));
        } else {
            return (*row)[key];
        }
    }
    ReadT WrittenPrev(const VarAccessor& va, const Key key) const
        requires kIsVar
    {
        return Prev(va, key);
    }
    ReadT WrittenCur(const VarAccessor& va, const Key key) const
        requires kIsVar
    {
        return Cur(va, key);
    }
    static bool AnyScalarChanged(const VarAccessor&) { return false; }
    template <bool kPrev, class Position, class Fn>
    void ForEachElemVar(Position, const Key e, Fn& fn) const {
        if constexpr (kIsVar) fn((*row)[e].GetVarId(), std::uint32_t{0});
    }
    template <class BlockKey>
    RowLookup ForBlock(BlockKey) const {
        return *this;
    }
};

struct FreeAxis {
    std::size_t extent;

    template <class Index = FlatIndex>
    Index At(const std::size_t offset, const std::size_t f) const noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) raden::util::CheckInvalid(f, extent);
        return Index(offset + f);
    }
};

template <std::size_t M>
struct StrideLayout {
    std::array<std::size_t, M> bound_strides;
    std::array<std::size_t, M> bound_extents;
    FreeAxis free;

    template <std::size_t I, bool kAnyBoundOptional, class BoundKeyT>
    void Accumulate(std::size_t& offset, const BoundKeyT& b) const noexcept(!raden::kIsDebug) {
        if constexpr (raden::util::IsOptionalV<BoundKeyT>) {
            if (!b) {
                offset = kNoOffset;
                return;
            }
            Accumulate<I, kAnyBoundOptional>(offset, *b);
        } else {
            if constexpr (kAnyBoundOptional) {
                if (offset == kNoOffset) return;
            }
            if constexpr (raden::kIsDebug) raden::util::CheckInvalid(b, bound_extents[I]);
            offset += b.ToIndex() * bound_strides[I];
        }
    }
    void AppendIdentity(IdentityRecord& record) const {
        for (std::size_t i = 0; i < M; ++i) {
            record.AddValue(bound_strides[i]);
            record.AddValue(bound_extents[i]);
        }
        record.AddValue(free.extent);
    }
};

template <class Value>
struct FlatCursor {
    const Value* base = nullptr;

    bool IsNone() const noexcept { return base == nullptr; }
    ConstValueT<Value> operator[](const std::size_t f) const noexcept { return base[f]; }
    ConstRef<Value> RefAt(const std::size_t f) const noexcept { return {base + f}; }
    bool operator==(const FlatCursor&) const noexcept = default;
};
template <>
struct FlatCursor<bool> {
    const std::vector<bool>* bits = nullptr;
    std::size_t offset = kNoOffset;

    bool IsNone() const noexcept { return offset == kNoOffset; }
    bool operator[](const std::size_t f) const { return (*bits)[offset + f]; }
    ConstValue<bool> RefAt(const std::size_t f) const { return {(*this)[f]}; }
    bool operator==(const FlatCursor& other) const noexcept = default;
};

template <class Value>
FlatCursor<Value> CursorOf(const RowStart<Value>& start) noexcept {
    if constexpr (std::is_same_v<Value, bool>) {
        return {start.bits, start.offset};
    } else {
        return {start.base};
    }
}

template <class Index, class Cell, class Fn>
void ForEachCell(const raden::util::IdVector<Index, Cell>& cells, Fn&& fn) {
    for (const Cell& cell : cells) fn(cell);
}
template <class Cell, class Fn>
void ForEachCell(const RowCells<Cell>& cells, Fn&& fn) {
    cells.ForEach(fn);
}

template <class Value>
FlatCursor<Value> CursorAt(const RowCells<Value>& cells, const std::size_t row) noexcept(!raden::kIsDebug) {
    if (row == kNoOffset) return {};
    return CursorOf(cells.StartAt(row));
}
template <class Value>
ConstValueT<Value> CellAt(const RowCells<Value>& cells, const FreeAxis&, const std::size_t row,
                          const std::size_t f) noexcept(!raden::kIsDebug) {
    return cells.At(row, f);
}

template <class Value>
FlatCursor<Value> RowCursorAt(const RowCells<Value>& cells, const std::size_t row,
                              std::size_t) noexcept(!raden::kIsDebug) {
    if (row == kNoOffset) return {};
    return CursorOf(cells.StartAt(row));
}
template <class Index, class Value>
std::size_t RowOfOffset(const raden::util::IdVector<Index, Value>&, const std::size_t offset,
                        const std::size_t width) noexcept {
    return width == 0 ? 0 : offset / width;
}
template <class Value>
std::size_t RowOfOffset(const RowCells<Value>&, const std::size_t row, std::size_t) noexcept {
    return row;
}

template <std::size_t M>
std::array<std::size_t, M> RowMajorStrides(const std::array<std::size_t, M>& extents) noexcept {
    std::array<std::size_t, M> strides{};
    std::size_t stride = 1;
    for (std::size_t a = M; a > 0; --a) {
        strides[a - 1] = stride;
        stride *= extents[a - 1];
    }
    if (stride == 0) strides.fill(0);
    return strides;
}

template <class C>
struct OptionalVarRef {
    using value_type = std::optional<raden::util::UnwrapOptionalT<C>>;

    std::optional<VarReadRef<C>> ref;

    value_type Read(const VarAccessor& va) const { return ref ? value_type(va.GetValue(*ref)) : value_type(); }
};

template <raden::util::StrongIdType Key, class Value, bool kOptionalBound>
struct StridedLookup {
    static constexpr bool kIsVar = kIsVarCellV<Value>;
    using Cell = CellValueT<Value>;
    using value_type = std::conditional_t<kOptionalBound, std::optional<raden::util::UnwrapOptionalT<Cell>>, Cell>;
    using ReadT =
        std::conditional_t<kOptionalBound, value_type, std::conditional_t<kIsVar, const Cell&, ConstValueT<Value>>>;
    static constexpr std::uint32_t kElemChannelCount = kIsVar ? 1 : 0;
    static constexpr bool kBlockRowsVary = false;
    static constexpr bool kPositional = false;
    static constexpr bool kHasPositionVars = false;
    static constexpr bool kSwitchesRows = true;

    FlatCursor<Value> cur;
    FlatCursor<Value> prev;

    auto operator()(const Key key) const { return RefAt(cur, key); }
    auto PrevRef(const Key key) const { return RefAt(prev, key); }
    ReadT Cur(const VarAccessor& va, const Key key) const { return Read<kAtCurrent>(va, cur, key); }
    ReadT Prev(const VarAccessor& va, const Key key) const { return Read<kAtTrialStart>(va, prev, key); }
    ReadT WrittenPrev(const VarAccessor& va, const Key key) const
        requires kIsVar
    {
        return Prev(va, key);
    }
    ReadT WrittenCur(const VarAccessor& va, const Key key) const
        requires kIsVar
    {
        return Cur(va, key);
    }
    bool RowsSwitched() const noexcept { return !(cur == prev); }
    bool AnyScalarChanged(const VarAccessor&) const noexcept { return RowsSwitched(); }
    template <bool kPrev, class Position, class Fn>
    void ForEachElemVar(Position, const Key e, Fn& fn) const {
        if constexpr (kIsVar) {
            const FlatCursor<Value>& at = kPrev ? prev : cur;
            if constexpr (kOptionalBound) {
                if (at.IsNone()) return;
            }
            fn(at[e.ToIndex()].GetVarId(), std::uint32_t{0});
        }
    }
    template <class BlockKey>
    StridedLookup ForBlock(BlockKey) const {
        return *this;
    }

   private:
    auto RefAt(const FlatCursor<Value>& at, const Key key) const {
        if constexpr (kIsVar && kOptionalBound) {
            return OptionalVarRef<Cell>{at.IsNone() ? std::nullopt : std::optional(ReadRefOf(at[key.ToIndex()]))};
        } else if constexpr (kIsVar) {
            return ReadRefOf(at[key.ToIndex()]);
        } else if constexpr (kOptionalBound) {
            return ConstValue<value_type>{at.IsNone() ? value_type() : value_type(at[key.ToIndex()])};
        } else {
            return at.RefAt(key.ToIndex());
        }
    }
    template <bool kPrev>
    ReadT Read(const VarAccessor& va, const FlatCursor<Value>& at, const Key key) const {
        if constexpr (kOptionalBound) {
            if (at.IsNone()) return value_type();
        }
        if constexpr (kIsVar) {
            const VarReadRef<Cell> ref = ReadRefOf(at[key.ToIndex()]);
            const Cell& value = kPrev ? va.GetPrevValue(ref) : va.GetValue(ref);
            if constexpr (kOptionalBound) {
                return value_type(value);
            } else {
                return value;
            }
        } else if constexpr (kOptionalBound) {
            return value_type(at[key.ToIndex()]);
        } else {
            return at[key.ToIndex()];
        }
    }
};

template <class KeyT>
struct ScalarBoundView {
    static constexpr bool kIsIndexed = false;
    static constexpr std::uint32_t kChannelCount = 0;

    KeyT cur;
    KeyT prev;

    template <class IndexKey>
    const KeyT& EvalCur(IndexKey) const noexcept {
        return cur;
    }
    template <class IndexKey>
    const KeyT& EvalPrev(IndexKey) const noexcept {
        return prev;
    }
    bool AnyScalarChanged() const noexcept { return cur != prev; }
};

template <class KeyRef>
struct DeclaredPositions {
    const KeyRef& keys;

    template <class Fn>
    void ForEachDeclaredSlot(std::size_t, Fn& fn) const {
        keys.ForEachDeclaredPosition(fn);
    }
};

template <class... Views>
struct FirstIndexedViewOf;
template <class View, class... Rest>
struct FirstIndexedViewOf<View, Rest...> {
    using IndexKey = typename std::conditional_t<View::kIsIndexed, View, FirstIndexedViewOf<Rest...>>::IndexKey;
};

template <class View>
constexpr bool BoundViewHasPositionVars() {
    if constexpr (View::kIsIndexed) {
        return View::Layout::kHasVariableInput;
    } else {
        return false;
    }
}

template <raden::util::StrongIdType Key, class Value, bool kOptionalBound, class... BoundViews>
struct StridedIndexedLookup {
    static constexpr std::size_t kBoundCount = sizeof...(BoundViews);
    static constexpr bool kIsVar = kIsVarCellV<Value>;
    using Cell = CellValueT<Value>;
    using value_type = std::conditional_t<kOptionalBound, std::optional<raden::util::UnwrapOptionalT<Cell>>, Cell>;
    using ReadT =
        std::conditional_t<kOptionalBound, value_type, std::conditional_t<kIsVar, const Cell&, ConstValueT<Value>>>;
    static constexpr std::uint32_t kElemChannelCount = kIsVar ? 1 : 0;
    static constexpr bool kBlockRowsVary = true;
    static constexpr bool kPositional = true;
    static constexpr bool kSwitchesRows = false;

    const RowCells<Value>* values;
    StrideLayout<kBoundCount> layout;
    std::tuple<BoundViews...> bound_keys;

    using IndexKeyT = typename FirstIndexedViewOf<BoundViews...>::IndexKey;
    static constexpr bool kHasPositionVars = (BoundViewHasPositionVars<BoundViews>() || ...);
    static constexpr std::array<std::uint32_t, kBoundCount + 1> kChannelPrefix = [] {
        std::array<std::uint32_t, kBoundCount + 1> prefix{};
        constexpr std::array<std::uint32_t, kBoundCount> counts{BoundViews::kChannelCount...};
        for (std::size_t i = 0; i < kBoundCount; ++i) prefix[i + 1] = prefix[i] + counts[i];
        return prefix;
    }();

    template <class IndexKey>
    ReadT Cur(const VarAccessor& va, const IndexKey k, const Key key) const {
        return Read<kAtCurrent>(va, OffsetAt<kAtCurrent>(k), key);
    }
    template <class IndexKey>
    ReadT Prev(const VarAccessor& va, const IndexKey k, const Key key) const {
        return Read<kAtTrialStart>(va, OffsetAt<kAtTrialStart>(k), key);
    }
    bool AnyScalarChanged(const VarAccessor&) const {
        return std::apply([](const auto&... view) { return (view.AnyScalarChanged() || ...); }, bound_keys);
    }
    template <bool kPrev, class IndexKey>
    std::size_t OffsetAt(const IndexKey k) const {
        return OffsetAtImpl<kPrev>(k, std::make_index_sequence<kBoundCount>{});
    }
    std::vector<IndexKeyT> ChangedPositions() const {
        std::vector<IndexKeyT> out;
        std::apply([&](const auto&... view) { (CollectChangedPositions(view, out), ...); }, bound_keys);
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return out;
    }
    template <class View>
    static void CollectChangedPositions(const View& view, std::vector<IndexKeyT>& out) {
        if constexpr (View::kIsIndexed) {
            view.ForEachChanged([&](const IndexKeyT k) { out.push_back(k); });
        }
    }
    template <class BlockKey>
    auto ForBlock(const BlockKey k) const {
        const std::size_t cur = OffsetAt<kAtCurrent>(k);
        const std::size_t prev = OffsetAt<kAtTrialStart>(k);
        return StridedLookup<Key, Value, kOptionalBound>{CursorAt(*values, cur), CursorAt(*values, prev)};
    }
    template <bool kPrev, class IndexKey, class Fn>
    void ForEachElemVar(const IndexKey k, const Key e, Fn& fn) const {
        if constexpr (kIsVar) {
            const std::size_t offset = OffsetAt<kPrev>(k);
            if constexpr (kOptionalBound) {
                if (offset == kNoOffset) return;
            }
            fn(CellAt(*values, layout.free, offset, e.ToIndex()).GetVarId(), std::uint32_t{0});
        }
    }
    template <bool kPrev, class IndexKey, class Fn>
    void ForEachPositionVar(const IndexKey k, Fn& fn) const {
        ForEachPositionVarImpl<kPrev>(k, fn, std::make_index_sequence<kBoundCount>{});
    }

   private:
    template <bool kPrev, class IndexKey, class Fn, std::size_t... I>
    void ForEachPositionVarImpl(const IndexKey k, Fn& fn, std::index_sequence<I...>) const {
        (PositionVarAt<kPrev, I>(k, fn), ...);
    }
    template <bool kPrev, std::size_t I, class IndexKey, class Fn>
    void PositionVarAt(const IndexKey k, Fn& fn) const {
        using View = std::tuple_element_t<I, std::tuple<BoundViews...>>;
        if constexpr (BoundViewHasPositionVars<View>()) {
            auto shifted = [&](const VarId id, const std::uint32_t offset) {
                fn(id, kElemChannelCount + kChannelPrefix[I] + offset);
            };
            std::get<I>(bound_keys).template ForEachElemVar<kPrev>(k, shifted);
        }
    }
    template <bool kPrev, class IndexKey, std::size_t... I>
    std::size_t OffsetAtImpl(const IndexKey k, std::index_sequence<I...>) const {
        std::size_t offset = 0;
        if constexpr (kPrev) {
            (layout.template Accumulate<I, kOptionalBound>(offset, std::get<I>(bound_keys).EvalPrev(k)), ...);
        } else {
            (layout.template Accumulate<I, kOptionalBound>(offset, std::get<I>(bound_keys).EvalCur(k)), ...);
        }
        return offset;
    }
    template <bool kPrev>
    ReadT Read(const VarAccessor& va, const std::size_t offset, const Key key) const {
        if constexpr (kOptionalBound) {
            if (offset == kNoOffset) return value_type();
        }
        const auto& cell = CellAt(*values, layout.free, offset, key.ToIndex());
        if constexpr (kIsVar) {
            const Cell& value = kPrev ? va.GetPrevValue(ReadRefOf(cell)) : va.GetValue(ReadRefOf(cell));
            if constexpr (kOptionalBound) {
                return value_type(value);
            } else {
                return value;
            }
        } else if constexpr (kOptionalBound) {
            return value_type(cell);
        } else {
            return cell;
        }
    }
};

template <IndexedExpr E, class Views>
struct IndexedEntryRef {
    using Layout = IndexedLayout<E>;
    using Key = typename Layout::Key;

    const E* expr;
    const Views* views;
    Key key;

    typename Layout::T Read(const VarAccessor& va) const { return Layout::EvalCur(*expr, va, *views, key); }
};

template <IndexedExpr E, class Views>
struct IndexedExprLookup {
    using Layout = IndexedLayout<E>;
    using value_type = typename Layout::T;
    static constexpr std::uint32_t kElemChannelCount = Layout::kChannelCount;
    static constexpr bool kBlockRowsVary = false;
    static constexpr bool kPositional = false;
    static constexpr bool kHasPositionVars = false;
    static constexpr bool kSwitchesRows = false;

    const E* expr;
    Views refs;

    IndexedEntryRef<E, Views> operator()(const IndexKeyOfT<E> key) const noexcept { return {expr, &refs, key}; }
    value_type Cur(const VarAccessor& va, const IndexKeyOfT<E> key) const {
        return Layout::EvalCur(*expr, va, refs, key);
    }
    value_type Prev(const VarAccessor& va, const IndexKeyOfT<E> key) const {
        return Layout::EvalPrev(*expr, va, refs, key);
    }
    value_type WrittenPrev(const VarAccessor& va, const IndexKeyOfT<E> key) const {
        if constexpr (kElemChannelCount == 1) {
            return Layout::template Eval<kWrittenLeaf>(*expr, va, refs, key);
        } else {
            return Prev(va, key);
        }
    }
    value_type WrittenCur(const VarAccessor& va, const IndexKeyOfT<E> key) const {
        if constexpr (kElemChannelCount == 1) {
            return Layout::template Eval<kWrittenLeaf + 1>(*expr, va, refs, key);
        } else {
            return Cur(va, key);
        }
    }
    bool AnyScalarChanged(const VarAccessor& va) const { return IndexedLayout<E>::AnyScalarChanged(va, refs); }
    template <bool kPrev, class Position, class Fn>
    void ForEachElemVar(Position, const IndexKeyOfT<E> e, Fn& fn) const {
        Layout::template ForEachElemVar<kPrev>(refs, e, fn);
    }
    template <class BlockKey>
    IndexedExprLookup ForBlock(BlockKey) const {
        return *this;
    }

   private:
    static constexpr std::size_t kWrittenLeaf = Layout::FirstChanneled();
};

template <class BoundKeyRef>
decltype(auto) BoundKeyCur(const VarAccessor& va, const BoundKeyRef& bound) {
    if constexpr (!BoundKeyRef::kIsVariable) {
        return (bound.key);
    } else if constexpr (requires { bound.ref; }) {
        return va.GetValue(bound.ref);
    } else {
        return bound.MakeView(va).Current();
    }
}
template <class BoundKeyRef>
decltype(auto) BoundKeyPrev(const VarAccessor& va, const BoundKeyRef& bound) {
    if constexpr (!BoundKeyRef::kIsVariable) {
        return (bound.key);
    } else if constexpr (requires { bound.ref; }) {
        return va.GetPrevValue(bound.ref);
    } else {
        return bound.MakeView(va).Previous();
    }
}

template <class BoundKeyRef>
void CollectBoundScalarVars(const BoundKeyRef& bound, std::vector<VarId>& out) {
    if constexpr (BoundKeyRef::kShape == SelectShape::Indexed) {
        bound.CollectScalarVars(out);
    } else if constexpr (BoundKeyRef::kIsVariable) {
        auto collect = [&out](const VarId id, const auto) { out.push_back(id); };
        bound.ForEachOwnSlot(collect);
    }
}

template <class Fn>
void ForEachDistinctVar(std::vector<VarId> ids, Fn& fn) {
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    for (const VarId id : ids) fn(id);
}

template <class Index, class Cell, class KeyRef, class Fn>
void ForEachDeclaredCell(const raden::util::IdVector<Index, Cell>& cells, const std::vector<std::size_t>& offsets,
                         const KeyRef& keys, const std::size_t extent, const std::uint32_t channel, Fn& fn) {
    auto declare = [&](const std::uint32_t slot, const auto f) {
        for (const std::size_t o : offsets) fn(cells[Index(o + f.ToIndex())].GetVarId(), InputSlot(channel, slot));
    };
    keys.ForEachDeclaredSlot(extent, declare);
}
template <class Cell, class KeyRef, class Fn>
void ForEachDeclaredCell(const RowCells<Cell>& cells, const std::vector<std::size_t>& rows, const KeyRef& keys,
                         const std::size_t extent, const std::uint32_t channel, Fn& fn) {
    auto declare = [&](const std::uint32_t slot, const auto f) {
        for (const std::size_t r : rows) fn(cells.At(r, f.ToIndex()).GetVarId(), InputSlot(channel, slot));
    };
    keys.ForEachDeclaredSlot(extent, declare);
}

template <class Policy, class... BoundKeyRefs>
struct StridedRef {
    using Key = typename Policy::key_type;
    using Value = typename Policy::cell_type;
    static constexpr bool kOptionalBound = Policy::kOptionalBound;
    static constexpr std::size_t kBoundCount = sizeof...(BoundKeyRefs);
    static constexpr bool kIsVar = Policy::kHasVarCells;
    using LookupT =
        std::conditional_t<kBoundCount == 0, RowLookup<Key, Value>, StridedLookup<Key, Value, kOptionalBound>>;
    using value_type = typename LookupT::value_type;

    std::shared_ptr<const typename Policy::values_type> values;
    StrideLayout<kBoundCount> layout;
    std::tuple<BoundKeyRefs...> bound_keys;
    std::vector<std::size_t> cell_offsets;

    std::size_t Size() const noexcept { return layout.free.extent; }
    LookupT Lookup(const VarAccessor& va, const TriggerList*) const {
        return LookupAt(Offset<false>(va, std::make_index_sequence<kBoundCount>{}),
                        Offset<true>(va, std::make_index_sequence<kBoundCount>{}));
    }
    template <class Fn>
    void ForEachStaticVar(Fn& fn) const
        requires kIsVar
    {
        std::vector<VarId> ids;
        CollectScalarVars(ids);
        ForEachDistinctVar(std::move(ids), fn);
    }
    void CollectScalarVars(std::vector<VarId>& out) const {
        std::apply([&](const auto&... bound) { (CollectBoundScalarVars(bound, out), ...); }, bound_keys);
    }
    bool AnyScalarChanged(const VarAccessor& va) const {
        return Offset<false>(va, std::make_index_sequence<kBoundCount>{}) !=
               Offset<true>(va, std::make_index_sequence<kBoundCount>{});
    }
    bool AnyRewiringScalarChanged(const VarAccessor& va) const {
        if constexpr (Policy::kHasRewiringLeaf) {
            return AnyScalarChanged(va);
        } else {
            return false;
        }
    }
    template <class KeyRef, class Fn>
    void ForEachDeclaredSlot(const KeyRef& keys, const std::uint32_t channel_base, Fn& fn) const {
        std::apply([&](const auto&... bound) { (bound.ForEachOwnSlot(fn), ...); }, bound_keys);
        if constexpr (kIsVar) ForEachDeclaredCell(*values, cell_offsets, keys, Size(), channel_base, fn);
    }

    auto Entry(const VarAccessor& va, const Key k) const {
        if constexpr (kIsVar) {
            const std::size_t offset = Offset<false>(va, std::make_index_sequence<kBoundCount>{});
            if constexpr (kOptionalBound) {
                return ConstValue<value_type>{
                    offset == kNoOffset ? value_type() : value_type(va.GetValue(ReadRefOf(CellAt(offset, k))))};
            } else {
                return ReadRefOf(CellAt(offset, k));
            }
        } else {
            const std::size_t offset = Offset<false>(va, std::make_index_sequence<kBoundCount>{});
            return LookupAt(offset, offset)(k);
        }
    }
    auto OptionalEntry(const VarAccessor& va, const std::optional<Key>& k) const {
        const std::size_t offset = Offset<false>(va, std::make_index_sequence<kBoundCount>{});
        if constexpr (kOptionalBound) {
            return ConstValue<value_type>{offset != kNoOffset && k ? value_type(ReadCell(va, offset, *k))
                                                                   : value_type()};
        } else if constexpr (kIsVar) {
            return OptionalEntryView<CellValueT<Value>>{k ? &va.GetValue(ReadRefOf(CellAt(offset, *k))) : nullptr};
        } else {
            return OptionalEntryView<Value>{k ? &CellAt(offset, *k) : nullptr};
        }
    }

   private:
    LookupT LookupAt(const std::size_t cur, const std::size_t prev) const {
        if constexpr (kBoundCount == 0) {
            return {values.get()};
        } else {
            return {CursorAt(*values, cur), CursorAt(*values, prev)};
        }
    }
    decltype(auto) CellAt(const std::size_t offset, const Key f) const {
        if constexpr (kBoundCount == 0) {
            return (*values)[layout.free.template At<Key>(offset, f.ToIndex())];
        } else {
            return detail::CellAt(*values, layout.free, offset, f.ToIndex());
        }
    }
    decltype(auto) ReadCell(const VarAccessor& va, const std::size_t offset, const Key f) const {
        if constexpr (kIsVar) {
            return va.GetValue(ReadRefOf(CellAt(offset, f)));
        } else {
            return CellAt(offset, f);
        }
    }
    template <bool kPrev, std::size_t... I>
    std::size_t Offset(const VarAccessor& va, std::index_sequence<I...>) const {
        std::size_t offset = 0;
        if constexpr (kPrev) {
            (layout.template Accumulate<I, kOptionalBound>(offset, BoundKeyPrev(va, std::get<I>(bound_keys))), ...);
        } else {
            (layout.template Accumulate<I, kOptionalBound>(offset, BoundKeyCur(va, std::get<I>(bound_keys))), ...);
        }
        return offset;
    }
};

template <class Policy, class... BoundKeyRefs>
struct StridedIndexedRef {
    using Key = typename Policy::key_type;
    using Value = typename Policy::cell_type;
    static constexpr bool kOptionalBound = Policy::kOptionalBound;
    static constexpr std::size_t kBoundCount = sizeof...(BoundKeyRefs);
    static constexpr bool kIsVar = Policy::kHasVarCells;

    std::shared_ptr<const typename Policy::values_type> values;
    StrideLayout<kBoundCount> layout;
    std::tuple<BoundKeyRefs...> bound_keys;

    std::size_t Size() const noexcept { return layout.free.extent; }
    auto Lookup(const VarAccessor& va, const TriggerList* triggers) const {
        const TriggerList& slots = triggers ? *triggers : NoTriggers();
        return std::apply(
            [&](const auto&... bound) {
                return StridedIndexedLookup<Key, Value, kOptionalBound, decltype(ViewOf(va, slots, bound))...>{
                    values.get(), layout, {ViewOf(va, slots, bound)...}};
            },
            bound_keys);
    }
    template <class Fn>
    void ForEachStaticVar(Fn& fn) const
        requires Policy::kHasTriggers
    {
        std::vector<VarId> ids;
        CollectScalarVars(ids);
        ForEachDistinctVar(std::move(ids), fn);
    }
    void CollectScalarVars(std::vector<VarId>& out) const {
        std::apply([&](const auto&... bound) { (CollectBoundScalarVars(bound, out), ...); }, bound_keys);
    }
    bool AnyScalarChanged(const VarAccessor& va) const {
        return std::apply([&](const auto&... bound) { return (BoundScalarChanged(va, bound) || ...); }, bound_keys);
    }
    bool AnyRewiringScalarChanged(const VarAccessor& va) const {
        if constexpr (kIsVar && Policy::kHasRewiringLeaf) {
            return AnyScalarChanged(va);
        } else if constexpr (Policy::kBoundRewiring) {
            return std::apply([&](const auto&... bound) { return (BoundRewiringScalarChanged(va, bound) || ...); },
                              bound_keys);
        } else {
            return false;
        }
    }
    template <class KeyRef, class Fn>
    void ForEachDeclaredSlot(const KeyRef& keys, const std::uint32_t channel_base, Fn& fn) const {
        const DeclaredPositions<KeyRef> positions{keys};
        auto declare = [&](const auto& bound) {
            if constexpr (std::remove_cvref_t<decltype(bound)>::kShape == SelectShape::Indexed) {
                bound.ForEachDeclaredSlot(positions, bound.channel_base, fn);
            } else {
                bound.ForEachOwnSlot(fn);
            }
        };
        std::apply([&](const auto&... bound) { (declare(bound), ...); }, bound_keys);
        if constexpr (kIsVar) {
            static_assert(!(BoundKeyRefs::kIsVariable || ...),
                          "変数表の静的な申告は束縛キーがすべて定数のとき (張り替えない選択) だけに使う。");
            auto declare_cell = [&](const std::uint32_t slot, const auto k, const Key f) {
                const std::size_t offset = ConstOffsetAt(k, std::make_index_sequence<kBoundCount>{});
                if constexpr (kOptionalBound) {
                    if (offset == kNoOffset) return;
                }
                fn(detail::CellAt(*values, layout.free, offset, f.ToIndex()).GetVarId(), InputSlot(channel_base, slot));
            };
            keys.ForEachDeclaredPositionKey(declare_cell);
        }
    }

   private:
    template <class IndexKey, std::size_t... I>
    std::size_t ConstOffsetAt(const IndexKey k, std::index_sequence<I...>) const {
        std::size_t offset = 0;
        (layout.template Accumulate<I, kOptionalBound>(offset, ConstBoundKeyAt(std::get<I>(bound_keys), k)), ...);
        return offset;
    }
    template <class BoundKeyRef, class IndexKey>
    static auto ConstBoundKeyAt(const BoundKeyRef& bound, const IndexKey k) {
        if constexpr (BoundKeyRef::kShape == SelectShape::Indexed) {
            return bound.ConstKeyAt(k);
        } else {
            return bound.key;
        }
    }
    template <class BoundKeyRef>
    static bool BoundRewiringScalarChanged(const VarAccessor& va, const BoundKeyRef& bound) {
        if constexpr (BoundKeyRef::kShape == SelectShape::Indexed) {
            return bound.AnyRewiringScalarChanged(va);
        } else {
            return false;
        }
    }
    template <class BoundKeyRef>
    static auto ViewOf(const VarAccessor& va, const TriggerList& triggers, const BoundKeyRef& bound) {
        if constexpr (BoundKeyRef::kShape == SelectShape::Indexed) {
            return bound.MakeView(va, triggers);
        } else {
            using KeyT = std::remove_cvref_t<decltype(BoundKeyCur(va, bound))>;
            return ScalarBoundView<KeyT>{BoundKeyCur(va, bound), BoundKeyPrev(va, bound)};
        }
    }
    template <class BoundKeyRef>
    static bool BoundScalarChanged(const VarAccessor& va, const BoundKeyRef& bound) {
        if constexpr (BoundKeyRef::kShape == SelectShape::Indexed) {
            return bound.AnyScalarChanged(va);
        } else {
            return BoundKeyCur(va, bound) != BoundKeyPrev(va, bound);
        }
    }
};

template <IndexedExpr E, class LeafRefs>
struct ExprTableRef {
    using Layout = IndexedLayout<E>;
    using Key = typename Layout::Key;

    E expr;
    LeafRefs refs;
    std::uint32_t channel_base;
    std::array<std::uint32_t, Layout::kLeaves> backs{};

    std::size_t Size() const { return Layout::Keys(expr, refs).size(); }
    auto Lookup(const VarAccessor& va, const TriggerList* triggers) const {
        auto views = Layout::BindLeaves(refs, va, *triggers, channel_base);
        return IndexedExprLookup<E, decltype(views)>{&expr, std::move(views)};
    }

    bool AnyScalarChanged(const VarAccessor& va) const { return Layout::AnyScalarChanged(va, refs); }
    bool AnyRewiringScalarChanged(const VarAccessor& va) const { return Layout::AnyRewiringScalarChanged(va, refs); }
    template <class Fn>
    void ForEachStaticVar(Fn& fn) const {
        std::vector<VarId> ids;
        CollectScalarVars(ids);
        ForEachDistinctVar(std::move(ids), fn);
    }
    void CollectScalarVars(std::vector<VarId>& out) const { Layout::CollectScalarVars(refs, out); }
    template <class KeyRef, class Fn>
    void ForEachDeclaredSlot(const KeyRef& keys, const std::uint32_t base, Fn& fn) const {
        Layout::ForEachDeclaredSlot(refs, keys, base, fn, backs);
    }
};

template <class KeyP, raden::util::StrongIdType Key, class T>
std::vector<Var<T>> PickArray(const KeyP& keys, const raden::util::IdVector<Key, Var<T>>& array) {
    std::vector<Var<T>> picked;
    auto pick = [&](const Key key) { picked.push_back(array.at(key)); };
    keys.ForEachConstKey(pick);
    return picked;
}

template <class KeyP, raden::util::StrongIdType Key, class T>
decltype(auto) StaticArrayInputs(const KeyP& keys, const raden::util::IdVector<Key, Var<T>>& array) {
    if constexpr (KeyP::kIsVariable) {
        return (array);
    } else {
        return PickArray(keys, array);
    }
}

template <class OuterKeyP, class NestedKeyP>
struct ComposedKeys {
    static constexpr bool kIsVariable = OuterKeyP::kIsVariable || NestedKeyP::kIsVariable;

    const OuterKeyP& outer;
    const NestedKeyP& nested;

    template <class Fn>
    void ForEachConstKey(Fn& fn) const
        requires(!kIsVariable)
    {
        auto compose = [&](const typename NestedKeyP::index_key_type e) {
            NestedKeyP::VisitKey(nested.ConstKeyAt(e), fn);
        };
        outer.ForEachConstKey(compose);
    }
    template <class Fn>
    void ForEachConstPositionKey(Fn& fn) const
        requires(!kIsVariable)
    {
        auto compose = [&](const typename NestedKeyP::index_key_type e) {
            NestedKeyP::VisitKey(nested.ConstKeyAt(e), [&](const auto key) { fn(e, key); });
        };
        outer.ForEachConstKey(compose);
    }
    const OuterKeyP& Positions() const noexcept { return outer; }
};

template <class KeyP, class E>
auto PickedLeafInputs(const KeyP& keys, const E& expr);

template <class KeyP, class Leaf>
auto PickedLeafInput(const KeyP& keys, const Leaf& leaf) {
    if constexpr (IsVarIdVector<Leaf>::value) {
        return std::make_tuple(StaticArrayInputs(keys, leaf));
    } else if constexpr (IndexedLeafDescriptor<Leaf>) {
        using Composed = ComposedKeys<KeyP, typename Leaf::keys_type>;
        auto table_inputs = std::apply([](const auto&... x) { return std::make_tuple(x...); },
                                       leaf.table.StaticInputs(Composed{keys, leaf.keys}));
        return std::tuple_cat(std::move(table_inputs), PickedLeafInputs(keys, leaf.keys.expr));
    } else {
        return std::make_tuple(leaf);
    }
}

template <class KeyP, class E>
auto PickedLeafInputs(const KeyP& keys, const E& expr) {
    return std::apply([&](const auto&... leaf) { return std::tuple_cat(PickedLeafInput(keys, leaf)...); },
                      CollectVars(expr));
}

template <class E>
void AppendLeafIdentities(IdentityRecord& record, const E& expr) {
    auto append = [&](const auto& leaf) {
        if constexpr (IndexedLeafDescriptor<std::remove_cvref_t<decltype(leaf)>>) {
            AppendInputIdentity(record, leaf);
        }
    };
    std::apply([&](const auto&... leaf) { (append(leaf), ...); }, CollectVars(expr));
}

template <class... X>
std::tuple<X...> InputTuple(X&&... x) {
    return std::tuple<X...>(std::forward<X>(x)...);
}

template <raden::util::StrongIdType Key>
inline constexpr bool kAxisHasKeySpace = true;
template <>
inline constexpr bool kAxisHasKeySpace<CellKey> = false;
template <>
inline constexpr bool kAxisHasKeySpace<FlatIndex> = false;

template <raden::util::StrongIdType Key, class V, class... BoundPs>
struct StridedTable {
    static constexpr std::size_t kBoundCount = sizeof...(BoundPs);
    using key_type = Key;
    using cell_type = V;
    static constexpr bool kHasVarCells = detail::kIsVarCellV<V>;
    using values_type = std::conditional_t<kBoundCount == 0, raden::util::IdVector<Key, V>, RowCells<V>>;
    static constexpr bool kOptionalBound = (BoundPs::kIsOptional || ...);
    using value_type =
        std::conditional_t<kOptionalBound, std::optional<raden::util::UnwrapOptionalT<detail::CellValueT<V>>>,
                           detail::CellValueT<V>>;
    static constexpr bool kIsConstant = !kHasVarCells && !(BoundPs::kIsVariable || ...);
    static constexpr bool kBoundRewiring = (BoundPs::kHasRewiringLeaf || ...);
    static constexpr bool kHasTriggers = kHasVarCells || kBoundRewiring;
    static constexpr bool kIndexedBound = ((BoundPs::kShape == SelectShape::Indexed) || ...);
    static constexpr bool kHasRewiringLeaf = (kHasVarCells && (BoundPs::kIsVariable || ...)) || kBoundRewiring;
    static constexpr bool kHasPositionVars = ((BoundPs::kShape == SelectShape::Indexed && BoundPs::kIsVariable) || ...);
    static constexpr bool kAnyVariableBound = (BoundPs::kIsVariable || ...);
    static constexpr bool kRewiringSlotsArePositions = kIndexedBound;
    static constexpr std::uint32_t kElemChannels = kHasVarCells ? 1 : 0;
    static constexpr std::uint32_t kChannelCount = kElemChannels + (BoundPs::kChannelCount + ... + 0);
    static constexpr std::array<std::uint32_t, kBoundCount + 1> kChannelPrefix = [] {
        std::array<std::uint32_t, kBoundCount + 1> prefix{};
        constexpr std::array<std::uint32_t, kBoundCount> counts{BoundPs::kChannelCount...};
        for (std::size_t i = 0; i < kBoundCount; ++i) prefix[i + 1] = prefix[i] + counts[i];
        return prefix;
    }();
    static constexpr std::array<bool, kChannelCount> RewiringKeyChannels() {
        std::array<bool, kChannelCount> mask{};
        if constexpr (kHasVarCells) {
            for (std::size_t c = kElemChannels; c < kChannelCount; ++c) mask[c] = true;
        } else {
            [&]<std::size_t... I>(std::index_sequence<I...>) {
                (MarkBoundRewiringChannels<I>(mask), ...);
            }(std::make_index_sequence<kBoundCount>{});
        }
        return mask;
    }

    std::shared_ptr<const values_type> values;
    detail::StrideLayout<kBoundCount> layout;
    Issuer issuer;
    ConstantId id = ConstantId::Undefined();
    std::tuple<BoundPs...> bound_keys;

    template <class KeyP>
    auto StaticInputs(const KeyP& keys) const {
        if constexpr (kHasVarCells && kBoundCount == 0) {
            return detail::InputTuple(detail::StaticArrayInputs(keys, *values));
        } else {
            auto bound_inputs = std::apply(
                [&](const auto&... bound) { return std::tuple_cat(BoundStaticInputs(keys, bound)...); }, bound_keys);
            if constexpr (kHasVarCells) {
                return std::tuple_cat(std::move(bound_inputs), std::make_tuple(CellInputs(keys)));
            } else {
                return bound_inputs;
            }
        }
    }
    void AppendIdentity(detail::IdentityRecord& record) const {
        RequireBound();
        if constexpr (kBoundCount > 0) {
            record.AddString("strided");
            std::apply([&](const auto&... bound) { (bound.AppendIdentity(record), ...); }, bound_keys);
            layout.AppendIdentity(record);
        }
        if constexpr (!kHasVarCells) {
            record.AddValue(id);
        }
    }
    void Intern(Model& model) {
        CheckTableIssuer(ConstCheck{model.GetModelId()});
        layout = ResolvedLayout(model);
        std::apply([&](auto&... bound) { (bound.Intern(model), ...); }, bound_keys);
        if constexpr (!kHasVarCells) {
            if (!id.IsUndefined()) return;
            if constexpr (kBoundCount == 0) {
                auto interned = model.InternConstant(std::move(values));
                values = std::move(interned.value);
                id = interned.id;
            } else {
                auto interned = model.InternConstant(values->Packed());
                if (interned.value != values->Packed()) {
                    values = std::make_shared<const values_type>(
                        values_type::OfPacked(interned.value, values->Width(), values->RowCount()));
                }
                id = interned.id;
            }
        }
    }
    void CheckConstants(const ConstCheck& check) const {
        CheckTableIssuer(check);
        std::apply([&](const auto&... bound) { (bound.CheckConstants(check), ...); }, bound_keys);
    }
    template <class Fn>
    void ForEachConstValue(Fn&& fn) const {
        if constexpr (!kHasVarCells && kBoundCount > 0) {
            values->ForEach(fn);
        } else if constexpr (!kHasVarCells) {
            for (const auto& value : *values) fn(value);
        }
    }
    template <class IndexKey>
    decltype(auto) ConstAt(const IndexKey k, const Key key) const
        requires kIsConstant
    {
        return At(layout, ConstBoundAt(k, std::make_index_sequence<kBoundCount>{}), key);
    }
    template <class ModelT, class IndexKey>
    decltype(auto) ReadAt(const ModelT& model, const IndexKey k, const Key key) const {
        const auto bound = ReadBoundAt(model, k, std::make_index_sequence<kBoundCount>{});
        const detail::StrideLayout<kBoundCount> resolved = ResolvedLayout(model);
        if constexpr (kHasVarCells) {
            const std::size_t offset = CheckedOffset(resolved, bound, key);
            if constexpr (kOptionalBound) {
                return offset == detail::kNoOffset ? value_type() : value_type(model.GetValue(CellAt(offset, key)));
            } else {
                return model.GetValue(CellAt(offset, key));
            }
        } else {
            return At(resolved, bound, key);
        }
    }
    template <class MakeRef>
    auto ToRef(const MakeRef& make_ref, const std::uint32_t channel_base) const {
        RequireBound();
        return BoundRefs(make_ref, channel_base, std::make_index_sequence<kBoundCount>{});
    }

   private:
    void CheckTableIssuer(const ConstCheck& check) const { check.Issued(issuer, "Select の表", IssuedKind::Array); }
    detail::StrideLayout<kBoundCount> ResolvedLayout(const Model& model) const {
        detail::StrideLayout<kBoundCount> resolved = layout;
        if constexpr (kBoundCount > 0) {
            [&]<std::size_t... I>(std::index_sequence<I...>) {
                (ResolveExtent<typename BoundPs::key_type>(model, resolved.bound_extents[I]), ...);
            }(std::index_sequence_for<BoundPs...>{});
            ResolveExtent<Key>(model, resolved.free.extent);
        }
        return resolved;
    }
    template <raden::util::StrongIdType AxisKey>
    static void ResolveExtent(const Model& model, std::size_t& extent) {
        if constexpr (kAxisHasKeySpace<AxisKey>) extent = model.GetKeySpace<AxisKey>().size();
    }
    template <std::size_t I>
    static constexpr void MarkBoundRewiringChannels(std::array<bool, kChannelCount>& mask) {
        constexpr auto bound = std::tuple_element_t<I, std::tuple<BoundPs...>>::RewiringKeyChannels();
        for (std::size_t c = 0; c < bound.size(); ++c) mask[kElemChannels + kChannelPrefix[I] + c] = bound[c];
    }
    template <class MakeRef, std::size_t... I>
    auto BoundRefs(const MakeRef& make_ref, const std::uint32_t channel_base, std::index_sequence<I...>) const {
        auto refs = std::tuple{
            std::get<I>(bound_keys)
                .ToRef(make_ref, channel_base + kElemChannels + kChannelPrefix[I], layout.bound_extents[I])...};
        if constexpr (kIndexedBound) {
            return detail::StridedIndexedRef<StridedTable, std::remove_cvref_t<decltype(std::get<I>(refs))>...>{
                values, layout, std::move(refs)};
        } else {
            std::vector<std::size_t> offsets;
            if constexpr (kHasVarCells) offsets = ReachableOffsets();
            return detail::StridedRef<StridedTable, std::remove_cvref_t<decltype(std::get<I>(refs))>...>{
                values, layout, std::move(refs), std::move(offsets)};
        }
    }
    template <class KeyP, class BoundP>
    static auto BoundStaticInputs(const KeyP&, const BoundP& bound) {
        return bound.StaticInputs();
    }
    template <class OuterKeyP, class NestedKeyP, class BoundP>
    static auto BoundStaticInputs(const detail::ComposedKeys<OuterKeyP, NestedKeyP>& keys, const BoundP& bound) {
        if constexpr (BoundP::kShape == SelectShape::Indexed) {
            return detail::PickedLeafInputs(keys.Positions(), bound.expr);
        } else {
            return bound.StaticInputs();
        }
    }
    template <class KeyP>
    std::vector<V> CellInputs(const KeyP& keys) const {
        std::vector<V> cells;
        if constexpr (kIndexedBound && !kAnyVariableBound && !KeyP::kIsVariable) {
            auto add = [&](const auto k, const Key f) {
                const std::size_t offset =
                    CheckedOffset(layout, ConstBoundAt(k, std::make_index_sequence<kBoundCount>{}), f);
                if constexpr (kOptionalBound) {
                    if (offset == detail::kNoOffset) return;
                }
                cells.push_back(CellAt(offset, f));
            };
            keys.ForEachConstPositionKey(add);
        } else {
            const std::vector<std::size_t> offsets = ReachableOffsets();
            auto add = [&](const Key f) {
                raden::util::CheckInvalid(f, layout.free.extent);
                for (const std::size_t o : offsets) cells.push_back(CellAt(o, f));
            };
            if constexpr (KeyP::kIsVariable) {
                for (std::size_t f = 0; f < layout.free.extent; ++f) add(Key::FromIndex(f));
            } else {
                keys.ForEachConstKey(add);
            }
        }
        return cells;
    }
    std::vector<std::size_t> ReachableOffsets() const {
        std::vector<std::size_t> offsets{0};
        ExtendOffsets(offsets, std::make_index_sequence<kBoundCount>{});
        std::sort(offsets.begin(), offsets.end());
        offsets.erase(std::unique(offsets.begin(), offsets.end()), offsets.end());
        return offsets;
    }
    template <std::size_t... I>
    void ExtendOffsets(std::vector<std::size_t>& offsets, std::index_sequence<I...>) const {
        (ExtendOffsetsAt<I>(offsets), ...);
    }
    template <std::size_t I>
    void ExtendOffsetsAt(std::vector<std::size_t>& offsets) const {
        using BoundP = std::tuple_element_t<I, std::tuple<BoundPs...>>;
        std::vector<std::size_t> indices;
        if constexpr (BoundP::kIsVariable) {
            for (std::size_t b = 0; b < layout.bound_extents[I]; ++b) indices.push_back(b);
        } else {
            auto add = [&](const auto b) { indices.push_back(b.ToIndex()); };
            std::get<I>(bound_keys).ForEachConstKey(add);
        }
        std::vector<std::size_t> extended;
        extended.reserve(offsets.size() * indices.size());
        for (const std::size_t o : offsets) {
            for (const std::size_t b : indices) extended.push_back(o + b * layout.bound_strides[I]);
        }
        offsets = std::move(extended);
    }
    template <class IndexKey, std::size_t... I>
    auto ConstBoundAt(const IndexKey k, std::index_sequence<I...>) const {
        return std::tuple{ConstBoundKey(std::get<I>(bound_keys), k)...};
    }
    template <class BoundP, class IndexKey>
    static auto ConstBoundKey(const BoundP& bound, const IndexKey k) {
        if constexpr (BoundP::kShape == SelectShape::Indexed) {
            return bound.ConstKeyAt(k);
        } else {
            return bound.key;
        }
    }
    template <class ModelT, class IndexKey, std::size_t... I>
    auto ReadBoundAt(const ModelT& model, const IndexKey k, std::index_sequence<I...>) const {
        return std::tuple{ReadBoundKey(model, std::get<I>(bound_keys), k)...};
    }
    template <class ModelT, class BoundP, class IndexKey>
    static auto ReadBoundKey(const ModelT& model, const BoundP& bound, const IndexKey k) {
        if constexpr (BoundP::kShape == SelectShape::Indexed) {
            return bound.ReadKeyAt(model, k);
        } else if constexpr (BoundP::kIsVariable) {
            return model.GetValue(bound.var);
        } else {
            return bound.key;
        }
    }
    decltype(auto) CellAt(const std::size_t offset, const Key f) const {
        if constexpr (kBoundCount == 0) {
            return (*values)[Key(offset + f.ToIndex())];
        } else {
            return values->At(offset, f.ToIndex());
        }
    }
    template <class BoundValues>
    static std::size_t CheckedOffset(const detail::StrideLayout<kBoundCount>& at, const BoundValues& bound,
                                     const Key key) {
        std::size_t offset = 0;
        AccumulateChecked(at, offset, bound, std::make_index_sequence<kBoundCount>{});
        raden::util::CheckInvalid(key, at.free.extent);
        return offset;
    }
    template <class BoundValues>
    std::conditional_t<kOptionalBound, value_type, detail::ConstValueT<V>> At(
        const detail::StrideLayout<kBoundCount>& at, const BoundValues& bound, const Key key) const {
        const std::size_t offset = CheckedOffset(at, bound, key);
        if constexpr (kOptionalBound) {
            if (offset == detail::kNoOffset) return value_type();
            return value_type(CellAt(offset, key));
        } else {
            return CellAt(offset, key);
        }
    }
    template <class BoundValues, std::size_t... I>
    static void AccumulateChecked(const detail::StrideLayout<kBoundCount>& at, std::size_t& offset,
                                  const BoundValues& bound, std::index_sequence<I...>) {
        (AccumulateCheckedAt<I>(at, offset, std::get<I>(bound)), ...);
    }
    template <std::size_t I, class BoundKeyT>
    static void AccumulateCheckedAt(const detail::StrideLayout<kBoundCount>& at, std::size_t& offset,
                                    const BoundKeyT& b) {
        if constexpr (raden::util::IsOptionalV<BoundKeyT>) {
            if (b) raden::util::CheckInvalid(*b, at.bound_extents[I]);
        } else {
            raden::util::CheckInvalid(b, at.bound_extents[I]);
        }
        at.template Accumulate<I, kOptionalBound>(offset, b);
    }
    void RequireBound() const {
        if constexpr (!kHasVarCells) {
            if (id.IsUndefined()) [[unlikely]] {
                throw raden::util::Exception("定数表の Select が登録前に束縛されていません。");
            }
        }
    }
};

template <class TableP, class BoundKeys>
TableP PackedStridedTable(FlatValues<typename TableP::cell_type> flat, StrideLayout<TableP::kBoundCount> layout,
                          const Issuer issuer, BoundKeys bound_keys) {
    using V = typename TableP::cell_type;
    if constexpr (TableP::kBoundCount == 0) {
        typename TableP::values_type values;
        values.reserve(flat.size());
        for (auto&& value : flat) values.push_back(std::move(value));
        return TableP{std::make_shared<const typename TableP::values_type>(std::move(values)), layout, issuer,
                      ConstantId::Undefined(), std::move(bound_keys)};
    } else {
        std::size_t row_count = 1;
        for (const std::size_t extent : layout.bound_extents) row_count *= extent;
        layout.bound_strides = RowMajorStrides(layout.bound_extents);
        auto cells = RowCells<V>::OfPacked(std::make_shared<const FlatValues<V>>(std::move(flat)), layout.free.extent,
                                           row_count);
        return TableP{std::make_shared<const RowCells<V>>(std::move(cells)), layout, issuer, ConstantId::Undefined(),
                      std::move(bound_keys)};
    }
}

template <IndexedExpr E>
struct ExprTable {
    using key_type = IndexKeyOfT<E>;
    using value_type = typename E::value_type;
    static constexpr bool kIsConstant = false;
    static constexpr bool kHasVarCells = true;
    static constexpr bool kHasTriggers = true;
    static constexpr std::uint32_t kChannelCount = detail::IndexedLayout<E>::kChannelCount;
    static constexpr bool kHasRewiringLeaf = detail::IndexedLayout<E>::kHasRewiringLeaf;
    static constexpr bool kHasPositionVars = false;
    static constexpr bool kRewiringSlotsArePositions = false;
    static constexpr auto RewiringKeyChannels() { return detail::IndexedLayout<E>::RewiringKeyChannels(); }

    E expr;
    std::string shape;

    template <class KeyP>
    auto StaticInputs(const KeyP& keys) const {
        return detail::PickedLeafInputs(keys, expr);
    }
    void AppendIdentity(detail::IdentityRecord& record) const {
        RequireBound();
        detail::AppendLeafIdentities(record, expr);
        record.AddString(shape);
    }
    void Intern(Model& model) {
        if (!shape.empty()) return;
        detail::InternConstants(model, expr);
        detail::ExprToString(expr, shape, detail::IndexedShapeResolver{model});
    }
    void CheckConstants(const ConstCheck& check) const { check.Expr(expr); }
    template <class Fn>
    void ForEachConstValue(Fn&&) const {}
    template <class MakeRef>
    auto ToRef(const MakeRef& make_ref, const std::uint32_t channel_base) const {
        RequireBound();
        using Layout = detail::IndexedLayout<E>;
        auto refs = Layout::MakeRefs(expr, make_ref, channel_base);
        return detail::ExprTableRef<E, decltype(refs)>{expr, std::move(refs), channel_base,
                                                       Layout::ChannelBacks(detail::CollectVars(expr))};
    }

   private:
    void RequireBound() const {
        if (shape.empty()) [[unlikely]] {
            throw raden::util::Exception("添字付きの式の Select が登録前に束縛されていません。");
        }
    }
};

template <raden::util::StrongIdType Key>
struct KeyLookup {
    using value_type = Key;
    static constexpr std::uint32_t kElemChannelCount = 0;
    static constexpr bool kBlockRowsVary = false;
    static constexpr bool kPositional = false;
    static constexpr bool kHasPositionVars = false;
    static constexpr bool kSwitchesRows = false;

    ConstValue<Key> operator()(const Key key) const noexcept { return {key}; }
    Key Cur(const VarAccessor&, const Key key) const noexcept { return key; }
    Key Prev(const VarAccessor&, const Key key) const noexcept { return key; }
    static bool AnyScalarChanged(const VarAccessor&) noexcept { return false; }
    template <bool kPrev, class Position, class Fn>
    void ForEachElemVar(Position, const Key, Fn&) const noexcept {}
    template <class BlockKey>
    KeyLookup ForBlock(BlockKey) const noexcept {
        return *this;
    }
};

template <raden::util::StrongIdType Key>
struct KeyTableRef {
    std::size_t bound;

    std::size_t Size() const noexcept { return bound; }
    KeyLookup<Key> Lookup(const VarAccessor&, const TriggerList*) const noexcept { return {}; }
    void CollectScalarVars(std::vector<VarId>&) const noexcept {}
    static bool AnyScalarChanged(const VarAccessor&) noexcept { return false; }
    static bool AnyRewiringScalarChanged(const VarAccessor&) noexcept { return false; }
    template <class KeyRef, class Fn>
    void ForEachDeclaredSlot(const KeyRef&, std::uint32_t, Fn&) const noexcept {}
};

template <raden::util::StrongIdType Key>
struct KeyTable {
    using key_type = Key;
    using value_type = Key;
    static constexpr bool kIsConstant = true;
    static constexpr bool kHasVarCells = false;
    static constexpr bool kHasTriggers = false;
    static constexpr std::uint32_t kChannelCount = 0;
    static constexpr bool kHasRewiringLeaf = false;
    static constexpr bool kHasPositionVars = false;
    static constexpr bool kRewiringSlotsArePositions = false;
    static constexpr std::array<bool, kChannelCount> RewiringKeyChannels() { return {}; }

    std::size_t bound = 0;

    template <class KeyP>
    std::tuple<> StaticInputs(const KeyP&) const {
        return {};
    }
    void AppendIdentity(detail::IdentityRecord& record) const { record.AddString("keys"); }
    void Intern(Model& model) { bound = model.GetKeySpace<Key>().size(); }
    void CheckConstants(const ConstCheck&) const noexcept {}
    template <class Fn>
    void ForEachConstValue(Fn&&) const noexcept {}
    template <class IndexKey>
    Key ConstAt(IndexKey, const Key key) const noexcept {
        return key;
    }
    template <class ModelT, class IndexKey>
    Key ReadAt(const ModelT&, IndexKey, const Key key) const noexcept {
        return key;
    }
    template <class MakeRef>
    KeyTableRef<Key> ToRef(const MakeRef&, std::uint32_t) const noexcept {
        return {bound};
    }
};
}  // namespace raden::cbls::detail

#endif  // RADEN_CBLS_DETAIL_SELECT_TABLES_H
