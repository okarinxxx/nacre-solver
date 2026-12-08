#ifndef RADEN_CBLS_DETAIL_TABLE_BUNDLE_H
#define RADEN_CBLS_DETAIL_TABLE_BUNDLE_H

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "raden/cbls/detail/broadcast_table.h"
#include "raden/cbls/detail/select_coordinates.h"
#include "raden/cbls/detail/select_tables.h"
#include "raden/cbls/input_slot.h"
#include "raden/cbls/select.h"
#include "raden/cbls/trigger_list.h"
#include "raden/cbls/var_accessor.h"
#include "raden/util/exception.h"
#include "raden/util/strong_id.h"

namespace raden::cbls::detail {
template <class TableP>
concept BundlePart = IsStridedTable<TableP>::value || IsBroadcastTable<TableP>::value || requires {
    typename TableP::key_type;
    requires IndexedExpr<decltype(std::declval<TableP>().expr)>;
};

template <std::size_t I, std::uint32_t... Counts>
constexpr std::uint32_t PrefixChannelOffset() {
    constexpr std::array<std::uint32_t, sizeof...(Counts)> counts{Counts...};
    std::uint32_t offset = 0;
    for (std::size_t j = 0; j < I; ++j) offset += counts[j];
    return offset;
}

template <class TableP>
std::uint64_t BundlePartRowCount(const TableP& part) {
    if constexpr (requires { RowCountOf(part); }) {
        return RowCountOf(part);
    } else {
        return 1;
    }
}

template <class PartRef>
auto BundlePartBoundKeys(const PartRef& part) {
    if constexpr (StridedTableRef<PartRef>) {
        return part.bound_keys;
    } else {
        return std::tuple<>{};
    }
}

template <class PartRef>
auto BundlePartBoundExtents(const PartRef& part) {
    if constexpr (StridedTableRef<PartRef>) {
        return part.layout.bound_extents;
    } else {
        return std::array<std::size_t, 0>{};
    }
}

template <class PartRef>
std::uint64_t BundlePartRefRowCount(const PartRef& part) {
    std::uint64_t count = 1;
    for (const std::size_t extent : BundlePartBoundExtents(part)) count *= extent;
    return count;
}

template <class... Arrays>
constexpr auto ConcatArrays(const Arrays&... arrays) {
    std::array<std::size_t, (std::tuple_size_v<Arrays> + ... + 0)> out{};
    std::size_t i = 0;
    const auto append = [&](const auto& array) {
        for (const std::size_t v : array) out[i++] = v;
    };
    (append(arrays), ...);
    return out;
}

template <class... Refs>
struct BundleEntryRef {
    std::tuple<Refs...> refs;
};

template <raden::util::StrongIdType Key, class... Lookups>
struct BundleLookup {
    using value_type = std::tuple<std::remove_cvref_t<typename Lookups::value_type>...>;
    static constexpr std::size_t kPartCount = sizeof...(Lookups);
    static constexpr std::uint32_t kElemChannelCount = (Lookups::kElemChannelCount + ... + 0);
    static constexpr bool kBlockRowsVary = false;
    static constexpr bool kPositional = false;
    static constexpr bool kHasPositionVars = false;
    static constexpr bool kSwitchesRows = false;

    std::tuple<Lookups...> parts;

    auto operator()(const Key key) const {
        return std::apply([&](const auto&... part) { return BundleEntryRef<decltype(part(key))...>{{part(key)...}}; },
                          parts);
    }
    value_type Cur(const VarAccessor& va, const Key key) const {
        return std::apply([&](const auto&... part) { return value_type{part.Cur(va, key)...}; }, parts);
    }
    value_type Prev(const VarAccessor& va, const Key key) const {
        return std::apply([&](const auto&... part) { return value_type{part.Prev(va, key)...}; }, parts);
    }
    value_type WrittenPrev(const VarAccessor& va, const Key key) const {
        return std::apply([&](const auto&... part) { return value_type{WrittenPrevOf(part, va, key)...}; }, parts);
    }
    value_type WrittenCur(const VarAccessor& va, const Key key) const {
        return std::apply([&](const auto&... part) { return value_type{WrittenCurOf(part, va, key)...}; }, parts);
    }
    template <std::size_t I>
    decltype(auto) Read(const VarAccessor& va, const Key key) const {
        return std::get<I>(parts).Cur(va, key);
    }
    template <std::size_t I>
    decltype(auto) ReadPrev(const VarAccessor& va, const Key key) const {
        return std::get<I>(parts).Prev(va, key);
    }
    template <std::size_t I>
    decltype(auto) WrittenPrev(const VarAccessor& va, const Key key) const {
        return WrittenPrevOf(std::get<I>(parts), va, key);
    }
    template <std::size_t I>
    decltype(auto) WrittenCur(const VarAccessor& va, const Key key) const {
        return WrittenCurOf(std::get<I>(parts), va, key);
    }
    bool AnyScalarChanged(const VarAccessor& va) const {
        return std::apply([&](const auto&... part) { return (part.AnyScalarChanged(va) || ...); }, parts);
    }
    template <bool kPrev, class Position, class Fn>
    void ForEachElemVar(const Position position, const Key e, Fn& fn) const {
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            (PartElemVars<I, kPrev>(position, e, fn), ...);
        }(std::index_sequence_for<Lookups...>{});
    }
    template <class BlockKey>
    BundleLookup ForBlock(BlockKey) const {
        return *this;
    }

   private:
    template <class Lookup>
    static decltype(auto) WrittenPrevOf(const Lookup& part, const VarAccessor& va, const Key key) {
        if constexpr (requires { part.WrittenPrev(va, key); }) {
            return part.WrittenPrev(va, key);
        } else {
            return part.Prev(va, key);
        }
    }
    template <class Lookup>
    static decltype(auto) WrittenCurOf(const Lookup& part, const VarAccessor& va, const Key key) {
        if constexpr (requires { part.WrittenCur(va, key); }) {
            return part.WrittenCur(va, key);
        } else {
            return part.Cur(va, key);
        }
    }
    template <std::size_t I, bool kPrev, class Position, class Fn>
    void PartElemVars(const Position position, const Key e, Fn& fn) const {
        using Lookup = std::tuple_element_t<I, std::tuple<Lookups...>>;
        if constexpr (Lookup::kElemChannelCount > 0) {
            constexpr std::uint32_t kOffset = PrefixChannelOffset<I, Lookups::kElemChannelCount...>();
            auto shifted = [&](const VarId id, const std::uint32_t offset) { fn(id, kOffset + offset); };
            std::get<I>(parts).template ForEachElemVar<kPrev>(position, e, shifted);
        }
    }
};

template <class Rows>
concept BundleRowsWithElemVars =
    requires(const Rows& rows, const std::uint64_t r, const std::size_t e, void (*fn)(VarId, std::uint32_t)) {
        rows.template ForEachElemVar<kAtCurrent>(r, e, fn);
        rows.template ForEachElemVar<kAtTrialStart>(r, e, fn);
    };

template <class Rows>
constexpr bool BundleRowsElemVarsVary() {
    if constexpr (requires { requires Rows::kElemVarsVary; }) {
        return true;
    } else {
        return false;
    }
}

template <raden::util::StrongIdType Key, class... Rows>
struct BundleRows {
    using RowLookup = BundleLookup<Key, typename Rows::RowLookup...>;
    static constexpr std::size_t kPartCount = sizeof...(Rows);
    static constexpr bool kElemEdges = (Rows::kElemEdges || ...);
    static constexpr bool kElemVarsVary = (BundleRowsElemVarsVary<Rows>() || ...);

    std::tuple<Rows...> rows;
    std::array<std::uint64_t, kPartCount> counts;
    std::array<std::uint64_t, kPartCount> suffixes;

    template <std::size_t I>
    std::uint64_t PartRow(const std::uint64_t r) const noexcept {
        return (r / suffixes[I]) % counts[I];
    }
    RowLookup ForRow(const std::uint64_t r) const {
        return [&]<std::size_t... I>(std::index_sequence<I...>) {
            return RowLookup{{std::get<I>(rows).ForRow(PartRow<I>(r))...}};
        }(std::index_sequence_for<Rows...>{});
    }
    template <bool kPrev, class Fn>
    void ForEachElemVar(const std::uint64_t r, const std::size_t e, Fn& fn) const {
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            (PartElemVars<I, kPrev>(r, e, fn), ...);
        }(std::index_sequence_for<Rows...>{});
    }
    bool AnyScalarChanged(const VarAccessor& va) const {
        return std::apply([&](const auto&... part) { return (ScalarChangedOf(part, va) || ...); }, rows);
    }
    bool AnyRewiringScalarChanged(const VarAccessor& va) const {
        return std::apply([&](const auto&... part) { return (RewiringScalarChangedOf(part, va) || ...); }, rows);
    }

   private:
    template <class R>
    static bool ScalarChangedOf(const R& part, const VarAccessor& va) {
        if constexpr (requires { part.AnyScalarChanged(va); }) {
            return part.AnyScalarChanged(va);
        } else {
            return false;
        }
    }
    template <class R>
    static bool RewiringScalarChangedOf(const R& part, const VarAccessor& va) {
        if constexpr (requires { part.AnyRewiringScalarChanged(va); }) {
            return part.AnyRewiringScalarChanged(va);
        } else {
            return false;
        }
    }
    template <std::size_t I, bool kPrev, class Fn>
    void PartElemVars(const std::uint64_t r, const std::size_t e, Fn& fn) const {
        using R = std::tuple_element_t<I, std::tuple<Rows...>>;
        constexpr std::uint32_t kOffset = PrefixChannelOffset<I, Rows::RowLookup::kElemChannelCount...>();
        if constexpr (BundleRowsWithElemVars<R>) {
            auto shifted = [&](const VarId id, const std::uint32_t offset) { fn(id, kOffset + offset); };
            std::get<I>(rows).template ForEachElemVar<kPrev>(PartRow<I>(r), e, shifted);
        } else if constexpr (R::kElemEdges) {
            fn(std::get<I>(rows).ElemVar(PartRow<I>(r), e), kOffset);
        }
    }
};

template <raden::util::StrongIdType Key, class BoundKeyRefs, class... PartRefs>
struct TableBundleRef {
    static constexpr std::size_t kAxes = std::tuple_size_v<BoundKeyRefs>;

    std::tuple<PartRefs...> parts;
    BoundKeyRefs bound_keys;
    StrideLayout<kAxes> layout;
    std::shared_ptr<const std::vector<std::uint32_t>> values;
    std::uint32_t channel_base;
    std::array<std::uint32_t, sizeof...(PartRefs)> part_channels;

    std::size_t Size() const { return std::get<0>(parts).Size(); }
    template <class KeyRef, class Fn>
    void ForEachDeclaredSlot(const KeyRef& keys, std::uint32_t, Fn& fn) const {
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            (std::get<I>(parts).ForEachDeclaredSlot(keys, part_channels[I], fn), ...);
        }(std::index_sequence_for<PartRefs...>{});
    }
    auto Lookup(const VarAccessor& va, const TriggerList* triggers) const {
        return std::apply(
            [&](const auto&... part) {
                return BundleLookup<Key, decltype(part.Lookup(va, triggers))...>{{part.Lookup(va, triggers)...}};
            },
            parts);
    }
    void CollectScalarVars(std::vector<VarId>& out) const {
        std::apply([&](const auto&... part) { (part.CollectScalarVars(out), ...); }, parts);
    }
    template <class Fn>
    void ForEachStaticVar(Fn& fn) const {
        std::vector<VarId> ids;
        CollectScalarVars(ids);
        ForEachDistinctVar(std::move(ids), fn);
    }
    bool AnyScalarChanged(const VarAccessor& va) const {
        return std::apply([&](const auto&... part) { return (part.AnyScalarChanged(va) || ...); }, parts);
    }
    bool AnyRewiringScalarChanged(const VarAccessor& va) const {
        return std::apply([&](const auto&... part) { return (RewiringOf(part, va) || ...); }, parts);
    }

   private:
    template <class PartRef>
    static bool RewiringOf(const PartRef& part, const VarAccessor& va) {
        if constexpr (requires { part.AnyRewiringScalarChanged(va); }) {
            return part.AnyRewiringScalarChanged(va);
        } else {
            return false;
        }
    }
};

template <raden::util::StrongIdType Key, BundlePart... Parts>
struct TableBundle {
    static_assert(sizeof...(Parts) >= 1, "表の束は部品を 1 つ以上持ちます。");
    static_assert((std::same_as<typename Parts::key_type, Key> && ...), "表の束の部品は同じキー型で引きます。");
    using key_type = Key;
    using value_type = std::tuple<typename Parts::value_type...>;
    static constexpr bool kIsConstant = (Parts::kIsConstant && ...);
    static constexpr bool kHasVarCells = (Parts::kHasVarCells || ...);
    static constexpr bool kHasTriggers = (Parts::kHasTriggers || ...);
    static constexpr bool kHasRewiringLeaf = (Parts::kHasRewiringLeaf || ...);
    static constexpr bool kHasPositionVars = (Parts::kHasPositionVars || ...);
    static constexpr bool kRewiringSlotsArePositions = (Parts::kRewiringSlotsArePositions || ...);
    static constexpr std::uint32_t kChannelCount = (Parts::kChannelCount + ... + 0);
    static constexpr std::array<bool, kChannelCount> RewiringKeyChannels() {
        std::array<bool, kChannelCount> mask{};
        std::size_t base = 0;
        const auto append = [&](const auto& part_mask) {
            for (std::size_t c = 0; c < part_mask.size(); ++c) mask[base + c] = part_mask[c];
            base += part_mask.size();
        };
        (append(Parts::RewiringKeyChannels()), ...);
        return mask;
    }

    std::tuple<Parts...> parts;

    template <class KeyP>
    auto StaticInputs(const KeyP& keys) const {
        return std::apply([&](const auto&... part) { return std::tuple_cat(part.StaticInputs(keys)...); }, parts);
    }
    void AppendIdentity(IdentityRecord& record) const {
        record.AddString("bundle");
        record.AddValue(sizeof...(Parts));
        std::apply([&](const auto&... part) { (part.AppendIdentity(record), ...); }, parts);
    }
    void Intern(Model& model) {
        std::apply([&](auto&... part) { (part.Intern(model), ...); }, parts);
    }
    void CheckConstants(const ConstCheck& check) const {
        std::apply([&](const auto&... part) { (part.CheckConstants(check), ...); }, parts);
    }
    template <class Fn>
    void ForEachConstValue(Fn&&) const noexcept {}
    template <class MakeRef>
    auto ToRef(const MakeRef& make_ref, const std::uint32_t channel_base) const {
        return [&]<std::size_t... I>(std::index_sequence<I...>) {
            auto part_refs = std::tuple{std::get<I>(parts).ToRef(
                make_ref, channel_base + PrefixChannelOffset<I, Parts::kChannelCount...>())...};
            auto bound_keys = std::tuple_cat(BundlePartBoundKeys(std::get<I>(part_refs))...);
            const auto extents = ConcatArrays(BundlePartBoundExtents(std::get<I>(part_refs))...);
            StrideLayout<std::tuple_size_v<decltype(bound_keys)>> layout{};
            std::size_t stride = 1;
            for (std::size_t a = extents.size(); a > 0; --a) {
                layout.bound_strides[a - 1] = stride;
                layout.bound_extents[a - 1] = extents[a - 1];
                stride *= extents[a - 1];
            }
            layout.free = FreeAxis{1};
            using Ref = TableBundleRef<Key, decltype(bound_keys), std::tuple_element_t<I, decltype(part_refs)>...>;
            return Ref{
                std::move(part_refs),
                std::move(bound_keys),
                layout,
                std::make_shared<const std::vector<std::uint32_t>>(),
                channel_base,
                {static_cast<std::uint32_t>(channel_base + PrefixChannelOffset<I, Parts::kChannelCount...>())...}};
        }(std::index_sequence_for<Parts...>{});
    }
};

template <raden::util::StrongIdType Key, BundlePart... Parts>
TableBundle<Key, Parts...> MakeTableBundle(Parts... parts) {
    return {{std::move(parts)...}};
}

template <raden::util::StrongIdType Key, class... Parts>
struct TableCoordinateTraits<TableBundle<Key, Parts...>> {
    static constexpr bool kDecomposable = (TableCoordinateTraits<Parts>::kDecomposable && ...);
    static constexpr bool kConstant = (TableCoordinateTraits<Parts>::kConstant && ...);
};

template <raden::util::StrongIdType Key, class... Parts>
std::array<std::uint64_t, sizeof...(Parts)> BundleSuffixes(const TableBundle<Key, Parts...>& table) {
    const auto counts = std::apply(
        [](const auto&... part) { return std::array<std::uint64_t, sizeof...(Parts)>{BundlePartRowCount(part)...}; },
        table.parts);
    std::array<std::uint64_t, sizeof...(Parts)> suffixes{};
    std::uint64_t suffix = 1;
    for (std::size_t j = sizeof...(Parts); j > 0; --j) {
        suffixes[j - 1] = suffix;
        suffix *= counts[j - 1];
    }
    return suffixes;
}

template <raden::util::StrongIdType Key, class... Parts, class BlockKey>
std::uint64_t ConstRowOf(const TableBundle<Key, Parts...>& table, const BlockKey t) {
    const auto suffixes = BundleSuffixes(table);
    std::uint64_t row = 0;
    bool none = false;
    [&]<std::size_t... I>(std::index_sequence<I...>) {
        const auto fold = [&](const std::size_t i, const std::uint64_t part_row) {
            if (part_row == kNoCoordinate) none = true;
            if (!none) row += part_row * suffixes[i];
        };
        (fold(I, ConstRowOf(std::get<I>(table.parts), t)), ...);
    }(std::index_sequence_for<Parts...>{});
    return none ? kNoCoordinate : row;
}
template <raden::util::StrongIdType Key, class... Parts>
std::size_t RowSizeOf(const TableBundle<Key, Parts...>& table) {
    return RowSizeOf(std::get<0>(table.parts));
}
template <raden::util::StrongIdType Key, class... Parts>
std::uint64_t RowCountOf(const TableBundle<Key, Parts...>& table) {
    return std::apply([](const auto&... part) { return (BundlePartRowCount(part) * ... * std::uint64_t{1}); },
                      table.parts);
}
template <raden::util::StrongIdType Key, class... Parts>
std::vector<std::uint64_t> RowStridesOf(const TableBundle<Key, Parts...>& table) {
    const auto suffixes = BundleSuffixes(table);
    std::vector<std::uint64_t> strides;
    [&]<std::size_t... I>(std::index_sequence<I...>) {
        const auto append = [&](const std::size_t i, const auto& part) {
            if constexpr (requires { RowStridesOf(part); }) {
                for (const std::uint64_t stride : RowStridesOf(part)) strides.push_back(stride * suffixes[i]);
            }
        };
        (append(I, std::get<I>(table.parts)), ...);
    }(std::index_sequence_for<Parts...>{});
    return strides;
}

template <raden::util::StrongIdType Key, class BoundKeyRefs, class... PartRefs>
auto RowsOf(const TableBundleRef<Key, BoundKeyRefs, PartRefs...>& table, const VarAccessor& va,
            const TriggerList& triggers) {
    return [&]<std::size_t... I>(std::index_sequence<I...>) {
        using Rows = BundleRows<Key, decltype(BindRows(std::get<I>(table.parts), va, triggers))...>;
        const std::array<std::uint64_t, sizeof...(PartRefs)> counts{BundlePartRefRowCount(std::get<I>(table.parts))...};
        std::array<std::uint64_t, sizeof...(PartRefs)> suffixes{};
        std::uint64_t suffix = 1;
        for (std::size_t j = sizeof...(PartRefs); j > 0; --j) {
            suffixes[j - 1] = suffix;
            suffix *= counts[j - 1];
        }
        return Rows{{BindRows(std::get<I>(table.parts), va, triggers)...}, counts, suffixes};
    }(std::index_sequence_for<PartRefs...>{});
}

template <raden::util::StrongIdType Key, class BoundKeyRefs, class... PartRefs, class Fn>
void ForEachTableCoordinateSlot(const TableBundleRef<Key, BoundKeyRefs, PartRefs...>& table, Fn& fn) {
    std::apply([&](const auto&... part) { (ForEachTableCoordinateSlot(part, fn), ...); }, table.parts);
}

template <raden::util::StrongIdType Key, class BoundKeyRefs, class... PartRefs, class Fn>
void ForEachRowScalarSlot(const TableBundleRef<Key, BoundKeyRefs, PartRefs...>& table, Fn& fn) {
    std::apply([&](const auto&... part) { (ForEachRowScalarSlot(part, fn), ...); }, table.parts);
}
}  // namespace raden::cbls::detail

#endif  // RADEN_CBLS_DETAIL_TABLE_BUNDLE_H
