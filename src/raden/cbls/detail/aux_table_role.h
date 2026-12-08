#ifndef RADEN_CBLS_DETAIL_AUX_TABLE_ROLE_H
#define RADEN_CBLS_DETAIL_AUX_TABLE_ROLE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "raden/cbls/detail/select_coordinates.h"
#include "raden/cbls/detail/select_keys.h"
#include "raden/cbls/detail/select_tables.h"
#include "raden/cbls/model.h"
#include "raden/cbls/select.h"
#include "raden/cbls/symmetric.h"
#include "raden/cbls/var.h"
#include "raden/cbls/var_array.h"
#include "raden/util/exception.h"
#include "raden/util/id_vector.h"
#include "raden/util/strong_id.h"
#include "raden/util/traits.h"

namespace raden::cbls::detail {

template <class X, class Key>
struct SquareConstMatrixOf {
    static constexpr bool kValid = false;
    using elem_type = void;
};
template <raden::util::StrongIdType Key, class V>
struct SquareConstMatrixOf<raden::util::IdVector<Key, raden::util::IdVector<Key, V>>, Key> {
    static constexpr bool kValid = !raden::util::IsIdVectorV<V> && !IsVarLikeV<V>;
    using elem_type = V;
};

template <class X, class Key>
struct ConstTableOf {
    static constexpr bool kValid = false;
    using elem_type = void;
};
template <raden::util::StrongIdType Key, class V>
struct ConstTableOf<raden::util::IdVector<Key, V>, Key> {
    static constexpr bool kValid = !raden::util::IsIdVectorV<V> && !IsVarLikeV<V>;
    using elem_type = V;
};

template <class A, std::size_t N>
struct PeeledArray {
    using type = typename PeeledArray<typename A::element_type, N - 1>::type;
};
template <class A>
struct PeeledArray<A, 0> {
    using type = A;
};

template <class X>
struct RawTableOr {
    using type = void;
};
template <raden::util::StrongIdType K, class V>
struct RawTableOr<ConstArray<K, V>> {
    using type = RawTableT<ConstArray<K, V>>;
};

template <class X>
struct AuxLookupParts {
    static constexpr bool kLookup = false;
    using row_array = void;
};
template <class A, class... Keys>
    requires IsConstArrayV<A>
struct AuxLookupParts<ArrayLookup<A, Keys...>> {
    static constexpr bool kLookup = true;
    static constexpr std::size_t kBoundCount = sizeof...(Keys);
    using array_type = A;
    using row_array = typename PeeledArray<A, sizeof...(Keys)>::type;
};

template <class X>
struct InnerConstArray {
    using type = void;
};
template <raden::util::StrongIdType K, raden::util::StrongIdType K2, class W>
struct InnerConstArray<ConstArray<K, ConstArray<K2, W>>> {
    using type = ConstArray<K2, W>;
};

template <class X, template <class, class> class TableOf, class TableKey>
struct AuxTableArg {
    using Plain = UnwrapSymmetricT<X>;
    static constexpr bool kSymmetric = IsSymmetricV<X>;
    using Parts = AuxLookupParts<Plain>;
    using table_array = std::conditional_t<Parts::kLookup, typename Parts::row_array, Plain>;
    using raw_table = typename RawTableOr<table_array>::type;
    static constexpr bool kShared = IsConstArrayV<Plain> && TableOf<raw_table, TableKey>::kValid;
    static constexpr bool kBound = Parts::kLookup && TableOf<raw_table, TableKey>::kValid;
    static constexpr bool kUnindexed =
        IsConstArrayV<Plain> && !kShared &&
        TableOf<typename RawTableOr<typename InnerConstArray<Plain>::type>::type, TableKey>::kValid;
    static constexpr bool kValid = kShared || kBound;
    using elem_type = std::conditional_t<
        kUnindexed,
        typename TableOf<typename RawTableOr<typename InnerConstArray<Plain>::type>::type, TableKey>::elem_type,
        typename TableOf<raw_table, TableKey>::elem_type>;
};

template <class X, template <class, class> class TableOf, class TableKey>
concept AuxTableFor = AuxTableArg<X, TableOf, TableKey>::kValid || AuxTableArg<X, TableOf, TableKey>::kUnindexed;

template <class Arg>
constexpr void RequireIndexedAuxTable() {
    static_assert(!Arg::kUnindexed,
                  "要素ごとの付随表は添字で引いて渡してください (TourDistance(model, routes[t], mats[t]) / "
                  "PairwiseSum(model, sets[t], costs[t]) など。t = model.Each<Key>())。種類で選ぶなら mats[kind[t]]、"
                  "キー変数で選ぶなら mats[k] と書けます。");
}

template <class X>
inline constexpr bool kLookupIndexedV = false;
template <class A, class... Keys>
inline constexpr bool kLookupIndexedV<ArrayLookup<A, Keys...>> = []<std::size_t... I>(std::index_sequence<I...>) {
    return ((decltype(AxisPolicyOf<AxisKeyT<A, I>>(std::declval<const Keys&>()))::kShape == SelectShape::Indexed) ||
            ...);
}(std::index_sequence_for<Keys...>{});

template <std::size_t N, class A>
decltype(auto) LeadingRowArray(const A& array) {
    if constexpr (N == 0) {
        return (array);
    } else {
        return LeadingRowArray<N - 1>(array[A::key_type::FromIndex(0)]);
    }
}

template <class Table, class... BoundPs>
struct AuxPart {
    std::vector<InternedConstant<Table>> rows;
    std::array<std::size_t, sizeof...(BoundPs)> extents{};
    std::tuple<BoundPs...> bound_keys;
};

template <class Part>
struct AuxPartTable;
template <class Table, class... BoundPs>
struct AuxPartTable<AuxPart<Table, BoundPs...>> {
    using type = Table;
};

template <class Part>
struct AuxPartTraits;
template <class Table, class... BoundPs>
struct AuxPartTraits<AuxPart<Table, BoundPs...>> {
    static constexpr bool kBound = sizeof...(BoundPs) > 0;
    static constexpr bool kIndexed = ((BoundPs::kShape == SelectShape::Indexed) || ...);
};

template <class A, class Keys, std::size_t I>
using AuxBoundPolicyT = decltype(AxisPolicyOf<AxisKeyT<A, I>>(std::declval<const std::tuple_element_t<I, Keys>&>()));

template <class A, class Keys, class Seq>
struct AuxPartOfLookup;
template <class A, class Keys, std::size_t... I>
struct AuxPartOfLookup<A, Keys, std::index_sequence<I...>> {
    using type = AuxPart<RawTableT<typename PeeledArray<A, sizeof...(I)>::type>, AuxBoundPolicyT<A, Keys, I>...>;
};

template <class X>
struct AuxPartOf {
    using type = AuxPart<RawTableT<std::remove_cvref_t<X>>>;
};
template <class A, class... Keys>
struct AuxPartOf<ArrayLookup<A, Keys...>> {
    using type = typename AuxPartOfLookup<A, std::tuple<Keys...>, std::index_sequence_for<Keys...>>::type;
};
template <class X>
using AuxPartOfT = typename AuxPartOf<UnwrapSymmetricT<X>>::type;

template <std::size_t D, std::size_t N, class Table, class A>
void CollectAuxRows(const Model& model, const A& array, std::vector<InternedConstant<Table>>& rows) {
    if constexpr (D == N) {
        rows.push_back(InternedTable(model, array));
    } else {
        for (const auto& sub : array) CollectAuxRows<D + 1, N>(model, sub, rows);
    }
}

template <class X>
AuxPartOfT<X> DecomposeAuxTable(const Model& model, const X& arg) {
    using Part = AuxPartOfT<X>;
    if constexpr (IsSymmetricV<X>) {
        return DecomposeAuxTable(model, arg.Inner());
    } else if constexpr (IsConstArrayV<X>) {
        return Part{{InternedTable(model, arg)}, {}, {}};
    } else {
        using A = std::remove_cvref_t<decltype(arg.array)>;
        constexpr std::size_t kBound = std::tuple_size_v<decltype(arg.keys)>;
        CheckIssuer(Issuer::Of(arg.array.GetModelId()), model.GetModelId(), "付随表の定数配列",
                    detail::IssuedKind::Array);
        std::vector<InternedConstant<typename AuxPartTable<Part>::type>> rows;
        CollectAuxRows<0, kBound>(model, arg.array, rows);
        return [&]<std::size_t... I>(std::index_sequence<I...>) {
            Part part{std::move(rows),
                      {model.GetKeySpace<AxisKeyT<A, I>>().size()...},
                      std::tuple{AxisPolicyOf<AxisKeyT<A, I>>(std::get<I>(arg.keys))...}};
            (CheckConstBoundKeys(std::get<I>(part.bound_keys), part.extents[I]), ...);
            return part;
        }(std::make_index_sequence<kBound>{});
    }
}

struct AuxRowSlotTag {};
using AuxRowSlot = raden::util::StrongId<AuxRowSlotTag>;
template <>
inline constexpr bool kAxisHasKeySpace<AuxRowSlot> = false;

template <class... Ts>
struct AuxRowsData {
    static constexpr std::size_t kPartCount = sizeof...(Ts);
    std::tuple<std::vector<std::shared_ptr<const Ts>>...> rows;
    std::array<std::size_t, kPartCount> later_parts_row_product{};
    std::array<std::size_t, kPartCount> part_row_count{};

    template <std::size_t J>
    const auto& Table(const std::size_t r) const {
        return *std::get<J>(rows)[(r / later_parts_row_product[J]) % part_row_count[J]];
    }
    auto Tables(const std::size_t r) const {
        return [&]<std::size_t... J>(std::index_sequence<J...>) {
            return std::tuple<const Ts&...>{Table<J>(r)...};
        }(std::make_index_sequence<kPartCount>{});
    }
};

template <raden::util::StrongIdType Key, class Data, class Inner>
struct AuxBlockLookup {
    using value_type = Key;
    static constexpr std::uint32_t kElemChannelCount = 0;
    static constexpr bool kBlockRowsVary = false;
    static constexpr bool kPositional = false;
    static constexpr bool kHasPositionVars = false;
    static constexpr bool kSwitchesRows = true;

    Inner inner;
    const Data* data;

    ConstValue<Key> operator()(const Key key) const noexcept { return {key}; }
    ConstValue<Key> PrevRef(const Key key) const noexcept { return {key}; }
    Key Cur(const VarAccessor&, const Key key) const noexcept { return key; }
    Key Prev(const VarAccessor&, const Key key) const noexcept { return key; }
    bool RowsSwitched() const noexcept { return inner.RowsSwitched(); }
    bool AnyScalarChanged(const VarAccessor& va) const noexcept { return inner.AnyScalarChanged(va); }
    template <bool kPrev, class Position, class Fn>
    void ForEachElemVar(Position, const Key, Fn&) const noexcept {}
    template <class BlockKey>
    AuxBlockLookup ForBlock(BlockKey) const noexcept {
        return *this;
    }
    auto Tables() const { return data->Tables(inner.cur[0]); }
};

template <raden::util::StrongIdType Key, class Data, class Inner>
struct AuxIndexedLookup {
    using value_type = Key;
    static constexpr std::uint32_t kElemChannelCount = 0;
    static constexpr bool kBlockRowsVary = true;
    static constexpr bool kPositional = true;
    static constexpr bool kSwitchesRows = false;
    static constexpr bool kHasPositionVars = Inner::kHasPositionVars;

    Inner inner;
    const Data* data;

    template <class IndexKey>
    Key Cur(const VarAccessor&, IndexKey, const Key key) const noexcept {
        return key;
    }
    template <class IndexKey>
    Key Prev(const VarAccessor&, IndexKey, const Key key) const noexcept {
        return key;
    }
    bool AnyScalarChanged(const VarAccessor& va) const { return inner.AnyScalarChanged(va); }
    auto ChangedPositions() const { return inner.ChangedPositions(); }
    template <bool kPrev, class IndexKey, class Fn>
    void ForEachElemVar(IndexKey, const Key, Fn&) const noexcept {}
    template <bool kPrev, class IndexKey, class Fn>
    void ForEachPositionVar(const IndexKey k, Fn& fn) const {
        inner.template ForEachPositionVar<kPrev>(k, fn);
    }
    template <class BlockKey>
    auto ForBlock(const BlockKey k) const {
        auto block = inner.ForBlock(k);
        return AuxBlockLookup<Key, Data, decltype(block)>{block, data};
    }
};

template <raden::util::StrongIdType Key, class Data, class InnerRef>
struct AuxTablesRef : InnerRef {
    std::shared_ptr<const Data> data;
    std::size_t key_bound;

    std::size_t Size() const noexcept { return key_bound; }
    auto Lookup(const VarAccessor& va, const TriggerList* triggers) const {
        auto inner = InnerRef::Lookup(va, triggers);
        using InnerLookup = decltype(inner);
        if constexpr (InnerLookup::kPositional) {
            return AuxIndexedLookup<Key, Data, InnerLookup>{std::move(inner), data.get()};
        } else {
            return AuxBlockLookup<Key, Data, InnerLookup>{std::move(inner), data.get()};
        }
    }
};

template <raden::util::StrongIdType Key, class Tables, class... BoundPs>
struct AuxTables;
template <raden::util::StrongIdType Key, class... Tables, class... BoundPs>
struct AuxTables<Key, std::tuple<Tables...>, BoundPs...> {
    using Inner = StridedTable<AuxRowSlot, std::uint32_t, BoundPs...>;
    using Data = AuxRowsData<Tables...>;
    using key_type = Key;
    using value_type = Key;
    static constexpr bool kIsConstant = Inner::kIsConstant;
    static constexpr bool kHasVarCells = false;
    static constexpr bool kHasTriggers = Inner::kHasTriggers;
    static constexpr std::uint32_t kChannelCount = Inner::kChannelCount;
    static constexpr bool kHasRewiringLeaf = Inner::kHasRewiringLeaf;
    static constexpr bool kHasPositionVars = Inner::kHasPositionVars;
    static constexpr bool kRewiringSlotsArePositions = Inner::kRewiringSlotsArePositions;
    static constexpr bool kIndexedBound = Inner::kIndexedBound;
    static constexpr bool kAnyVariableBound = Inner::kAnyVariableBound;
    static constexpr auto RewiringKeyChannels() { return Inner::RewiringKeyChannels(); }
    static_assert(!Inner::kOptionalBound,
                  "付随表を optional のキーで引く形は受けません。キーが無い位置の表が定まらないためです。");
    static_assert(kSameIndexKeysV<BoundPs...>, "付随表を引くキーの配列どうしの添字型が一致しません。");

    Inner inner;
    std::shared_ptr<const Data> data;
    std::vector<ConstantId> ids;
    std::size_t key_bound = 0;

    template <class KeyP>
    auto StaticInputs(const KeyP& keys) const {
        return inner.StaticInputs(keys);
    }
    void AppendIdentity(IdentityRecord& record) const {
        record.AddString("aux");
        record.AddValue(ids.size());
        for (const ConstantId id : ids) record.AddValue(id);
        for (const std::size_t c : data->part_row_count) record.AddValue(c);
        inner.AppendIdentity(record);
    }
    void Intern(Model& model) {
        inner.Intern(model);
        key_bound = model.GetKeySpace<Key>().size();
    }
    void CheckConstants(const ConstCheck& check) const { inner.CheckConstants(check); }
    template <class Fn>
    void ForEachConstValue(Fn&&) const noexcept {}
    template <class MakeRef>
    auto ToRef(const MakeRef& make_ref, const std::uint32_t channel_base) const {
        auto inner_ref = inner.ToRef(make_ref, channel_base);
        return AuxTablesRef<Key, Data, decltype(inner_ref)>{std::move(inner_ref), data, key_bound};
    }
    std::size_t IndexedCount() const {
        std::optional<std::size_t> count;
        std::apply(
            [&](const auto&... bound) {
                const auto take = [&](const auto& b) {
                    if constexpr (std::remove_cvref_t<decltype(b)>::kShape == SelectShape::Indexed) {
                        if (count.has_value() && *count != b.Count()) [[unlikely]] {
                            throw raden::util::Exception("付随表を引くキーの配列どうしの大きさが一致しません。");
                        }
                        count = b.Count();
                    }
                };
                (take(bound), ...);
            },
            inner.bound_keys);
        return count.value_or(0);
    }
};

template <class... BoundPs>
struct AuxIndexKeyOf {
    using type = void;
};
template <class P, class... Rest>
struct AuxIndexKeyOf<P, Rest...> {
    using type = std::conditional_t<P::kShape == SelectShape::Indexed, typename IndexKeyOfPolicy<P>::type,
                                    typename AuxIndexKeyOf<Rest...>::type>;
};
template <class... Ps>
struct AuxIndexKeyOf<std::tuple<Ps...>> : AuxIndexKeyOf<Ps...> {};

template <class Key, class Tables, class BoundTuple>
struct AuxTablesFromTuple;
template <class Key, class Tables, class... BoundPs>
struct AuxTablesFromTuple<Key, Tables, std::tuple<BoundPs...>> {
    using type = AuxTables<Key, Tables, BoundPs...>;
};

template <raden::util::StrongIdType Key, class... Parts>
using AuxTablesOfParts =
    typename AuxTablesFromTuple<Key, std::tuple<typename AuxPartTable<Parts>::type...>,
                                decltype(std::tuple_cat(
                                    std::declval<decltype(std::declval<Parts>().bound_keys)>()...))>::type;

template <class Part>
bool AuxPartUniform(const Part& part) {
    for (const auto& row : part.rows) {
        if (row.id != part.rows.front().id) return false;
    }
    return true;
}

template <raden::util::StrongIdType Key, class... Parts>
AuxTablesOfParts<Key, Parts...> MakeAuxTables(Parts... parts) {
    using Policy = AuxTablesOfParts<Key, Parts...>;
    using Inner = typename Policy::Inner;
    constexpr std::size_t kAxes = Inner::kBoundCount;
    auto data = std::make_shared<typename Policy::Data>();
    std::vector<ConstantId> ids;
    std::array<std::size_t, kAxes> extents{};
    std::size_t axis = 0;
    [&]<std::size_t... J>(std::index_sequence<J...>) {
        const auto fill = [&]<std::size_t I>(std::integral_constant<std::size_t, I>, auto& part) {
            for (const std::size_t extent : part.extents) extents[axis++] = extent;
            std::size_t count = 1;
            for (const std::size_t extent : part.extents) count *= extent;
            data->part_row_count[I] = count;
            for (const auto& row : part.rows) {
                std::get<I>(data->rows).push_back(row.value);
                ids.push_back(row.id);
            }
        };
        (fill(std::integral_constant<std::size_t, J>{}, parts), ...);
    }(std::index_sequence_for<Parts...>{});
    std::size_t row_count = 1;
    for (std::size_t j = sizeof...(Parts); j > 0; --j) {
        data->later_parts_row_product[j - 1] = row_count;
        row_count *= data->part_row_count[j - 1];
    }
    StrideLayout<kAxes> layout{};
    std::size_t stride = 1;
    for (std::size_t a = kAxes; a > 0; --a) {
        layout.bound_strides[a - 1] = stride;
        layout.bound_extents[a - 1] = extents[a - 1];
        stride *= extents[a - 1];
    }
    constexpr std::size_t kRowIdWidth = 1;
    layout.free = FreeAxis{kRowIdWidth};
    FlatValues<std::uint32_t> values;
    values.reserve(row_count);
    for (std::size_t r = 0; r < row_count; ++r) values.push_back(static_cast<std::uint32_t>(r));
    return Policy{PackedStridedTable<Inner>(std::move(values), layout, Issuer::Internal(),
                                            std::tuple_cat(std::move(parts.bound_keys)...)),
                  std::move(data), std::move(ids)};
}

template <class T>
struct IsAuxTables : std::false_type {};
template <raden::util::StrongIdType Key, class Tables, class... BoundPs>
struct IsAuxTables<AuxTables<Key, Tables, BoundPs...>> : std::true_type {};

template <class AuxP, class KeyP>
auto MakeAuxSelection(AuxP aux, KeyP keys) {
    if constexpr (AuxP::kIndexedBound) {
        using IndexKey = std::tuple_element_t<
            0, typename AuxIndexKeyOf<decltype(std::declval<typename AuxP::Inner>().bound_keys)>::type>;
        const std::size_t count = aux.IndexedCount();
        if constexpr (KeyP::kShape == SelectShape::One) {
            static_assert(
                requires { keys.var; } || !KeyP::kIsVariable,
                "単一のキーで引いた容器 (xs[k]) を、添字で引いた付随表 (tables[t]) と組む形は受けません。"
                "容器を添字の位置へ配った配列 (xs[ks[t]] など) で渡してください。");
            return MakeSelection(std::move(aux), BroadcastToBlocks<IndexKey>(std::move(keys), count));
        } else {
            static_assert(std::same_as<typename KeyP::block_key_type, IndexKey>,
                          "付随表を引く添字のキー型が、容器の配列の添字のキー型と一致しません。");
            if (keys.Count() != count) [[unlikely]] {
                throw raden::util::Exception("付随表を引くキーの配列と容器の配列の大きさが一致しません。");
            }
            return MakeSelection(std::move(aux), std::move(keys));
        }
    } else {
        return MakeSelection(std::move(aux), std::move(keys));
    }
}

template <raden::util::StrongIdType Key, class Tables, class... BoundPs>
struct TableCoordinateTraits<AuxTables<Key, Tables, BoundPs...>>
    : TableCoordinateTraits<typename AuxTables<Key, Tables, BoundPs...>::Inner> {};

template <raden::util::StrongIdType Key, class Tables, class... BoundPs, class BlockKey>
std::uint64_t ConstRowOf(const AuxTables<Key, Tables, BoundPs...>& table, const BlockKey t) {
    return ConstRowOf(table.inner, t);
}
template <raden::util::StrongIdType Key, class Tables, class... BoundPs>
std::size_t RowSizeOf(const AuxTables<Key, Tables, BoundPs...>&) noexcept {
    return 0;
}
template <raden::util::StrongIdType Key, class Tables, class... BoundPs>
std::vector<std::uint64_t> RowStridesOf(const AuxTables<Key, Tables, BoundPs...>& table) {
    return RowStridesOf(table.inner);
}
template <raden::util::StrongIdType Key, class Tables, class... BoundPs>
std::uint64_t RowCountOf(const AuxTables<Key, Tables, BoundPs...>& table) {
    return RowCountOf(table.inner);
}

template <raden::util::StrongIdType Key, class Data>
struct AuxRowLookup {
    using value_type = Key;
    static constexpr std::uint32_t kElemChannelCount = 0;
    static constexpr bool kBlockRowsVary = false;
    static constexpr bool kPositional = false;
    static constexpr bool kHasPositionVars = false;
    static constexpr bool kSwitchesRows = false;

    const Data* data;
    std::uint64_t row;

    ConstValue<Key> operator()(const Key key) const noexcept { return {key}; }
    Key Cur(const VarAccessor&, const Key key) const noexcept { return key; }
    Key Prev(const VarAccessor&, const Key key) const noexcept { return key; }
    static bool AnyScalarChanged(const VarAccessor&) noexcept { return false; }
    template <bool kPrev, class Position, class Fn>
    void ForEachElemVar(Position, const Key, Fn&) const noexcept {}
    template <class BlockKey>
    AuxRowLookup ForBlock(BlockKey) const noexcept {
        return *this;
    }
    auto Tables() const { return data->Tables(static_cast<std::size_t>(row)); }
};

template <raden::util::StrongIdType Key, class Data>
struct AuxRows {
    using RowLookup = AuxRowLookup<Key, Data>;
    static constexpr bool kElemEdges = false;

    const Data* data;

    RowLookup ForRow(const std::uint64_t r) const noexcept { return {data, r}; }
};

template <raden::util::StrongIdType Key, class Data, class InnerRef>
AuxRows<Key, Data> RowsOf(const AuxTablesRef<Key, Data, InnerRef>& table) noexcept {
    return {table.data.get()};
}

template <class Lookup>
concept AuxTablesLookup = requires(const Lookup& lookup) { lookup.Tables(); };

template <class Block, class... Ts>
std::tuple<const Ts&...> AuxTablesOf(const Block& block, const std::tuple<std::shared_ptr<const Ts>...>& shared) {
    if constexpr (AuxTablesLookup<decltype(block.lookup)>) {
        return block.lookup.Tables();
    } else {
        return std::apply([](const auto&... table) { return std::forward_as_tuple(*table...); }, shared);
    }
}

template <class Block>
bool AuxTablesSwitched(const Block& block) {
    if constexpr (requires {
                      block.lookup.Tables();
                      block.lookup.RowsSwitched();
                  }) {
        return block.lookup.RowsSwitched();
    } else {
        return false;
    }
}

}  // namespace raden::cbls::detail

#endif  // RADEN_CBLS_DETAIL_AUX_TABLE_ROLE_H
