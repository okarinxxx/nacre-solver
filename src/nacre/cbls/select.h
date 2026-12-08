#ifndef NACRE_CBLS_SELECT_H
#define NACRE_CBLS_SELECT_H

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/cbls/definition.h"
#include "nacre/cbls/detail/constant_pool.h"
#include "nacre/cbls/detail/derived_key_access.h"
#include "nacre/cbls/detail/invariant_key.h"
#include "nacre/cbls/detail/rebound_keys.h"
#include "nacre/cbls/detail/select_keys.h"
#include "nacre/cbls/detail/select_ref.h"
#include "nacre/cbls/detail/select_shape.h"
#include "nacre/cbls/detail/select_tables.h"
#include "nacre/cbls/expr_leaf.h"
#include "nacre/cbls/input_descriptor.h"
#include "nacre/cbls/key_space.h"
#include "nacre/cbls/label.h"
#include "nacre/cbls/membership_op.h"
#include "nacre/cbls/model.h"
#include "nacre/cbls/sequence.h"
#include "nacre/cbls/sequence_op.h"
#include "nacre/cbls/set.h"
#include "nacre/cbls/var.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/cbls/var_adapter.h"
#include "nacre/cbls/var_array.h"
#include "nacre/cbls/var_expr.h"
#include "nacre/util/exception.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/strong_id.h"
#include "nacre/util/traits.h"

namespace nacre::cbls {

namespace detail {

struct NoOpFn {
    template <class... Args>
    void operator()(const Args&...) const noexcept {}
};

template <class T>
concept TablePolicy = requires(T t, const T ct, detail::IdentityRecord& record, Model& model, const ConstCheck& check) {
    typename T::key_type;
    typename T::value_type;
    { T::kIsConstant } -> std::convertible_to<bool>;
    { T::kHasVarCells } -> std::convertible_to<bool>;
    { T::kHasTriggers } -> std::convertible_to<bool>;
    { T::kHasRewiringLeaf } -> std::convertible_to<bool>;
    { T::kHasPositionVars } -> std::convertible_to<bool>;
    { T::kRewiringSlotsArePositions } -> std::convertible_to<bool>;
    { T::kChannelCount } -> std::convertible_to<std::uint32_t>;
    { T::RewiringKeyChannels() } -> std::same_as<std::array<bool, T::kChannelCount>>;
    ct.AppendIdentity(record);
    t.Intern(model);
    ct.ForEachConstValue(NoOpFn{});
    ct.CheckConstants(check);
};

template <class K>
concept KeyPolicy = requires(K k, const K ck, detail::IdentityRecord& record, Model& model, const ConstCheck& check) {
    typename K::key_type;
    { K::kShape } -> std::convertible_to<SelectShape>;
    { K::kIsOptional } -> std::convertible_to<bool>;
    { K::kIsVariable } -> std::convertible_to<bool>;
    { K::kIsOrdered } -> std::convertible_to<bool>;
    { K::kHasRewiringLeaf } -> std::convertible_to<bool>;
    { K::kChannelCount } -> std::convertible_to<std::uint32_t>;
    { K::RewiringKeyChannels() } -> std::same_as<std::array<bool, K::kChannelCount>>;
    ck.StaticInputs();
    ck.AppendIdentity(record);
    k.Intern(model);
    ck.CheckConstants(check);
} && (K::kShape != SelectShape::Blocks || requires(const K ck) {
                        typename K::block_key_type;
                        { ck.Count() } -> std::convertible_to<std::size_t>;
                    }) && (K::kShape != SelectShape::Indexed || requires(const K ck) {
                        typename K::index_key_type;
                        { ck.Count() } -> std::convertible_to<std::size_t>;
                    });

template <class KeyP, SelectShape Shape = KeyP::kShape>
struct SelectionKeyTypes {};
template <class KeyP>
struct SelectionKeyTypes<KeyP, SelectShape::Blocks> {
    using block_key_type = typename KeyP::block_key_type;
};
template <class KeyP>
struct SelectionKeyTypes<KeyP, SelectShape::Indexed> {
    using index_key_type = typename KeyP::index_key_type;
};

}  // namespace detail

/**
 * @brief 選択記述子。記述子自体はノードを登録しない。
 * @note キーの添字付きの式で引く形 (`SelectShape::Indexed`) は要素ごとの式の葉で、`Sum` / `Max` / `ToVar` /
 *   `Filter` 等の消費 API に置ける。葉は疎の選択の表 (`Select(weight[assigns[t]], keys)`) やキーの添字付きの式
 *   (二段の引き) にも入れ子にできる。
 * @note キーが optional (単一キー・キーの添字付きの式) なら選択の値型は `std::optional<V>` で、キーが nullopt の要素は
 *   nullopt。表の値が optional なら 1 段に平坦化する (キーの「無」と表の「無」は区別しない)。
 * @tparam TableP 表のポリシー (`StridedTable` / `ExprTable`)。
 * @tparam KeyP キーのポリシー (`VarKey` / `ConstKey` / `VarKeys` / `ConstKeys` / `BlockKeys` / `ConstBlockKeys` /
 *         `IndexedKey`)。
 */
template <detail::TablePolicy TableP, detail::KeyPolicy KeyP>
    requires std::same_as<typename TableP::key_type, typename KeyP::key_type>
struct TableSelection : detail::SelectionKeyTypes<KeyP> {
    using table_type = TableP;
    using keys_type = KeyP;
    using key_type = typename TableP::key_type;
    static constexpr bool kIsConstant = TableP::kIsConstant;
    static constexpr SelectShape kShape = KeyP::kShape;
    /** @brief キーが optional か (単一キー / キーの添字付きの式) */
    static constexpr bool kIsOptionalKey = KeyP::kIsOptional;
    static constexpr bool kRewiresOwn = KeyP::kIsVariable && TableP::kHasTriggers;
    static constexpr bool kRewires = kRewiresOwn || KeyP::kHasRewiringLeaf || TableP::kHasRewiringLeaf;
    using value_type =
        std::conditional_t<kIsOptionalKey, std::optional<nacre::util::UnwrapOptionalT<typename TableP::value_type>>,
                           typename TableP::value_type>;

    static_assert(kShape != SelectShape::Indexed || CblsVarType<typename TableP::value_type>,
                  "Select の表の算術値型は文字型以外のスカラー型でなければなりません。");

    TableP table;
    KeyP keys;

    /** @brief 要素 k の値を登録時に評価する (定数表を定数のキーの添字付きの式で引く葉のみ)。 */
    template <class IndexKey>
    value_type ConstValueAt(const IndexKey k) const
        requires(kShape == SelectShape::Indexed && kIsConstant && !KeyP::kIsVariable)
    {
        const auto key = keys.ConstKeyAt(k);
        if constexpr (kIsOptionalKey) {
            return key ? value_type(table.ConstAt(k, *key)) : value_type();
        } else {
            return table.ConstAt(k, key);
        }
    }

    /**
     * @brief 要素 k の値を Model から現在値で読む (ノードを登録しない。添字付きの式の葉のみ)。
     * @note 束縛前の記述子でも読める。
     * @throws nacre::util::Exception キーが表の範囲外の場合。
     */
    template <class ModelT, class IndexKey>
    value_type ReadAt(const ModelT& model, const IndexKey k) const
        requires(kShape == SelectShape::Indexed)
    {
        const auto key = keys.ReadKeyAt(model, k);
        if constexpr (kIsOptionalKey) {
            return key ? value_type(table.ReadAt(model, k, *key)) : value_type();
        } else {
            return table.ReadAt(model, k, key);
        }
    }
};

namespace detail {

template <class S>
struct IsTableSelection : std::false_type {};
template <class TableP, class KeyP>
struct IsTableSelection<TableSelection<TableP, KeyP>> : std::true_type {};
template <class S>
inline constexpr bool IsTableSelectionV = IsTableSelection<std::remove_cvref_t<S>>::value;

template <class S, SelectShape Shape>
concept SelectionOfShape = IsTableSelectionV<S> && (std::remove_cvref_t<S>::kShape == Shape);

}  // namespace detail

/** @brief 集約が受ける選択記述子 (表 1 本 + キー集合 1 本)。 */
template <class S>
concept Selection = detail::SelectionOfShape<S, SelectShape::One>;

/** @brief 選択の配列の記述子 (表 1 本 + キー集合の配列)。 */
template <class S>
concept SelectionArray = detail::SelectionOfShape<S, SelectShape::Blocks>;

namespace detail {

template <class S>
concept EntrySelection = SelectionOfShape<S, SelectShape::Entry>;

template <class S>
struct KeyedOf {
    using type = S;
};
template <class TableP, class KeyT>
struct KeyedOf<TableSelection<TableP, VarKey<KeyT>>> {
    using type = TableSelection<TableP, EntryKeys<KeyT>>;
};
template <class TableP, class KeyT>
struct KeyedOf<TableSelection<TableP, ConstKey<KeyT>>> {
    using type = TableSelection<TableP, ConstKeys<typename EntryKeyOf<KeyT>::type>>;
};
template <class S>
using KeyedT = typename KeyedOf<std::remove_cvref_t<S>>::type;
template <class S>
using SelectedValueT = typename KeyedT<S>::value_type;

template <class S>
KeyedT<S> AsKeyed(S selection) {
    using Keyed = KeyedT<S>;
    if constexpr (std::is_same_v<Keyed, std::remove_cvref_t<S>>) {
        return selection;
    } else if constexpr (std::remove_cvref_t<S>::keys_type::kIsVariable) {
        return Keyed{{}, std::move(selection.table), typename Keyed::keys_type{selection.keys.var}};
    } else {
        std::vector<typename Keyed::key_type> keys;
        auto push = [&](const typename Keyed::key_type k) { keys.push_back(k); };
        selection.keys.ForEachConstKey(push);
        return Keyed{{}, std::move(selection.table), typename Keyed::keys_type{std::move(keys)}};
    }
}

template <class S>
struct UnorderedOf {
    using type = S;
};
template <class TableP, class Key>
struct UnorderedOf<TableSelection<TableP, ConstKeys<Key, true>>> {
    using type = TableSelection<TableP, ConstKeys<Key>>;
};
template <class TableP, class BlockKey, class Key>
struct UnorderedOf<TableSelection<TableP, ConstBlockKeys<BlockKey, Key, true>>> {
    using type = TableSelection<TableP, ConstBlockKeys<BlockKey, Key>>;
};
template <class S>
using UnorderedT = typename UnorderedOf<std::remove_cvref_t<S>>::type;

template <class S>
UnorderedT<S> AsUnordered(S selection) {
    if constexpr (std::is_same_v<UnorderedT<S>, std::remove_cvref_t<S>>) {
        return selection;
    } else {
        return UnorderedT<S>{{}, std::move(selection.table), selection.keys.Unordered()};
    }
}

template <class S>
auto InternKeyed(Model& model, S selection) {
    return InternInput(model, AsUnordered(AsKeyed(std::move(selection))));
}

template <class S>
auto InternKeyedInOrder(Model& model, S selection) {
    return InternInput(model, AsKeyed(std::move(selection)));
}

}  // namespace detail

namespace detail {

template <nacre::util::StrongIdType Key, class T>
StridedTable<Key, Var<T>> BareLeafTableOf(const VarArrayLeaf<Key, T>& leaf) {
    const auto& vars = LeafVarsOf(leaf);
    return {std::make_shared<const nacre::util::IdVector<Key, Var<T>>>(vars),
            StrideLayout<0>{{}, {}, FreeAxis{vars.size()}}, Issuer::Internal()};
}
template <nacre::util::StrongIdType Key, class T>
StridedTable<Key, T> BareLeafTableOf(const ConstArrayLeaf<Key, T>& leaf) {
    return {LeafSharedValuesOf(leaf), StrideLayout<0>{{}, {}, FreeAxis{LeafValuesOf(leaf).size()}}, LeafIssuerOf(leaf),
            LeafConstantIdOf(leaf)};
}

template <class X>
concept DenseTable = IndexedExpr<std::remove_cvref_t<X>> || (ArrayOperand<X> && IsVarArrayV<X>);
template <DenseTable X>
auto DenseKeysOf(const X& table) {
    using Key = IndexKeyOfT<decltype(WrapOperand(table))>;
    const std::size_t n = ArraySize(WrapOperand(table));
    std::vector<Key> keys;
    keys.reserve(n);
    for (std::size_t i = 0; i < n; ++i) keys.push_back(Key::FromIndex(i));
    return ConstKeys<Key>(std::move(keys), Issuer::Internal());
}

template <class C>
concept ConstKeyCell = KeyContainer<C>;

template <nacre::util::StrongIdType Key, class C>
    requires(!IsVarArrayV<C>)
StridedTable<Key, Var<C>> TablePolicyOf(const VarArray<Key, C>& table) {
    CheckIssued(Issuer::Of(table.GetModelId()), "Select の表の変数配列", detail::IssuedKind::Array);
    const auto owner = std::make_shared<const VarArray<Key, C>>(table);
    return {std::shared_ptr<const nacre::util::IdVector<Key, Var<C>>>(owner, &detail::VarsOf(*owner)),
            StrideLayout<0>{{}, {}, FreeAxis{table.size()}}, Issuer::Internal()};
}
template <nacre::util::StrongIdType Key, class V>
    requires(!IsConstArrayV<V>)
StridedTable<Key, V> TablePolicyOf(const ConstArray<Key, V>& table) {
    CheckIssued(Issuer::Of(table.GetModelId()), "Select の表の定数配列", detail::IssuedKind::Array);
    return {table.SharedValues(), StrideLayout<0>{{}, {}, FreeAxis{table.size()}}, Issuer::Of(table.GetModelId())};
}
template <IndexedExpr E>
ExprTable<E> TablePolicyOf(const E& expr) {
    return {expr, {}};
}
template <TablePolicy T>
T TablePolicyOf(T table) {
    return table;
}

template <class KeyT>
    requires nacre::util::StrongIdType<typename EntryKeyOf<KeyT>::type>
VarKey<KeyT> KeyPolicyOf(const Var<KeyT>& key) {
    return {key};
}
template <class KeyT>
    requires nacre::util::StrongIdType<typename EntryKeyOf<KeyT>::type>
ConstKey<KeyT> KeyPolicyOf(const KeyT& key) {
    return {key};
}
template <KeyContainer C>
VarKeys<C> KeyPolicyOf(const Var<C>& keys) {
    return {keys};
}
template <ConstKeyCell C>
ConstKeys<typename C::value_type, OrderedContainer<C>> KeyPolicyOf(const Const<C>& keys) {
    CheckIssued(Issuer::Of(keys.GetModelId()), "Select のキーの定数", detail::IssuedKind::Const);
    const C& value = keys.Value();
    return ConstKeys<typename C::value_type, OrderedContainer<C>>(
        std::vector<typename C::value_type>(value.begin(), value.end()), Issuer::Of(keys.GetModelId()));
}
template <nacre::util::StrongIdType Key>
ConstKeys<Key> KeyPolicyOf(const KeySpace<Key>& key_space) {
    return ConstKeys<Key>(std::vector<Key>(key_space.begin(), key_space.end()), Issuer::Of(key_space.GetModelId()));
}
template <nacre::util::StrongIdType BlockKey, KeyContainer C>
BlockKeys<BlockKey, C> KeyPolicyOf(const VarArray<BlockKey, C>&) {
    static_assert(nacre::util::AlwaysFalseV<C>,
                  "キー集合の配列はブロックの添字で引いて渡してください (Select(w, sets[t]) / Filter(model, sets[t], "
                  "pred)。t = model.Each<BlockKey>())。");
}
template <nacre::util::StrongIdType BlockKey, ConstKeyCell C>
ConstBlockKeys<BlockKey, typename C::value_type, OrderedContainer<C>> KeyPolicyOf(const ConstArray<BlockKey, C>&) {
    static_assert(nacre::util::AlwaysFalseV<C>,
                  "キー集合の配列はブロックの添字で引いて渡してください (Select(w, sets[t]) / Filter(model, sets[t], "
                  "pred)。t = model.Each<BlockKey>())。");
}
template <nacre::util::StrongIdType BlockKey, KeyContainer C>
BlockKeys<BlockKey, C> KeyPolicyOf(const VarArrayLeaf<BlockKey, C>& blocks) {
    return {detail::LeafVarsOf(blocks)};
}
template <nacre::util::StrongIdType BlockKey, ConstKeyCell C>
ConstBlockKeys<BlockKey, typename C::value_type, OrderedContainer<C>> KeyPolicyOf(
    const ConstArrayLeaf<BlockKey, C>& blocks) {
    const auto& values = detail::LeafValuesOf(blocks);
    nacre::util::IdVector<BlockKey, std::vector<typename C::value_type>> copied;
    copied.reserve(values.size());
    for (const C& block : values) {
        copied.push_back(std::vector<typename C::value_type>(block.begin(), block.end()));
    }
    return ConstBlockKeys<BlockKey, typename C::value_type, OrderedContainer<C>>(std::move(copied),
                                                                                 LeafIssuerOf(blocks));
}
template <IndexedExpr E>
    requires nacre::util::StrongIdType<typename EntryKeyOf<typename E::value_type>::type>
IndexedKey<E> KeyPolicyOf(const E& keys) {
    return IndexedKey<E>(keys);
}
template <class S>
concept ContainerValuedSelection =
    IsTableSelectionV<S> && S::table_type::kHasVarCells &&
    KeyContainer<nacre::util::UnwrapOptionalT<typename std::remove_cvref_t<S>::value_type>>;
template <ContainerValuedSelection S>
SelectedKeys<S> KeyPolicyOf(const EntryLeaf<S>& keys) {
    return {{}, detail::EntrySelectionOf(keys)};
}
template <class TableP, class KeyP>
    requires(KeyP::kShape == SelectShape::Indexed && ContainerValuedSelection<TableSelection<TableP, KeyP>>)
auto KeyPolicyOf(const TableSelection<TableP, KeyP>& keys) {
    using S = TableSelection<TableP, KeyP>;
    if constexpr (S::kRewires) {
        return SelectedKeys<S>{{}, keys};
    } else {
        static_assert(TableP::kBoundCount == 0 && !KeyP::kIsOptional,
                      "定数のキーで容器の配列を引く Select のキーは、束縛軸の無い配列を optional でないキーで引いて"
                      "ください (xs[ca[t]])。");
        using C = typename S::value_type;
        using BlockKey = typename KeyP::index_key_type;
        nacre::util::IdVector<BlockKey, Var<C>> vars;
        vars.reserve(keys.keys.Count());
        for (const BlockKey k : nacre::util::KeyRange<BlockKey>(keys.keys.Count())) {
            vars.push_back((*keys.table.values)[keys.keys.ConstKeyAt(k)]);
        }
        return BlockKeys<BlockKey, C>{std::move(vars)};
    }
}
template <KeyPolicy K>
K KeyPolicyOf(K keys) {
    return keys;
}

template <class T, std::size_t N>
struct NestedTableTraits : std::false_type {};
template <nacre::util::StrongIdType K, class V>
struct NestedTableTraits<nacre::util::IdVector<K, V>, 1> : std::true_type {
    using axis_keys = std::tuple<K>;
    using value_type = V;
};
template <nacre::util::StrongIdType K, class V, std::size_t N>
    requires(N >= 2 && NestedTableTraits<V, N - 1>::value)
struct NestedTableTraits<nacre::util::IdVector<K, V>, N> : std::true_type {
    using axis_keys = decltype(std::tuple_cat(std::declval<std::tuple<K>>(),
                                              std::declval<typename NestedTableTraits<V, N - 1>::axis_keys>()));
    using value_type = typename NestedTableTraits<V, N - 1>::value_type;
};
template <nacre::util::StrongIdType K, class T>
    requires(!IsVarArrayV<T>)
struct NestedTableTraits<VarArray<K, T>, 1> : std::true_type {
    using axis_keys = std::tuple<K>;
    using value_type = Var<T>;
};
template <nacre::util::StrongIdType K, class T, std::size_t N>
    requires(N >= 2 && NestedTableTraits<T, N - 1>::value)
struct NestedTableTraits<VarArray<K, T>, N> : std::true_type {
    using axis_keys = decltype(std::tuple_cat(std::declval<std::tuple<K>>(),
                                              std::declval<typename NestedTableTraits<T, N - 1>::axis_keys>()));
    using value_type = typename NestedTableTraits<T, N - 1>::value_type;
};

template <std::size_t D, std::size_t N, class T, class V>
void FlattenTable(T& table, FlatValues<V>& out) {
    if constexpr (D + 1 == N) {
        for (auto&& v : table) out.push_back(std::move(v));
    } else {
        for (auto& sub : table) FlattenTable<D + 1, N>(sub, out);
    }
}

template <std::size_t D, std::size_t N, class T>
void MeasureTable(const T& table, std::array<std::size_t, N>& dims) {
    dims[D] = table.size();
    if constexpr (D + 1 < N) {
        if (!table.empty()) MeasureTable<D + 1>(table.front(), dims);
    }
}

template <class Raw, class Cell = RowCellOfT<Raw>>
struct SharedNestedTable {
    std::shared_ptr<const Raw> table;
    std::shared_ptr<const RowCells<Cell>> cells;
    ConstantId id;
};

template <nacre::util::StrongIdType K, class T, class Cell>
void CollectVarRows(const VarArray<K, T>& array, std::vector<RowStart<Cell>>& rows, std::size_t& width) {
    if constexpr (IsVarArrayV<T>) {
        for (const auto& row : array) CollectVarRows(row, rows, width);
    } else {
        rows.emplace_back(detail::VarsOf(array).data());
        width = array.size();
    }
}

template <class A>
auto SharedVarTableOf(const A& array) {
    using Cell = typename NestedTableTraits<A, kArrayRankV<A>>::value_type;
    auto owner = std::make_shared<const A>(array);
    std::vector<RowStart<Cell>> rows;
    std::size_t width = 0;
    CollectVarRows(*owner, rows, width);
    auto cells = std::make_shared<const RowCells<Cell>>(RowCells<Cell>::OfRowStarts(owner, std::move(rows), width));
    return SharedNestedTable<A, Cell>{std::move(owner), std::move(cells), ConstantId::Undefined()};
}

template <class TableP, class V, class BoundKeys>
TableP StridedTableOf(FlatValues<V> flat, const StrideLayout<TableP::kBoundCount>& layout, const Issuer issuer,
                      BoundKeys bound_keys) {
    return PackedStridedTable<TableP>(std::move(flat), layout, issuer, std::move(bound_keys));
}
template <class TableP, class Raw, class Cell, class BoundKeys>
TableP StridedTableOf(const SharedNestedTable<Raw, Cell>& shared, StrideLayout<TableP::kBoundCount> layout,
                      const Issuer issuer, BoundKeys bound_keys) {
    static_assert(std::same_as<typename TableP::values_type, RowCells<Cell>>);
    layout.bound_strides = RowMajorStrides(layout.bound_extents);
    return TableP{shared.cells, layout, issuer, shared.id, std::move(bound_keys)};
}

constexpr bool IsSetShape(const SelectShape shape) { return shape == SelectShape::One || shape == SelectShape::Blocks; }

template <std::size_t N>
constexpr std::size_t FreeAxisOf(const std::array<SelectShape, N>& shapes) {
    for (std::size_t i = 0; i < N; ++i) {
        if (IsSetShape(shapes[i])) return i;
    }
    for (std::size_t i = N; i > 0; --i) {
        if (shapes[i - 1] == SelectShape::Indexed) return i - 1;
    }
    return N - 1;
}

constexpr std::size_t BoundAxisOf(const std::size_t free_axis, const std::size_t j) {
    return j < free_axis ? j : j + 1;
}

template <class P>
struct IndexKeyOfPolicy {
    using type = std::tuple<>;
};
template <class P>
    requires(P::kShape == SelectShape::Indexed)
struct IndexKeyOfPolicy<P> {
    using type = std::tuple<typename P::index_key_type>;
};

template <class Tuple>
struct AllSameTypes : std::true_type {};
template <class T0, class... Ts>
struct AllSameTypes<std::tuple<T0, Ts...>> : std::bool_constant<(std::same_as<T0, Ts> && ...)> {};

template <class... Ps>
inline constexpr bool kSameIndexKeysV =
    AllSameTypes<decltype(std::tuple_cat(std::declval<typename IndexKeyOfPolicy<Ps>::type>()...))>::value;

template <class BoundP>
void CheckConstBoundKeys(const BoundP& bound, const std::size_t extent) {
    if constexpr (!BoundP::kIsVariable) {
        auto check = [&](const auto b) { nacre::util::CheckInvalid(b, extent); };
        bound.ForEachConstKey(check);
    }
}

template <std::size_t N>
bool AxisMeasured(const std::array<std::size_t, N>& dims, const std::size_t axis) {
    for (std::size_t a = 0; a < axis; ++a) {
        if (dims[a] == 0) return false;
    }
    return true;
}

template <std::size_t N, class V>
FlatValues<V> PermuteAxes(FlatValues<V>& natural, const std::array<std::size_t, N>& dims,
                          const std::array<std::size_t, N>& strides) {
    FlatValues<V> out(natural.size());
    std::array<std::size_t, N> index{};
    for (std::size_t i = 0; i < natural.size(); ++i) {
        std::size_t to = 0;
        for (std::size_t a = 0; a < N; ++a) to += index[a] * strides[a];
        out[FlatIndex(to)] = std::move(natural[FlatIndex(i)]);
        for (std::size_t a = N; a > 0 && ++index[a - 1] == dims[a - 1]; --a) index[a - 1] = 0;
    }
    return out;
}

template <std::size_t F, class V, class Source, std::size_t N, class... Ps, std::size_t... J>
auto MakeStridedSelectionAt(Source source, const std::array<std::size_t, N>& dims,
                            const std::array<std::size_t, N>& strides, std::tuple<Ps...> policies, const Issuer issuer,
                            std::index_sequence<J...>) {
    const StrideLayout<N - 1> layout{{strides[BoundAxisOf(F, J)]...}, {dims[BoundAxisOf(F, J)]...}, FreeAxis{dims[F]}};
    ((AxisMeasured(dims, BoundAxisOf(F, J))
          ? CheckConstBoundKeys(std::get<BoundAxisOf(F, J)>(policies), dims[BoundAxisOf(F, J)])
          : void()),
     ...);
    using FreeP = std::tuple_element_t<F, std::tuple<Ps...>>;
    using TableP =
        StridedTable<typename FreeP::key_type, V, std::tuple_element_t<BoundAxisOf(F, J), std::tuple<Ps...>>...>;
    TableP table_policy =
        StridedTableOf<TableP>(std::move(source), layout, issuer,
                               decltype(TableP::bound_keys){std::get<BoundAxisOf(F, J)>(std::move(policies))...});
    return TableSelection<TableP, FreeP>{{}, std::move(table_policy), std::get<F>(std::move(policies))};
}

template <std::size_t N>
constexpr std::size_t FirstIndexedAxisOf(const std::array<SelectShape, N>& shapes) {
    for (std::size_t i = 0; i < N; ++i) {
        if (shapes[i] == SelectShape::Indexed) return i;
    }
    return N;
}

template <nacre::util::StrongIdType BlockKey, class P>
auto BroadcastToBlocks(P keys, const std::size_t count) {
    if constexpr (P::kIsVariable) {
        using C = typename P::container_type;
        return BlockKeys<BlockKey, C>{nacre::util::IdVector<BlockKey, Var<C>>(count, keys.var)};
    } else {
        using Key = typename P::key_type;
        return ConstBlockKeys<BlockKey, Key, P::kIsOrdered>(
            nacre::util::IdVector<BlockKey, std::vector<Key>>(count, keys.keys), keys.GetIssuer());
    }
}

template <class P>
void CheckIndexedCountMatchesBlocks(const P& keys, const std::size_t block_count) {
    if constexpr (P::kShape == SelectShape::Indexed) {
        if (keys.Count() != block_count) [[unlikely]] {
            throw nacre::util::Exception("Select のキーの配列とキー集合の配列の大きさが一致しません。");
        }
    }
}

template <std::size_t I, std::size_t S, class Tuple, class New>
auto ElementOrReplacement(Tuple& policies, New& replacement) {
    if constexpr (I == S) {
        return std::move(replacement);
    } else {
        return std::get<I>(std::move(policies));
    }
}
template <std::size_t S, class Tuple, class New, std::size_t... I>
auto ReplacePolicyAt(Tuple policies, New replacement, std::index_sequence<I...>) {
    return std::tuple{ElementOrReplacement<I, S>(policies, replacement)...};
}

template <std::size_t F, class Raw, class V, class... Ps>
auto MakeStridedSelectionFlat(SharedNestedTable<Raw, V> table, std::tuple<Ps...> policies, const Issuer issuer) {
    constexpr std::size_t N = sizeof...(Ps);
    std::array<std::size_t, N> dims{};
    MeasureTable<0>(*table.table, dims);
    std::array<std::size_t, N> strides{};
    strides[F] = 1;
    std::size_t width = dims[F];
    for (std::size_t a = N; a > 0; --a) {
        if (a - 1 == F) continue;
        strides[a - 1] = width;
        width *= dims[a - 1];
    }
    if constexpr (F + 1 == N) {
        return MakeStridedSelectionAt<F, V>(std::move(table), dims, strides, std::move(policies), issuer,
                                            std::make_index_sequence<N - 1>{});
    } else {
        FlatValues<V> natural;
        FlattenTable<0, N>(*table.table, natural);
        return MakeStridedSelectionAt<F, V>(PermuteAxes(natural, dims, strides), dims, strides, std::move(policies),
                                            issuer, std::make_index_sequence<N - 1>{});
    }
}

template <class Raw, class Cell, class... Ps>
auto MakeStridedSelection(SharedNestedTable<Raw, Cell> table, std::tuple<Ps...> policies, const Issuer issuer) {
    constexpr std::size_t N = sizeof...(Ps);
    using Traits = NestedTableTraits<Raw, N>;
    static_assert(std::same_as<typename Traits::axis_keys, std::tuple<typename Ps::key_type...>>,
                  "Select の表の添字型とキーの型が一致しません (表の軸の順にキーを渡してください)。");
    constexpr std::array<SelectShape, N> kShapes{Ps::kShape...};
    constexpr std::size_t kSetAxes = ((IsSetShape(Ps::kShape) ? 1 : 0) + ...);
    constexpr std::size_t kIndexedAxes = ((Ps::kShape == SelectShape::Indexed ? 1 : 0) + ...);
    static_assert(
        kSetAxes <= 1,
        "Select の表をキー集合 / キー集合の配列 (順序容器を含む) で 2 軸以上引く形 (直積) は扱いません。行ごとの"
        "集約を単一のキーで作ってからキー集合で絞る、集合の中の全対は PairwiseSum、経路の連続対の距離は "
        "TourDistance / PathDistance を使ってください。");
    static_assert(kSameIndexKeysV<Ps...>, "Select の表を引くキーの配列どうしの添字型が一致しません。");
    constexpr std::size_t F = FreeAxisOf(kShapes);
    if constexpr (kSetAxes == 1 && kIndexedAxes > 0) {
        using SetP = std::tuple_element_t<F, std::tuple<Ps...>>;
        using IndexKey =
            std::tuple_element_t<0, decltype(std::tuple_cat(std::declval<typename IndexKeyOfPolicy<Ps>::type>()...))>;
        if constexpr (SetP::kShape == SelectShape::One) {
            const std::size_t count = std::get<FirstIndexedAxisOf(kShapes)>(policies).Count();
            auto blocks = BroadcastToBlocks<IndexKey>(std::get<F>(policies), count);
            return MakeStridedSelection(
                std::move(table),
                ReplacePolicyAt<F>(std::move(policies), std::move(blocks), std::make_index_sequence<N>{}), issuer);
        } else {
            static_assert(std::same_as<typename SetP::block_key_type, IndexKey>,
                          "Select の表をキーの添字付きの式とキー集合の配列で引くには、配列のキー型が"
                          "ブロックのキー型と一致しなければなりません。");
            const std::size_t block_count = std::get<F>(policies).Count();
            std::apply([&](const auto&... p) { (CheckIndexedCountMatchesBlocks(p, block_count), ...); }, policies);
            return MakeStridedSelectionFlat<F>(std::move(table), std::move(policies), issuer);
        }
    } else {
        return MakeStridedSelectionFlat<F>(std::move(table), std::move(policies), issuer);
    }
}

template <TablePolicy TableP, KeyPolicy KeyP>
TableSelection<TableP, KeyP> MakeSelection(TableP table, KeyP keys) {
    static_assert(std::same_as<typename TableP::key_type, typename KeyP::key_type>,
                  "Select の表のキー型とキーの型が一致しません。");
    return {{}, std::move(table), std::move(keys)};
}

template <nacre::util::StrongIdType AxisK, class X>
auto AxisPolicyOf(const X& key) {
    if constexpr (IsEachV<X>) {
        nacre::util::IdVector<AxisK, AxisK> ids;
        ids.reserve(key.size());
        for (const AxisK k : nacre::util::KeyRange<AxisK>(key.size())) ids.push_back(k);
        return IndexedKey<ConstArrayLeaf<AxisK, AxisK>>(ConstLeafOf(std::move(ids)));
    } else if constexpr (!requires { KeyPolicyOf(key); }) {
        static_assert(nacre::util::AlwaysFalseV<X>,
                      "配列を引くキーは、キー変数・定数のキー・キーの添字付きの式・添字のいずれかです。スカラーの式は "
                      "ToVar で変数にしてから引いてください。");
    } else {
        using P = decltype(KeyPolicyOf(key));
        static_assert(!IsSetShape(P::kShape),
                      "配列をキー集合で引くことはできません。キー集合の要素を選ぶのは Select(w, keys) です。");
        static_assert(std::same_as<typename P::key_type, AxisK>, "キーの型が配列の軸のキー型と一致しません。");
        return KeyPolicyOf(key);
    }
}

template <class A, class Bound, class FreeP, std::size_t... J>
auto StridedArraySelection(const A& array, const Bound& bound, FreeP free, std::index_sequence<J...>) {
    CheckIssued(Issuer::Of(array.GetModelId()), "Select の表の配列", detail::IssuedKind::Array);
    auto policies = std::tuple{AxisPolicyOf<AxisKeyT<A, J>>(std::get<J>(bound))..., std::move(free)};
    if constexpr (IsVarArrayV<A>) {
        return MakeStridedSelection(SharedVarTableOf(array), std::move(policies), Issuer::Internal());
    } else {
        return MakeStridedSelection(
            SharedNestedTable<RawTableT<A>>{array.SharedTable(), RowCellsOf(array), array.GetConstantId()},
            std::move(policies), Issuer::Of(array.GetModelId()));
    }
}

template <class A, class... Bound, KeyPolicy FreeP>
auto SelectArray(const A& array, const std::tuple<Bound...>& bound, FreeP free) {
    static_assert(std::same_as<typename FreeP::key_type, AxisKeyT<A, sizeof...(Bound)>>,
                  "キーの型が配列の軸のキー型と一致しません。");
    if constexpr (sizeof...(Bound) == 0) {
        return MakeSelection(TablePolicyOf(array), std::move(free));
    } else {
        return StridedArraySelection(array, bound, std::move(free), std::index_sequence_for<Bound...>{});
    }
}

struct PrevValueReader {
    const VarAccessor* va;

    template <class T>
    const T& GetValue(const VarReadRef<T> ref) const {
        return va->GetPrevValue(ref);
    }
};

template <class E, class Leaves>
struct ExprKeyView {
    using KeyT = typename E::value_type;
    static constexpr bool kIsOptional = nacre::util::IsOptionalV<KeyT>;
    static constexpr bool kIsOrdered = false;
    using Key = typename detail::EntryKeyOf<KeyT>::type;

    const VarAccessor* va;
    const E* expr;
    const Leaves* leaves;

    KeyT Current() const { return ExprEvaluator<E, 0>::Eval(*expr, *va, *leaves); }
    bool Changed() const {
        return std::apply([&](const auto&... leaf) { return (va->IsChanged(leaf) || ... || false); }, *leaves);
    }
    KeyT Previous() const { return ExprEvaluator<E, 0>::Eval(*expr, PrevValueReader{va}, *leaves); }

    template <class Fn>
    void ForEachCurrent(Fn& fn) const {
        Visit(Current(), [&](const Key k) { fn(static_cast<std::uint32_t>(k.ToIndex()), k); });
    }
    template <class OnInsert, class OnErase>
    void ForEachChurned(OnInsert& on_insert, OnErase& on_erase) const {
        if (!Changed()) return;
        const KeyT prev = Previous();
        const KeyT cur = Current();
        if (prev == cur) return;
        Visit(prev, [&](const Key k) { on_erase(static_cast<std::uint32_t>(k.ToIndex()), k); });
        Visit(cur, [&](const Key k) { on_insert(static_cast<std::uint32_t>(k.ToIndex()), k); });
    }

   private:
    template <class Fn>
    static void Visit(const KeyT& key, Fn&& fn) {
        if constexpr (kIsOptional) {
            if (key) fn(*key);
        } else {
            fn(key);
        }
    }
};

template <class E, class Leaves>
struct ExprKeyRef {
    using View = ExprKeyView<E, Leaves>;
    using Key = typename View::Key;
    static constexpr SelectShape kShape = SelectShape::Entry;
    static constexpr bool kIsVariable = true;

    E expr;
    Leaves leaves;

    View MakeView(const VarAccessor& va) const noexcept { return {&va, &expr, &leaves}; }
    template <class Fn>
    void ForEachOwnSlot(Fn& fn) const {
        std::apply([&](const auto&... leaf) { (fn(leaf.GetVarId(), kNoInputSlot), ...); }, leaves);
    }
};

template <class E>
struct ExprKey {
    using KeyT = typename E::value_type;
    static constexpr bool kIsOptional = nacre::util::IsOptionalV<KeyT>;
    static constexpr bool kIsOrdered = false;
    using key_type = typename detail::EntryKeyOf<KeyT>::type;
    static constexpr SelectShape kShape = SelectShape::Entry;
    static constexpr bool kIsVariable = true;
    static constexpr std::uint32_t kChannelCount = 0;
    static constexpr bool kHasRewiringLeaf = false;
    static constexpr std::array<bool, kChannelCount> RewiringKeyChannels() { return {}; }

    E expr;

    auto StaticInputs() const { return CollectVars(expr); }
    void AppendIdentity(detail::IdentityRecord& record) const {
        std::apply([&record](const auto&... leaf) { (detail::AppendVarStructure(record, leaf), ...); },
                   CollectVars(expr));
        std::string shape;
        ExprToString(expr, shape, [](const auto& var) { return VarIdToken(var.GetVarId()); });
        record.AddString(shape);
    }
    void Intern(Model& model) { InternConstants(model, expr); }
    void CheckConstants(const ConstCheck& check) const { check.Expr(expr); }
    template <class MakeRef>
    auto ToRef(const MakeRef& make_ref, std::uint32_t, std::size_t) const {
        auto leaves = std::apply([&make_ref](const auto&... leaf) { return std::make_tuple(make_ref(leaf)...); },
                                 CollectVars(expr));
        return ExprKeyRef<E, decltype(leaves)>{expr, std::move(leaves)};
    }
};

struct ContainerSlotTag {};
using ContainerSlot = nacre::util::StrongId<ContainerSlotTag>;
template <>
inline constexpr bool kAxisHasKeySpace<ContainerSlot> = false;

template <class X>
inline constexpr bool kIsContainerIfV = false;
template <class Cond, nacre::util::StrongIdType Pos, KeyContainer C>
inline constexpr bool kIsContainerIfV<TernaryVarExpr<Cond, VarArrayLeaf<Pos, C>, VarArrayLeaf<Pos, C>>> = true;
template <class Cond, KeyContainer C>
inline constexpr bool kIsContainerIfV<TernaryVarExpr<Cond, VarLeaf<C>, VarLeaf<C>>> = true;

template <class Cond, nacre::util::StrongIdType Pos, KeyContainer C>
auto ContainerIfSelectionOf(const TernaryVarExpr<Cond, VarArrayLeaf<Pos, C>, VarArrayLeaf<Pos, C>>& x) {
    using Cells = nacre::util::IdVector<ContainerSlot, Var<C>>;
    const auto& then_vars = detail::LeafVarsOf(x.then_);
    const auto& else_vars = detail::LeafVarsOf(x.else_);
    const std::size_t count = then_vars.size();
    if (else_vars.size() != count) [[unlikely]] {
        throw nacre::util::Exception("容器値の If の両枝の配列の大きさが一致しません。then = " +
                                         std::to_string(count) + " else = " + std::to_string(else_vars.size()));
    }
    Cells cells;
    cells.reserve(2 * count);
    for (const auto& var : then_vars) cells.push_back(var);
    for (const auto& var : else_vars) cells.push_back(var);
    nacre::util::IdVector<Pos, ContainerSlot> then_slots;
    nacre::util::IdVector<Pos, ContainerSlot> else_slots;
    then_slots.reserve(count);
    else_slots.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        then_slots.push_back(ContainerSlot::FromIndex(i));
        else_slots.push_back(ContainerSlot::FromIndex(count + i));
    }
    auto key = If(x.cond, ConstLeafOf(std::move(then_slots)), ConstLeafOf(std::move(else_slots)));
    using KeyP = IndexedKey<decltype(key)>;
    StridedTable<ContainerSlot, Var<C>> table{std::make_shared<const Cells>(std::move(cells)),
                                              StrideLayout<0>{{}, {}, FreeAxis{2 * count}}, Issuer::Internal()};
    return TableSelection<decltype(table), KeyP>{{}, std::move(table), KeyP(std::move(key))};
}

template <class Cond, class Then, class Else>
    requires kIsContainerIfV<TernaryVarExpr<Cond, Then, Else>>
auto KeyPolicyOf(const TernaryVarExpr<Cond, Then, Else>& x) {
    using C = typename Then::value_type;
    using Cells = nacre::util::IdVector<ContainerSlot, Var<C>>;
    if constexpr (detail::IsVarArrayLeafV<Then>) {
        return KeyPolicyOf(ContainerIfSelectionOf(x));
    } else {
        Cells cells;
        cells.push_back(x.then_.var);
        cells.push_back(x.else_.var);
        auto key = If(x.cond, detail::MakeLiteralConstLeaf(ContainerSlot::FromIndex(0)),
                      detail::MakeLiteralConstLeaf(ContainerSlot::FromIndex(1)));
        using KeyP = ExprKey<decltype(key)>;
        StridedTable<ContainerSlot, Var<C>> table{std::make_shared<const Cells>(std::move(cells)),
                                                  StrideLayout<0>{{}, {}, FreeAxis{2}}, detail::Issuer::Internal()};
        TableSelection<decltype(table), KeyP> selection{{}, std::move(table), KeyP{std::move(key)}};
        return KeyPolicyOf(detail::MakeEntryLeaf(std::move(selection)));
    }
}
template <class A, class X, class AxisK>
concept ContainerExprKey = KeyContainer<CellValueT<typename A::element_type>> && !IsEachV<X> &&
                           !requires(const X& x) { KeyPolicyOf(x); } && requires { typename X::value_type; } &&
                           std::same_as<typename detail::EntryKeyOf<typename X::value_type>::type, AxisK>;

template <class A, class Keys, std::size_t... J>
auto SelectArrayByKeys(const A& array, const Keys& keys, std::index_sequence<J...>) {
    constexpr std::size_t kLast = sizeof...(J);
    using AxisK = AxisKeyT<A, kLast>;
    using Last = std::remove_cvref_t<std::tuple_element_t<kLast, Keys>>;
    if constexpr (ContainerExprKey<A, Last, AxisK>) {
        return SelectArray(array, std::tuple{std::get<J>(keys)...}, ExprKey<Last>{std::get<kLast>(keys)});
    } else {
        return SelectArray(array, std::tuple{std::get<J>(keys)...}, AxisPolicyOf<AxisK>(std::get<kLast>(keys)));
    }
}

template <class A, class... Keys>
auto LookupArray(const A& array, const std::tuple<Keys...>& keys) {
    auto selection = SelectArrayByKeys(array, keys, std::make_index_sequence<sizeof...(Keys) - 1>{});
    using S = decltype(selection);
    if constexpr (S::kShape == SelectShape::Entry) {
        return detail::MakeEntryLeaf(std::move(selection));
    } else {
        return selection;
    }
}

}  // namespace detail

/**
 * @brief 表をキー集合 (またはその配列の添字) で選ぶ選択記述子を作る。ノードは登録しない。
 *
 * 表は変数配列 `VarArray<Key, C>` / 定数配列 `ConstArray<Key, V>` / 添字付きの式 / 前の軸を引いて 1 軸残した入れ子の
 * 配列 / 表のポリシー自身。キーはキー集合 (変数 `Var<Set | PartitionSet | Sequence | Permutation>`、定数のキーの集合
 * `Const<Set<Key>>`、定数のキーの列 `Const<Sequence<Key>>`、全キー `KeySpace<Key>`) / キー集合の配列の添字 `sets[t]`
 * (変数 `VarArray<BlockKey, Set | PartitionSet | Sequence | Permutation>`、定数 `ConstArray<BlockKey, Set<Key> |
 * Sequence<Key>>` を `t = model.Each<BlockKey>()` で引いた葉) / キーのポリシー自身。容器の変数配列をキーで引いた葉
 * (`xs[k]` / `xs[ok]` / `xs[a[t]]` / `xs[w[k]]`) と容器値の If (`If(s[t], A[t], B[t])` / `If(c, A, B)`) もキーに置け、
 * optional のキーが nullopt なら空の容器を選ぶ。順序を持つ容器をキーにした選択は、走査がその順序に従う。
 * 表はいつも最後の軸をキー集合の要素で引く (`Select(w, sets[t])` はブロック k が w[c] (c ∈ sets[k]) を選ぶ)。
 * キー集合の配列を添字なしで渡す形と、単一のキーやキーの配列を渡す形は受けない (単一のキーは配列の添字
 * `w[k]` / `w[assign[t]]` で書く)。
 * @pre 各キーは表の範囲内 ([0, table.size())、添字付きの式ならそのキー空間) であること (定数キーは登録時に検査される)。
 * @return 選択記述子 (`TableSelection`)。キー集合なら `Selection`、キー集合の配列なら `SelectionArray` を満たす。
 * @throws nacre::util::Exception 表が既定構築した未発行の配列の場合、定数のキーが未発行の場合。表の定数配列・定数の
 *   キー集合・キー空間が、選択を受けた消費 API のモデル以外で発行された場合と、キー集合の配列で引く選択で、表が変数
 *   (添字付きの式を含む) かつブロック数 × 表の要素数が 2³² を超える場合は、選択を受けた消費 API の登録時に送出する。
 * @complexity O(|table|) (要素の列のコピーまたは共有実体への移動)。
 */
template <class T, class K>
    requires requires(T&& table, K&& keys) {
        detail::TablePolicyOf(std::forward<T>(table));
        detail::KeyPolicyOf(std::forward<K>(keys));
    }
auto Select(T&& table, K&& keys) {
    auto key_policy = detail::KeyPolicyOf(std::forward<K>(keys));
    static_assert(detail::IsSetShape(decltype(key_policy)::kShape),
                  "Select のキーはキー集合 (Set / Sequence 等) かその配列の添字 (sets[t]) です。単一のキーやキーの"
                  "配列で表を引くには配列の添字で書いてください (w[k] / w[assign[t]] / m[x][y])。");
    return detail::MakeSelection(detail::TablePolicyOf(std::forward<T>(table)), std::move(key_policy));
}

/**
 * @brief 入れ子の配列を前の軸から引いて 1 軸残した仮置きを表にし、残りの軸をキー集合で選ぶ選択記述子を作る。
 *        ノードは登録しない。
 * @param table 1 軸残した仮置き。
 * @param keys キー集合 (変数・定数) またはキー集合の配列の添字 (`jobs[t]`)。
 * @return 選択記述子。前の軸のキーが単一 (定数・キー変数) なら `Selection` (`Sum(model, Select(m[x], keys))` は
 *         Σ_{c∈keys} m[x][c])、キーの添字付きの式か添字を含めば、その添字をブロックの添字とする `SelectionArray`
 *         (`Sum(model, Select(cost[mode[t]], jobs[t]))` はブロック j が Σ_{c∈jobs[j]} cost[mode[j]][c]。キー集合 1 本は
 *         全ブロックへ配る)。
 * @pre キー集合の配列のブロックのキー型は添字のキー型と一致すること。
 * @throws nacre::util::Exception 入れ子の配列が既定構築した未発行の配列の場合、定数の束縛キーが範囲外の場合、キーの
 *   配列とキー集合の配列の大きさが一致しない場合。表の定数配列・定数のキー集合が選択を受けた消費 API のモデル以外で
 *   発行された場合と、選択の配列で、表が変数 (添字付きの式を含む) かつブロック数 × 表の要素数が 2³² を超える場合は、
 *   選択を受けた消費 API の登録時に送出する。
 * @complexity 構築 O(R) (R は残す軸を除く軸の幅の積)。表の要素は写さない。定数配列は値も行の先頭の列も発行時の実体を
 *   共有し、変数配列は各行の変数の並びを指す行の先頭の列を作る。
 */
template <class A, class... Keys, class K>
    requires requires(K&& keys) { detail::KeyPolicyOf(std::forward<K>(keys)); }
auto Select(const detail::ArrayLookup<A, Keys...>& table, K&& keys) {
    static_assert(detail::ArrayLookup<A, Keys...>::kRemaining == 1,
                  "途中まで引いた配列を Select の表にするには、前の軸を引いて 1 軸だけ残してください "
                  "(Select(m[x], keys) / Select(cost[mode[t]], jobs[t]))。");
    auto key_policy = detail::KeyPolicyOf(std::forward<K>(keys));
    static_assert(detail::IsSetShape(decltype(key_policy)::kShape),
                  "Select のキーはキー集合 (Set / Sequence 等) かその配列の添字 (sets[t]) です。単一のキーやキーの"
                  "配列で引くには添字で書いてください (m[x][y] / m[x][assign[t]])。");
    return detail::SelectArray(table.array, table.keys, std::move(key_policy));
}

template <class TableP, class KeyP>
struct detail::SelectionInputTraits<TableSelection<TableP, KeyP>> {
    using Descriptor = TableSelection<TableP, KeyP>;

    static auto StaticInputs(const Descriptor& s) {
        return std::tuple_cat(s.table.StaticInputs(s.keys), s.keys.StaticInputs());
    }
    static Descriptor Intern(Model& model, Descriptor s) {
        s.table.Intern(model);
        s.keys.Intern(model);
        return s;
    }
    static void AppendIdentity(detail::IdentityRecord& record, const Descriptor& s) {
        std::apply([&](const auto&... input) { (detail::AppendInputIdentity(record, input), ...); },
                   s.table.StaticInputs(s.keys));
        s.keys.AppendIdentity(record);
        s.table.AppendIdentity(record);
    }
    static constexpr std::uint32_t kChannelCount = TableP::kChannelCount + KeyP::kChannelCount;
    static constexpr auto RewiringKeyChannels() {
        if constexpr (TableP::kHasTriggers) {
            return detail::ConcatChannels(TableP::RewiringKeyChannels(),
                                          detail::FilledChannels<KeyP::kChannelCount>(true));
        } else {
            return detail::ConcatChannels(TableP::RewiringKeyChannels(), KeyP::RewiringKeyChannels());
        }
    }
    static auto ToRef(const Descriptor& s, const auto& make_ref, const std::uint32_t channel_base) {
        auto table = s.table.ToRef(make_ref, channel_base);
        if constexpr (KeyP::kShape == SelectShape::Blocks) {
            detail::CheckSelectionArrayShape(table.Size(), s.keys.Count(), TableP::kHasTriggers);
        }
        auto keys = s.keys.ToRef(make_ref, channel_base + TableP::kChannelCount, table.Size());
        return detail::SelectionRef<Descriptor, decltype(table), decltype(keys)>{std::move(table), std::move(keys),
                                                                                 channel_base};
    }
};

template <class TableP, class KeyP>
struct InputTraits<TableSelection<TableP, KeyP>> : detail::SelectionInputTraits<TableSelection<TableP, KeyP>> {};

template <class S>
struct InputTraits<EntryLeaf<S>> {
    using Descriptor = EntryLeaf<S>;

    static constexpr std::uint32_t kChannelCount = detail::SelectionInputTraits<S>::kChannelCount;

    static auto StaticInputs(const Descriptor& leaf) {
        return detail::SelectionInputTraits<S>::StaticInputs(detail::EntrySelectionOf(leaf));
    }
    static Descriptor Intern(Model& model, Descriptor leaf) {
        return detail::MakeEntryLeaf(detail::SelectionInputTraits<S>::Intern(model, detail::EntrySelectionOf(leaf)),
                                     detail::EntryVarOf(leaf));
    }
    static void AppendIdentity(detail::IdentityRecord& record, const Descriptor& leaf) {
        detail::SelectionInputTraits<S>::AppendIdentity(record, detail::EntrySelectionOf(leaf));
    }
    static auto ToRef(const Descriptor& leaf, const auto& make_ref, const std::uint32_t channel_base) {
        return detail::SelectionInputTraits<S>::ToRef(detail::EntrySelectionOf(leaf), make_ref, channel_base);
    }
};

namespace detail {

template <class ModelT, class S>
Var<typename S::value_type> LowerEntry(ModelT& model, const S& selection) {
    using Result = typename S::value_type;
    static_assert(std::is_copy_constructible_v<Result>, "ToVar の Value はコピー可能である必要があります。");

    const auto in = InternInputs(model, In(selection));
    const char* const label = S::kIsConstant ? "at_const" : "at";
    Var<Result> var = detail::DerivedKeyAccess::GetOrAddDerivedVar<Result>(
        model, detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel(label), in));

    model.GetOrAddInvariant(detail::LibraryLabel(label), in, Out(var), Work(),
                            [](VarAccessor& va, PropagationMode, const auto& inputs, auto& output_refs, const auto&) {
                                const auto& [entry] = inputs;
                                auto& [out_ref] = output_refs;
                                if constexpr (S::kIsOptionalKey) {
                                    const auto view = va.GetValue(entry);
                                    va.SetValue(out_ref, view ? Result(*view) : Result());
                                } else {
                                    va.SetValue(out_ref, va.GetValue(entry));
                                }
                            });

    return var;
}

}  // namespace detail

/**
 * @brief 単一のキーで引いた表の要素を値として実体化する (`ToVar(model, w[k])`)。
 * @note 同じ表とキーの葉を式に載せたとき (`w[k] + 1`) と同じノードになる。
 * @tparam S 単一キーの選択記述子型。値型はコピー可能であること。
 * @param model 不変量ノードを登録するモデル。
 * @param leaf 単一キーの葉。
 * @return 要素の値 (optional キーなら optional) を保持する変数。
 * @invariant 出力変数 = w[k] (キーが nullopt なら nullopt)。
 * @throws nacre::util::Exception 全構築でキーが表の範囲外の場合。差分の伝播では Debug ビルドだけが検査する。
 * @complexity 評価 O(1) (値のコピー 1 回)。
 */
template <class S>
Var<typename S::value_type> ToVar(Model& model, const EntryLeaf<S>& leaf) {
    return detail::LowerEntry(model, detail::EntrySelectionOf(leaf));
}

}  // namespace nacre::cbls

#include "nacre/cbls/detail/container_role.h"

#endif  // NACRE_CBLS_SELECT_H
