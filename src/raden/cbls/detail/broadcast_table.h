#ifndef RADEN_CBLS_DETAIL_BROADCAST_TABLE_H
#define RADEN_CBLS_DETAIL_BROADCAST_TABLE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <tuple>
#include <vector>

#include "raden/cbls/detail/invariant_key.h"
#include "raden/cbls/detail/select_coordinates.h"
#include "raden/cbls/input_slot.h"
#include "raden/cbls/model.h"
#include "raden/cbls/var.h"
#include "raden/cbls/var_accessor.h"
#include "raden/cbls/var_ref.h"
#include "raden/util/strong_id.h"

namespace raden::cbls::detail {

template <raden::util::StrongIdType Key, class U>
struct BroadcastLookup {
    using value_type = U;
    static constexpr std::uint32_t kElemChannelCount = 0;
    static constexpr bool kBlockRowsVary = false;
    static constexpr bool kPositional = false;
    static constexpr bool kHasPositionVars = false;
    static constexpr bool kSwitchesRows = false;

    VarReadRef<U> ref;

    VarReadRef<U> operator()(Key) const noexcept { return ref; }
    const U& Cur(const VarAccessor& va, Key) const { return va.GetValue(ref); }
    const U& Prev(const VarAccessor& va, Key) const { return va.GetPrevValue(ref); }
    bool AnyScalarChanged(const VarAccessor& va) const { return va.IsChanged(ref); }
    template <bool kPrev, class Position, class Fn>
    void ForEachElemVar(Position, Key, Fn&) const noexcept {}
    template <class BlockKey>
    BroadcastLookup ForBlock(BlockKey) const noexcept {
        return *this;
    }
};

template <raden::util::StrongIdType Key, class U>
struct BroadcastRef {
    using LookupT = BroadcastLookup<Key, U>;

    VarReadRef<U> ref;
    std::size_t key_count;

    std::size_t Size() const noexcept { return key_count; }
    LookupT Lookup(const VarAccessor&, const TriggerList*) const noexcept { return {ref}; }
    void CollectScalarVars(std::vector<VarId>& out) const { out.push_back(ref.GetVarId()); }
    bool AnyScalarChanged(const VarAccessor& va) const { return va.IsChanged(ref); }
    static bool AnyRewiringScalarChanged(const VarAccessor&) noexcept { return false; }
    template <class Fn>
    void ForEachStaticVar(Fn& fn) const {
        fn(ref.GetVarId());
    }
    template <class KeyRef, class Fn>
    void ForEachDeclaredSlot(const KeyRef&, std::uint32_t, Fn& fn) const {
        fn(ref.GetVarId(), kNoInputSlot);
    }
};

template <raden::util::StrongIdType Key, class U>
    requires VarAccessorHasIsChanged<U>
struct BroadcastTable {
    using key_type = Key;
    using value_type = U;
    static constexpr bool kIsConstant = false;
    static constexpr bool kHasVarCells = false;
    static constexpr bool kHasTriggers = false;
    static constexpr std::uint32_t kChannelCount = 0;
    static constexpr bool kHasRewiringLeaf = false;
    static constexpr bool kHasPositionVars = false;
    static constexpr bool kRewiringSlotsArePositions = false;
    static constexpr std::array<bool, kChannelCount> RewiringKeyChannels() { return {}; }

    Var<U> var;
    std::size_t key_count;

    template <class KeyP>
    std::tuple<Var<U>> StaticInputs(const KeyP&) const {
        return {var};
    }
    void AppendIdentity(IdentityRecord& record) const { record.AddString("broadcast"); }
    void Intern(Model&) const noexcept {}
    void CheckConstants(const ConstCheck&) const noexcept {}
    template <class Fn>
    void ForEachConstValue(Fn&&) const noexcept {}
    template <class MakeRef>
    BroadcastRef<Key, U> ToRef(const MakeRef& make_ref, std::uint32_t) const {
        return {make_ref(var), key_count};
    }
};

template <class T>
struct IsBroadcastTable : std::false_type {};
template <raden::util::StrongIdType Key, class U>
struct IsBroadcastTable<BroadcastTable<Key, U>> : std::true_type {};

template <raden::util::StrongIdType Key, class U>
struct TableCoordinateTraits<BroadcastTable<Key, U>> {
    static constexpr bool kDecomposable = true;
    static constexpr bool kConstant = true;
};

template <raden::util::StrongIdType Key, class U, class BlockKey>
std::uint64_t ConstRowOf(const BroadcastTable<Key, U>&, BlockKey) noexcept {
    return 0;
}
template <raden::util::StrongIdType Key, class U>
std::size_t RowSizeOf(const BroadcastTable<Key, U>& table) noexcept {
    return table.key_count;
}

template <raden::util::StrongIdType Key, class U>
struct BroadcastRows {
    using RowLookup = BroadcastLookup<Key, U>;
    static constexpr bool kElemEdges = false;

    VarReadRef<U> ref;

    RowLookup ForRow(std::uint64_t) const noexcept { return {ref}; }
    bool AnyScalarChanged(const VarAccessor& va) const { return va.IsChanged(ref); }
};

template <raden::util::StrongIdType Key, class U>
BroadcastRows<Key, U> RowsOf(const BroadcastRef<Key, U>& table) noexcept {
    return {table.ref};
}

template <raden::util::StrongIdType Key, class U, class Fn>
void ForEachRowScalarSlot(const BroadcastRef<Key, U>& table, Fn& fn) {
    fn(table.ref.GetVarId(), kNoInputSlot);
}

}  // namespace raden::cbls::detail

#endif  // RADEN_CBLS_DETAIL_BROADCAST_TABLE_H
