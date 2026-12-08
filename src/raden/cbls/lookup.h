#ifndef RADEN_CBLS_LOOKUP_H
#define RADEN_CBLS_LOOKUP_H

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "raden/cbls/detail/aux_table_role.h"
#include "raden/cbls/detail/derived_key_access.h"
#include "raden/cbls/detail/first_match_index.h"
#include "raden/cbls/detail/zip_array.h"
#include "raden/cbls/model.h"
#include "raden/cbls/select.h"
#include "raden/cbls/var_expr.h"
#include "raden/util/exception.h"
#include "raden/util/id_vector.h"
#include "raden/util/traits.h"

namespace raden::cbls {

namespace detail {

template <class X, class Unused>
struct MatchColumnOf {
    static constexpr bool kValid = false;
    using elem_type = void;
    using row_type = void;
};
template <raden::util::StrongIdType Row, class Cell, class Unused>
struct MatchColumnOf<raden::util::IdVector<Row, Cell>, Unused> {
    static constexpr bool kValid = !raden::util::IsIdVectorV<Cell> && !IsVarLikeV<Cell>;
    using elem_type = Cell;
    using row_type = Row;
};

template <class X>
using MatchColumnArg = AuxTableArg<X, MatchColumnOf, void>;

template <class X>
using MatchColumnRawT =
    std::conditional_t<MatchColumnArg<X>::kUnindexed,
                       typename RawTableOr<typename InnerConstArray<std::remove_cvref_t<X>>::type>::type,
                       typename MatchColumnArg<X>::raw_table>;

template <class X>
concept MatchColumnFor = AuxTableFor<X, MatchColumnOf, void>;

struct NoMatchLookup {};

template <ExprOp Op, class Input, raden::util::StrongIdType Row, class Cell, class Lookup = NoMatchLookup>
    requires MatchComparisonOp<Op>
struct MatchCondition {
    static constexpr ExprOp kOp = Op;
    static constexpr bool kBound = !std::is_same_v<Lookup, NoMatchLookup>;
    using input_type = Input;
    using row_type = Row;
    using cell_type = Cell;
    using column_type = std::conditional_t<kBound, Lookup, ConstArray<Row, Cell>>;
    using value_type = MatchValueT<Cell>;

    Input input;
    column_type column;
};

template <class X>
struct IsMatchCondition : std::false_type {};
template <ExprOp Op, class Input, class Row, class Cell, class Lookup>
struct IsMatchCondition<MatchCondition<Op, Input, Row, Cell, Lookup>> : std::true_type {};

template <class X>
struct MatchScalarInputValue {
    using type = void;
};
template <class T>
struct MatchScalarInputValue<Var<T>> {
    using type = T;
};
template <ScalarExpr E>
struct MatchScalarInputValue<E> {
    using type = typename E::value_type;
};
template <class T>
struct MatchScalarInputValue<Const<T>> {
    using type = T;
};

template <class X, class V>
concept MatchScalarInput = SameUnwrappedValueType<typename MatchScalarInputValue<std::remove_cvref_t<X>>::type, V>;

template <class U, class V>
concept MatchLiteralInput = !ExprSide<U> && !InputDescriptor<std::remove_cvref_t<U>> &&
                            !raden::util::IsIdVectorV<std::remove_cvref_t<U>> && SameUnwrappedValueType<U, V>;

template <class X>
struct MatchArrayInputValue {
    using type = void;
};
template <IndexedExpr E>
struct MatchArrayInputValue<E> {
    using type = typename E::value_type;
};

template <class X, class V>
concept MatchArrayInput = SameUnwrappedValueType<typename MatchArrayInputValue<std::remove_cvref_t<X>>::type, V>;

template <class X, class V>
concept MatchInput = MatchScalarInput<X, V> || MatchLiteralInput<X, V> || MatchArrayInput<X, V>;

template <class Input>
inline constexpr bool kIsArrayMatchInput = !std::is_void_v<typename MatchArrayInputValue<Input>::type>;

template <ExprOp Op, raden::util::StrongIdType Row, class Cell, class Input, class Column>
auto MakeMatchCondition(const Input& input, const Column& column) {
    using V = MatchValueT<Cell>;
    using Lookup = std::conditional_t<IsConstArrayV<Column>, NoMatchLookup, Column>;
    const auto make = [&column]<class Leaf>(Leaf leaf) {
        return MatchCondition<Op, Leaf, Row, Cell, Lookup>{std::move(leaf), column};
    };
    if constexpr (MatchLiteralInput<Input, V>) {
        return make(MakeConstLeafAs<V>(input));
    } else if constexpr (IsConstV<Input>) {
        const ModelId column_model_id = [&column] {
            if constexpr (IsConstArrayV<Column>) {
                return column.GetModelId();
            } else {
                return column.array.GetModelId();
            }
        }();
        CheckIssued(Issuer::Of(column_model_id), "FirstMatch の条件の列", detail::IssuedKind::Array);
        CheckIssuer(Issuer::Of(input.GetModelId()), column_model_id, "FirstMatch の条件の入力の定数",
                    detail::IssuedKind::Const);
        return make(WrapOperand(input));
    } else {
        return make(input);
    }
}

template <class... Conds>
std::string MatchOpsKey() {
    std::string ops;
    ((ops.append(ExprOpToString(Conds::kOp)).push_back(','), ...));
    return ops;
}

template <class... Conds>
struct FirstMatchTraits {
    using Row = typename std::tuple_element_t<0, std::tuple<Conds...>>::row_type;
    static_assert((std::same_as<typename Conds::row_type, Row> && ...),
                  "FirstMatch の条件の列は全て同じ行のキー型でなければなりません。");
    using Index = FirstMatchIndex<Row, MatchColumnIndex<Conds::kOp, typename Conds::value_type>...>;

    template <class Columns>
    static std::shared_ptr<const Index> BuildIndex(const Columns& columns) {
        return BuildIndexImpl(columns, std::index_sequence_for<Conds...>{});
    }
    template <class Columns, std::size_t... I>
    static std::shared_ptr<const Index> BuildIndexImpl(const Columns& columns, std::index_sequence<I...>) {
        return std::make_shared<const Index>(
            MatchColumnIndex<Conds::kOp, typename Conds::value_type>(*std::get<I>(columns).value)...);
    }
};

template <class Input>
std::optional<std::size_t> MatchArraySize(const Input& input) {
    if constexpr (IndexedExpr<Input>) {
        return ArraySize(input);
    } else {
        return std::nullopt;
    }
}

template <class... Conds>
std::optional<std::size_t> CheckMatchArrays(const Conds&... conds) {
    const std::array<std::optional<std::size_t>, sizeof...(Conds)> sizes{MatchArraySize(conds.input)...};
    std::optional<std::size_t> expected;
    for (const std::optional<std::size_t>& size : sizes) {
        if (!size.has_value()) continue;
        if (expected.has_value() && *expected != *size) [[unlikely]] {
            throw raden::util::Exception("FirstMatch の条件の入力の配列の大きさが一致しません。");
        }
        expected = size;
    }
    return expected;
}

template <class Index>
struct FirstMatchNode {
    template <class Refs>
    static auto Evaluate(const Index& index, const VarAccessor& va, const Refs& refs) {
        return EvaluateImpl(index, va, refs, std::make_index_sequence<std::tuple_size_v<Refs>>{});
    }
    template <class Refs, std::size_t... I>
    static auto EvaluateImpl(const Index& index, const VarAccessor& va, const Refs& refs, std::index_sequence<I...>) {
        return index(va.GetValue(std::get<I>(refs))...);
    }
};

template <class Index>
struct FirstMatchKernel {
    std::shared_ptr<const Index> index;

    template <class... Inputs>
    auto operator()(const Inputs&... inputs) const noexcept(!raden::kIsDebug) {
        return (*index)(inputs...);
    }
};

template <class Row, class In, class BuildKernel>
Var<std::optional<Row>> RegisterFirstMatchNode(Model& model, const In& in, const InvariantKey& key,
                                               const BuildKernel& build_kernel) {
    if (detail::DerivedKeyAccess::HasVar<std::optional<Row>>(model, key))
        return detail::DerivedKeyAccess::GetOrAddDerivedVar<std::optional<Row>>(model, key);

    using Kernel = std::invoke_result_t<const BuildKernel&>;
    Kernel kernel = build_kernel();
    const Var<std::optional<Row>> out = detail::DerivedKeyAccess::GetOrAddDerivedVar<std::optional<Row>>(model, key);
    model.GetOrAddInvariant(
        detail::LibraryLabel("first_match"), in, Out(out), Work(),
        [kernel = std::move(kernel)](VarAccessor& va, PropagationMode, const auto& refs, auto& outputs, const auto&) {
            auto& [out_ref] = outputs;
            va.SetValue(out_ref, FirstMatchNode<Kernel>::Evaluate(kernel, va, refs));
        });
    return out;
}

template <class Columns, class... Conds>
Var<std::optional<typename FirstMatchTraits<Conds...>::Row>> RegisterFirstMatchColumns(Model& model,
                                                                                       const Columns& columns,
                                                                                       const Conds&... conds) {
    using Traits = FirstMatchTraits<Conds...>;
    using Row = typename Traits::Row;
    using Index = typename Traits::Index;

    const auto in = InternInputs(model, In(conds.input...));
    const std::string ops = MatchOpsKey<Conds...>();
    const InvariantKey key = std::apply(
        [&](const auto&... column) {
            return detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("first_match"), in, ops, column.id...);
        },
        columns);
    return RegisterFirstMatchNode<Row>(model, in, key,
                                       [&columns] { return FirstMatchKernel<Index>{Traits::BuildIndex(columns)}; });
}

template <class... Conds>
Var<std::optional<typename FirstMatchTraits<Conds...>::Row>> RegisterFirstMatch(Model& model, const Conds&... conds) {
    return RegisterFirstMatchColumns(model, std::make_tuple(InternedTable(model, conds.column)...), conds...);
}

template <class Traits, class Columns>
struct FirstMatchZipSpec {
    std::string ops;
    Columns columns;

    auto KeyParams() const {
        return std::apply([this](const auto&... column) { return std::make_tuple(ops, column.id...); }, columns);
    }
    FirstMatchKernel<typename Traits::Index> Build() const { return {Traits::BuildIndex(columns)}; }
};

template <class X>
struct IsMatchConstLeaf : std::false_type {};
template <class V>
struct IsMatchConstLeaf<ConstLeaf<V>> : std::true_type {};

template <class Input>
decltype(auto) MatchZipOperand(const Input& input) {
    if constexpr (IsMatchConstLeaf<Input>::value) {
        return typename Input::value_type{LeafValueOf(input)};
    } else {
        return (input);
    }
}

template <class Columns, class... Conds>
auto RegisterFirstMatchArrayColumns(Model& model, Columns columns, const Conds&... conds) {
    const FirstMatchZipSpec<FirstMatchTraits<Conds...>, Columns> spec{MatchOpsKey<Conds...>(), std::move(columns)};
    return ZipArrayWith(model, "first_match", spec, MatchZipOperand(conds.input)...);
}

template <class... Conds>
auto RegisterFirstMatchArray(Model& model, const Conds&... conds) {
    static_assert(!(Conds::kBound || ...), "表を選ぶ列は RegisterFirstMatchTables で登録する。");

    auto columns = std::make_tuple(InternedTable(model, conds.column)...);
    CheckMatchArrays(conds...);
    return RegisterFirstMatchArrayColumns(model, std::move(columns), conds...);
}

template <class X>
inline constexpr bool kMatchArrayKeyV = IsEachV<X> || IndexedExpr<X>;

template <class X>
inline constexpr bool kMatchConstKeyV = raden::util::StrongIdType<X>;

template <class X, class AxisK>
concept MatchTableKey = IsEachV<X> || std::same_as<X, AxisK> || std::same_as<X, Var<AxisK>> ||
                        (IndexedExpr<X> && std::same_as<typename X::value_type, AxisK>);

template <class Lookup>
inline constexpr bool kMatchTableKeysV = true;
template <class A, class... Keys>
inline constexpr bool kMatchTableKeysV<ArrayLookup<A, Keys...>> = []<std::size_t... I>(std::index_sequence<I...>) {
    return (MatchTableKey<std::remove_cvref_t<Keys>, AxisKeyT<A, I>> && ...);
}(std::index_sequence_for<Keys...>{});

template <class Cond>
inline constexpr std::size_t kMatchOperandKeyCount = 0;
template <class Cond>
    requires Cond::kBound
inline constexpr std::size_t kMatchOperandKeyCount<Cond> = []<class... Keys>(std::type_identity<std::tuple<Keys...>>) {
    return (std::size_t{0} + ... + (kMatchConstKeyV<std::remove_cvref_t<Keys>> ? 0 : 1));
}(std::type_identity<decltype(std::declval<const typename Cond::column_type&>().keys)>{});

template <class Cond>
inline constexpr bool kMatchArrayTableV = false;
template <class Cond>
    requires Cond::kBound
inline constexpr bool kMatchArrayTableV<Cond> = []<class... Keys>(std::type_identity<std::tuple<Keys...>>) {
    return (kMatchArrayKeyV<std::remove_cvref_t<Keys>> || ...);
}(std::type_identity<decltype(std::declval<const typename Cond::column_type&>().keys)>{});

template <class Table, std::size_t N>
struct MatchTableRows {
    std::vector<InternedConstant<Table>> rows;
    std::size_t base = 0;
    std::array<std::size_t, N> strides{};
    std::array<std::size_t, N> extents{};

    bool Uniform() const {
        if (rows.empty()) return false;
        for (const auto& row : rows) {
            if (row.id != rows.front().id) return false;
        }
        return true;
    }
};

template <class ColumnIndex, std::size_t N>
struct MatchTableColumns {
    static constexpr std::size_t kKeys = N;
    using Index = ColumnIndex;
    ColumnIndex index;
    std::vector<typename ColumnIndex::Table> tables;
    std::size_t base = 0;
    std::array<std::size_t, N> strides{};
    std::array<std::size_t, N> extents{};

    template <std::size_t J, class KeyValue>
    std::size_t Offset(const KeyValue& key) const noexcept(!raden::kIsDebug) {
        const std::size_t key_index = key.ToIndex();
        if constexpr (raden::kIsDebug) {
            if (!(key_index < extents[J])) [[unlikely]] {
                throw raden::util::Exception("FirstMatch の条件の列を選ぶキーが表の数の範囲外です。");
            }
        }
        return key_index * strides[J];
    }
};

template <class Row, bool kSharedInputs, class... Columns>
class FirstMatchTablesKernel {
   public:
    using ColumnsTuple = std::tuple<Columns...>;

    struct MemoEntry {
        std::uint32_t generation = 0;
        std::optional<Row> result;
    };
    struct GroupMemo {
        std::uint32_t generation = 0;
        std::vector<MemoEntry> entries;
    };
    using work_types = std::conditional_t<kSharedInputs, std::tuple<GroupMemo>, std::tuple<>>;

    explicit FirstMatchTablesKernel(ColumnsTuple columns) : columns_(std::move(columns)) {
        std::size_t product = 1;
        std::size_t index = 0;
        const auto take = [&](const auto& column) {
            group_weights_[index++] = product;
            const std::size_t count = column.tables.size();
            product = count != 0 && product > std::numeric_limits<std::size_t>::max() / count
                          ? std::numeric_limits<std::size_t>::max()
                          : product * count;
        };
        std::apply([&](const auto&... column) { (take(column), ...); }, columns_);
        groups_ = product;
    }

    const ColumnsTuple& ColumnIndexes() const noexcept { return columns_; }
    std::size_t Groups() const noexcept { return groups_; }
    const std::array<std::size_t, sizeof...(Columns)>& GroupWeights() const noexcept { return group_weights_; }

    bool MemoizesGroups(const std::size_t positions) const noexcept { return kSharedInputs && groups_ < positions; }

    template <class WorkRefs>
    GroupMemo* BeginFullWrite(VarAccessor& va, const WorkRefs& works, const std::size_t positions) const {
        if (!MemoizesGroups(positions)) return nullptr;
        GroupMemo& memo = va.MutateValue(std::get<0>(works));
        if (memo.entries.size() != groups_) memo.entries.assign(groups_, MemoEntry{});
        if (++memo.generation == 0) {
            for (MemoEntry& entry : memo.entries) entry.generation = 0;
            memo.generation = 1;
        }
        return &memo;
    }

    template <class... Args>
    std::optional<Row> EvaluateInFullWrite(GroupMemo& memo, const Args&... args) const noexcept(!raden::kIsDebug) {
        const std::size_t group = GroupOf(std::forward_as_tuple(args...), std::index_sequence_for<Columns...>{});
        MemoEntry& entry = memo.entries[group];
        if (entry.generation == memo.generation) return entry.result;
        entry.generation = memo.generation;
        entry.result = (*this)(args...);
        return entry.result;
    }

    template <class... Args>
    std::optional<Row> operator()(const Args&... args) const noexcept(!raden::kIsDebug) {
        return Evaluate(std::forward_as_tuple(args...), std::index_sequence_for<Columns...>{});
    }

   private:
    static constexpr std::array<std::size_t, sizeof...(Columns)> kOffsets = [] {
        std::array<std::size_t, sizeof...(Columns)> offsets{};
        std::size_t next = 0;
        std::size_t index = 0;
        ((offsets[index++] = next, next += Columns::kKeys + 1), ...);
        return offsets;
    }();

    template <class Args, std::size_t... I>
    std::optional<Row> Evaluate(const Args& args, std::index_sequence<I...>) const noexcept(!raden::kIsDebug) {
        const std::array<MatchRows, sizeof...(Columns)> rows{RowsOf<I>(args)...};
        const std::optional<std::size_t> hit = FirstSetBitOfAnd(rows, std::get<0>(columns_).index.Words());
        if (!hit.has_value()) return std::nullopt;
        return Row(*hit);
    }
    template <std::size_t I, class Args>
    MatchRows RowsOf(const Args& args) const noexcept(!raden::kIsDebug) {
        const auto& column = std::get<I>(columns_);
        using Column = std::remove_cvref_t<decltype(column)>;
        return column.index.RowsFor(column.tables[RowNumber<I>(args)], std::get<kOffsets[I] + Column::kKeys>(args));
    }
    template <std::size_t I, class Args>
    std::size_t RowNumber(const Args& args) const noexcept(!raden::kIsDebug) {
        const auto& column = std::get<I>(columns_);
        using Column = std::remove_cvref_t<decltype(column)>;
        return RowOf<kOffsets[I]>(column, args, std::make_index_sequence<Column::kKeys>{});
    }
    template <class Args, std::size_t... I>
    std::size_t GroupOf(const Args& args, std::index_sequence<I...>) const noexcept(!raden::kIsDebug) {
        return (std::size_t{0} + ... + (RowNumber<I>(args) * group_weights_[I]));
    }
    template <std::size_t Offset, class Column, class Args, std::size_t... J>
    static std::size_t RowOf(const Column& column, const Args& args,
                             std::index_sequence<J...>) noexcept(!raden::kIsDebug) {
        return (column.base + ... + column.template Offset<J>(std::get<Offset + J>(args)));
    }

    ColumnsTuple columns_;
    std::size_t groups_ = 0;
    std::array<std::size_t, sizeof...(Columns)> group_weights_{};
};

template <class Row, class... Conds>
struct FirstMatchTablesSpec {
    using Rows =
        std::tuple<MatchTableRows<raden::util::IdVector<typename Conds::row_type, typename Conds::cell_type>,
                                  kMatchOperandKeyCount<Conds>>...>;
    static constexpr bool kSharedInputs = !(kIsArrayMatchInput<typename Conds::input_type> || ...);
    using Kernel = FirstMatchTablesKernel<
        Row, kSharedInputs,
        MatchTableColumns<MatchColumnIndex<Conds::kOp, typename Conds::value_type>, kMatchOperandKeyCount<Conds>>...>;

    std::string identity;
    Rows rows;

    std::tuple<std::string> KeyParams() const { return {identity}; }

    Kernel Build() const { return BuildImpl(std::index_sequence_for<Conds...>{}); }

   private:
    template <std::size_t... I>
    Kernel BuildImpl(std::index_sequence<I...>) const {
        return Kernel(typename Kernel::ColumnsTuple{BuildColumns<I>()...});
    }
    template <std::size_t I>
    auto BuildColumns() const {
        using Column = std::tuple_element_t<I, typename Kernel::ColumnsTuple>;
        using Index = typename Column::Index;
        const auto& source = std::get<I>(rows);
        Column column;
        column.base = source.base;
        column.strides = source.strides;
        column.extents = source.extents;
        std::map<std::uint64_t, typename Index::Table> by_id;
        column.tables.reserve(source.rows.size());
        for (const auto& row : source.rows) {
            const auto it = by_id.find(row.id.ToIndex());
            const typename Index::Table table =
                it != by_id.end() ? it->second
                                  : by_id.emplace(row.id.ToIndex(), column.index.AddTable(*row.value)).first->second;
            column.tables.push_back(table);
        }
        return column;
    }
};

template <class Rows, class Key>
void PlaceMatchKey(Rows& out, const Key& key, const std::size_t weight, const std::size_t extent, std::size_t& next) {
    if constexpr (kMatchConstKeyV<Key>) {
        out.base += key.ToIndex() * weight;
    } else {
        out.strides[next] = weight;
        out.extents[next] = extent;
        ++next;
    }
}
template <class Rows, class Keys, std::size_t N, std::size_t... A>
void PlaceMatchKeys(Rows& out, const Keys& keys, const std::array<std::size_t, N>& weights,
                    const std::array<std::size_t, N>& extents, std::index_sequence<A...>) {
    std::size_t next = 0;
    (PlaceMatchKey(out, std::get<A>(keys), weights[A], extents[A], next), ...);
}

template <class Cond>
auto MatchRowsOf(Model& model, const Cond& cond) {
    using Table = raden::util::IdVector<typename Cond::row_type, typename Cond::cell_type>;
    MatchTableRows<Table, kMatchOperandKeyCount<Cond>> out;
    if constexpr (!Cond::kBound) {
        out.rows.push_back(InternedTable(model, cond.column));
    } else {
        auto part = DecomposeAuxTable(model, cond.column);
        constexpr std::size_t kAxes = std::tuple_size_v<decltype(cond.column.keys)>;
        std::array<std::size_t, kAxes> weights{};
        std::size_t weight = 1;
        for (std::size_t a = kAxes; a-- > 0;) {
            weights[a] = weight;
            weight *= part.extents[a];
        }
        out.rows = std::move(part.rows);
        PlaceMatchKeys(out, cond.column.keys, weights, part.extents, std::make_index_sequence<kAxes>{});
    }
    return out;
}

template <class Rows, std::size_t... I>
std::string MatchTablesIdentity(std::string identity, const Rows& rows, std::index_sequence<I...>) {
    const auto append = [&identity](const auto& source) {
        identity.push_back('|');
        identity.append(std::to_string(source.base)).push_back(':');
        for (const std::size_t stride : source.strides) identity.append(std::to_string(stride)).push_back(',');
        identity.push_back(':');
        for (const auto& row : source.rows) identity.append(std::to_string(row.id.ToIndex())).push_back(',');
    };
    (append(std::get<I>(rows)), ...);
    return identity;
}

template <class Key>
auto MatchKeyOperands(Model& model, const Key& key) {
    if constexpr (kMatchConstKeyV<Key>) {
        return std::tuple<>{};
    } else if constexpr (IsEachV<Key>) {
        using K = typename Key::key_type;
        raden::util::IdVector<K, K> ids;
        ids.reserve(key.size());
        for (const K k : raden::util::KeyRange<K>(key.size())) ids.push_back(k);
        return std::make_tuple(model.InternConstant(std::move(ids)));
    } else {
        return std::make_tuple(key);
    }
}

template <bool kZip, class Cond>
auto MatchTableOperands(Model& model, const Cond& cond) {
    const auto input = [&cond] {
        if constexpr (kZip) {
            return std::make_tuple(MatchZipOperand(cond.input));
        } else {
            return std::make_tuple(cond.input);
        }
    }();
    if constexpr (!Cond::kBound) {
        return input;
    } else {
        return std::apply([&](const auto&... keys) { return std::tuple_cat(MatchKeyOperands(model, keys)..., input); },
                          cond.column.keys);
    }
}

template <class Rows, std::size_t... I, class... Conds>
auto RegisterSharedEquivalent(Model& model, const Rows& rows, std::index_sequence<I...>, const Conds&... conds) {
    auto columns = std::make_tuple(std::get<I>(rows).rows.front()...);
    if constexpr ((kIsArrayMatchInput<typename Conds::input_type> || ...)) {
        return RegisterFirstMatchArrayColumns(model, std::move(columns), conds...);
    } else {
        return RegisterFirstMatchColumns(model, columns, conds...);
    }
}

template <class Row, class Spec, class Operands>
Var<std::optional<Row>> RegisterFirstMatchTablesScalar(Model& model, const Spec& spec, const Operands& operands) {
    const auto in = std::apply([&model](const auto&... xs) { return InternInputs(model, In(xs...)); }, operands);
    const InvariantKey key =
        detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("first_match"), in, spec.identity);
    return RegisterFirstMatchNode<Row>(model, in, key, [&spec] { return spec.Build(); });
}

template <class... Conds>
auto RegisterFirstMatchTables(Model& model, const Conds&... conds) {
    using Row = typename FirstMatchTraits<Conds...>::Row;
    using Spec = FirstMatchTablesSpec<Row, Conds...>;
    constexpr bool kArrayInput = (kIsArrayMatchInput<typename Conds::input_type> || ...);
    constexpr bool kArrayTable = (kMatchArrayTableV<Conds> || ...);

    typename Spec::Rows rows{MatchRowsOf(model, conds)...};
    CheckMatchArrays(conds...);

    if constexpr (kArrayInput || !kArrayTable) {
        const bool uniform = std::apply([](const auto&... source) { return (source.Uniform() && ...); }, rows);
        if (uniform) return RegisterSharedEquivalent(model, rows, std::index_sequence_for<Conds...>{}, conds...);
    }
    std::string identity = MatchTablesIdentity(MatchOpsKey<Conds...>(), rows, std::index_sequence_for<Conds...>{});
    const Spec spec{std::move(identity), std::move(rows)};
    if constexpr (kArrayInput || kArrayTable) {
        return std::apply([&](const auto&... ops) { return ZipArrayWith(model, "first_match", spec, ops...); },
                          std::tuple_cat(MatchTableOperands<true>(model, conds)...));
    } else {
        return RegisterFirstMatchTablesScalar<Row>(model, spec,
                                                   std::tuple_cat(MatchTableOperands<false>(model, conds)...));
    }
}

}  // namespace detail

/**
 * @brief `FirstMatch` の条件「入力 Op 列のセル」を作る。
 * @tparam Op 比較演算子 (`ExprOp::Eq` / `Ne` / `Lt` / `Gt` / `Le` / `Ge`)。
 * @tparam Input 入力の型 (変数・定数 `Const<V>` (固定した変数と同じ読み)・スカラー式 (単一のキーで引いた表の要素
 *   `w[k]` を含む)・定数の値・添字付きの式。値型は列の値型 V か `std::optional<V>`)。
 * @tparam Column 列の型 (セル型は `V` / `std::optional<V>` (nullopt はワイルドカード) / `std::set<V>` (IN) /
 *   `std::optional<std::set<V>>`。V は全順序を持つ値型: スカラー・StrongId 等)。
 * @param input 入力。
 * @param column 条件の列 (上の行ほど優先)。共有 1 枚の列 `ConstArray<Row,
 * Cell>`、または列の表を並べた入れ子の定数配列を 添字 (`columns[t]`)・定数の配列 (`columns[ca[t]]`)・変数の配列
 * (`columns[kind[t]]`)・キー変数 (`columns[k]`)・ 定数のキーのいずれかで引いた形 (軸ごとに混ぜてよい)。添字なしの入れ子
 * (`columns`) は static_assert で止まる。
 * @return 条件 (列は定数配列と実体を共有する)。
 * @throws raden::util::Exception 定数の入力が非有限の場合。
 */
template <ExprOp Op, class Input, class Column>
    requires detail::MatchComparisonOp<Op> && detail::MatchColumnFor<Column> &&
             detail::MatchInput<
                 Input,
                 detail::MatchValueT<typename detail::MatchColumnOf<detail::MatchColumnRawT<Column>, void>::elem_type>>
auto Where(const Input& input, const Column& column) {
    using Arg = detail::MatchColumnArg<Column>;
    using Raw = detail::MatchColumnRawT<Column>;
    using Row = typename detail::MatchColumnOf<Raw, void>::row_type;
    using Cell = typename detail::MatchColumnOf<Raw, void>::elem_type;
    static_assert(
        !Arg::kUnindexed,
        "要素ごとの条件の列は添字で引いて渡してください (Where<Op>(input, columns[t])。"
        "t = model.Each<Key>())。種類で選ぶなら columns[kind[t]]、キー変数で選ぶなら columns[k] と書けます。");
    if constexpr (Arg::kUnindexed) {
        return;
    } else if constexpr (Arg::kShared) {
        return detail::MakeMatchCondition<Op, Row, Cell>(input, column);
    } else {
        static_assert(
            detail::kMatchTableKeysV<Column>,
            "条件の列の表を選ぶキーは、添字・定数のキー・キー変数・キーの添字付きの式で、値型は表の軸のキー型 "
            "(「無」を取らない) です。");
        return detail::MakeMatchCondition<Op, Row, Cell>(input, column);
    }
}

/**
 * @brief マスタ検索: 定数の表を上の行から検索し、最初に全条件を満たす行を返す不変量ノードを登録する。
 *        条件は `Where<ExprOp::Ge>(age, min_age)` (age >= min_age[r]) の形で、全条件の AND
 * で行を選ぶ。結果の列は返った行で 引く (結果列を定数配列 fee にして `ToVar(model, fee[row])`。非合致なら nullopt)。
 *        セルは値 `V`・ワイルドカード付き `std::optional<V>` (nullopt のセルは常に合致)・値の集合 (IN) `std::set<V>`
 *        (`==` はいずれかと等しい、`!=` はどれとも等しくない。空の集合は `==` で何にも合致しない)。nullopt の入力は
 *        その列ではワイルドカードの行だけに合致する (式の `ValueOr(比較, false)` と同じ結果)。入力が 1
 * つでも添字付きの式
 *        (`age[t]`) なら、キーごとに検索した行の配列を 1 ノードで返す配列版になる (スカラーの入力は全キーへ
 *        ブロードキャストし、結果の列は `fee[rows[t]]` の添字付きの式で引く)。列を表の選択で与える条件 (`columns[t]`
 *        など) を含む場合も 1 ノードで、位置ごとに表を選ぶキー (添字・キーの添字付きの式)
 * があれば配列版、キー変数だけなら 単一の結果になる。同一の条件で複数回呼ぶと既存の変数を返す。
 * @tparam Conds 条件の型の並び (`Where` で作る)。
 * @param model 不変量ノードを登録するモデル。
 * @param conds 条件 (1 つ以上。全ての列は同じ行のキー型で同じ行数)。
 * @return 最初に合致した行を保持する変数 (配列版はキーごとの変数配列 `VarArray<Key,
 *   std::optional<Row>>`)。合致する行が無ければ nullopt。
 * @pre model が未コンパイルであること。
 * @throws raden::util::Exception 列の定数配列が別モデルで発行した配列か既定構築した未発行の配列、
 *   添字付きの式のサイズが一致しない、表を選ぶ定数のキー (定数の配列の値を含む) が表の数の範囲外、または添字付きの
 *   式の束縛検査に失敗した場合 (いずれも入力を変数に実体化する前に検査し、ノードや変数を残さない。添字付きの式の
 *   束縛検査のうちサイズ以外は実体化の後になりうる)。Debug
 *   ビルドでは評価時に浮動小数の入力が非有限の場合と、表を選ぶ変数のキーが表の数の範囲外の場合。
 * @complexity 登録 O(C × (R log D + D × W))、1 キーの評価 O(C log D + C × 最初に合致した行までの語数) (C は条件の
 *   数、R は行数、D は列の相異値の数、W = ⌈R / 64⌉)。配列版は初回 O(N × 1 キーの評価)、差分更新 O(書かれたキーの数
 *   × 1 キーの評価) (ブロードキャストの入力・キー変数の変化は O(N × 1 キーの評価)。表の組ごとに 1 回検索する
 *   場合は O(N + 表の組の数 × 1 キーの評価))。表を選ぶ列を含む場合、登録は
 *   条件 i の相異なる表の数 G_i の和の分 (O(Σ_i G_i × (R log D + D × W)) と表の走査 O(Σ_i |表_i|))。
 *   想定規模は表の行数 R = 1〜10⁴ (典型 10³)、条件の数 C = 1〜10 (典型 2)、列の相異値の数 D = 1〜R (典型 10〜10²)、
 *   配列の大きさ N = 10〜10⁵ (典型 10³)、書かれたキーの数 1〜N (典型は数件、伝播の下流では多数)、
 *   相異なる表の数 G_i = 1〜min(N, 10⁴) (典型 10〜10²、下の範囲に限る)。
 * @note 索引のメモリは列あたり約 D × R / 8 バイト (R = D = 10⁴ で 12.5MB)。表を選ぶ列を含む場合は条件ごとの相異なる
 *   表の数の和 Σ_i G_i 倍で、Σ_i G_i × D × R ≤ 3 × 10¹⁰ (索引 4 GB) の範囲に限る (R = D = 10⁴ なら Σ_i G_i は 300
 *   まで)。範囲を超えて 1 条件の索引の記録が 2³² 語を超えると、登録時に送出する。
 */
template <class... Conds>
    requires(sizeof...(Conds) > 0 && (detail::IsMatchCondition<Conds>::value && ...))
auto FirstMatch(Model& model, const Conds&... conds) {
    if constexpr ((Conds::kBound || ...)) {
        return detail::RegisterFirstMatchTables(model, conds...);
    } else if constexpr ((detail::kIsArrayMatchInput<typename Conds::input_type> || ...)) {
        return detail::RegisterFirstMatchArray(model, conds...);
    } else {
        return detail::RegisterFirstMatch(model, conds...);
    }
}

}  // namespace raden::cbls

#endif  // RADEN_CBLS_LOOKUP_H
