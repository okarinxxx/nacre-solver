#ifndef RADEN_AUDIT_INPUT_H
#define RADEN_AUDIT_INPUT_H

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "raden/audit/detail/node.h"
#include "raden/audit/expr.h"
#include "raden/data/record.h"
#include "raden/util/id_vector.h"
#include "raden/util/interval.h"
#include "raden/util/strong_id.h"
#include "raden/util/traits.h"
#include "raden/util/type_id.h"

namespace raden::audit {

namespace detail {

template <class V>
concept ScalarInputElement =
    std::same_as<V, bool> || util::StrongIdType<V> || LosslessInteger<V> || LosslessFloating<V>;

template <class V>
struct IsOptionalInput : std::false_type {};

template <ScalarInputElement W>
struct IsOptionalInput<std::optional<W>> : std::true_type {
    using Element = W;
};

template <class V>
struct IsIntervalInput : std::false_type {};

template <class E>
    requires(LosslessInteger<E> || LosslessFloating<E>)
struct IsIntervalInput<util::Interval<E>> : std::true_type {
    using Element = E;
};

template <class V>
concept InputElement = ScalarInputElement<V> || IsOptionalInput<V>::value || IsIntervalInput<V>::value;

template <class V>
struct IsKeyVector : std::false_type {};

template <util::StrongIdType K>
struct IsKeyVector<std::vector<K>> : std::true_type {
    using Key = K;
};

template <ScalarInputElement V>
using ScalarInputValue = std::conditional_t<std::same_as<V, bool> || util::StrongIdType<V>, V,
                                            std::conditional_t<std::is_integral_v<V>, std::int64_t, double>>;

template <InputElement V>
auto InputExprValueOf() {
    if constexpr (IsOptionalInput<V>::value) {
        return std::optional<ScalarInputValue<typename IsOptionalInput<V>::Element>>{};
    } else if constexpr (IsIntervalInput<V>::value) {
        return util::Interval<ScalarInputValue<typename IsIntervalInput<V>::Element>>{};
    } else {
        return ScalarInputValue<V>{};
    }
}

template <InputElement V>
using InputExprValue = decltype(InputExprValueOf<V>());

template <class V, bool = InputElement<V>>
struct InputExprValueOr {
    using type = bool;
};

template <class V>
struct InputExprValueOr<V, true> {
    using type = InputExprValue<V>;
};

template <InputElement V>
Value ToValue(const V& value) {
    if constexpr (IsOptionalInput<V>::value) {
        if (!value.has_value()) {
            return NoValue{};
        }
        return ToValue<typename IsOptionalInput<V>::Element>(*value);
    } else if constexpr (IsIntervalInput<V>::value) {
        using T = ScalarInputValue<typename IsIntervalInput<V>::Element>;
        return util::Interval<T>{static_cast<T>(value.start), static_cast<T>(value.end)};
    } else {
        using T = ScalarInputValue<V>;
        if constexpr (util::StrongIdType<T>) {
            return KeyValue{util::TypeIdOf<T>(), value.ToIndex()};
        } else {
            return static_cast<T>(value);
        }
    }
}

template <ExprValue T>
Expr<T> MakeRead(const std::shared_ptr<const InputSource>& source, std::vector<std::shared_ptr<const Node>> indices) {
    return ExprAccess::Make<T>(std::make_shared<const Node>(Node{.op = Op::Read,
                                                                 .kind = KindOf<T>(),
                                                                 .key_type = KeyTypeOf<T>(),
                                                                 .children = std::move(indices),
                                                                 .input = source}));
}

struct InputAccess;

}  // namespace detail

template <util::StrongIdType K1, util::StrongIdType K2, ExprValue T>
class InputArray2;

/**
 * @brief `Input` が作り、利用者のデータへの参照と表示名を持つ。
 * @pre 参照するデータは、検算 (`Checker::Check`) を終えるまで生きていること。
 */
template <util::StrongIdType K, ExprValue T>
class InputArray {
   public:
    /**
     * @brief キーの式で要素を読む式を返す。
     * @return キーが範囲外なら、評価で「評価できない」になる。
     */
    template <detail::Operand X>
        requires std::same_as<detail::OperandValue<X>, K>
    Expr<T> operator[](const X& key) const {
        return detail::MakeRead<T>(source_, {detail::NodeOfOperand(key)});
    }

   private:
    friend struct detail::InputAccess;

    explicit InputArray(std::shared_ptr<const detail::InputSource> source) noexcept : source_(std::move(source)) {}

    std::shared_ptr<const detail::InputSource> source_;
};

template <util::StrongIdType K2, ExprValue T>
class InputRow {
   public:
    /**
     * @brief 2 次元目のキーの式で要素を読む式を返す。
     * @return どちらかのキーが範囲外なら、評価で「評価できない」になる。
     */
    template <detail::Operand X>
        requires std::same_as<detail::OperandValue<X>, K2>
    Expr<T> operator[](const X& key) const {
        return detail::MakeRead<T>(source_, {first_, detail::NodeOfOperand(key)});
    }

   private:
    template <util::StrongIdType, util::StrongIdType, ExprValue>
    friend class InputArray2;

    InputRow(std::shared_ptr<const detail::InputSource> source, std::shared_ptr<const detail::Node> first) noexcept
        : source_(std::move(source)), first_(std::move(first)) {}

    std::shared_ptr<const detail::InputSource> source_;
    std::shared_ptr<const detail::Node> first_;
};

/**
 * @brief `Input` が作り、利用者のデータへの参照と表示名を持つ。内側の長さは行ごとに違ってよい。
 * @pre 参照するデータは、検算 (`Checker::Check`) を終えるまで生きていること。
 */
template <util::StrongIdType K1, util::StrongIdType K2, ExprValue T>
class InputArray2 {
   public:
    template <detail::Operand X>
        requires std::same_as<detail::OperandValue<X>, K1>
    InputRow<K2, T> operator[](const X& key) const {
        return InputRow<K2, T>(source_, detail::NodeOfOperand(key));
    }

   private:
    friend struct detail::InputAccess;

    explicit InputArray2(std::shared_ptr<const detail::InputSource> source) noexcept : source_(std::move(source)) {}

    std::shared_ptr<const detail::InputSource> source_;
};

namespace detail {

struct InputAccess {
    template <util::StrongIdType K, ExprValue T>
    static InputArray<K, T> MakeArray(std::shared_ptr<const InputSource> source) noexcept {
        return InputArray<K, T>(std::move(source));
    }

    template <util::StrongIdType K1, util::StrongIdType K2, ExprValue T>
    static InputArray2<K1, K2, T> MakeArray2(std::shared_ptr<const InputSource> source) noexcept {
        return InputArray2<K1, K2, T>(std::move(source));
    }
};

}  // namespace detail

/**
 * @brief 利用者のデータを、表示名を付けて検算の入力にする。要素の型は、bool は bool、キーはキー、整数は
 *        `std::int64_t`、浮動小数は `double` の式に揃う。要素が `util::IdVector` なら 2 次元の入力になる。
 *        要素が `std::optional<V>` なら、値の無いことがある入力 (`Expr<std::optional<T>>`) になり、`HasValue`・
 *        `ValueOf`・`ValueOr` で読む。要素が `std::vector<K>` (K はキー) なら、群ごとの並び (`Expr<List<K>>`) になる。
 *        要素が `util::Interval<E>` (E は int64 か double へ値を変えずに入る数) なら、半開区間 [start, end) の入力
 *        (`Expr<util::Interval<int64_t>>`・`Expr<util::Interval<double>>`) になり、`Start`・`End`・`NoOverlap`・
 *        `Cumulative` で使う。区間の optional は受けない。端が非有限か逆の区間は、読むと評価できない。
 * @param values 検算を終えるまで生きていること。
 */
template <util::StrongIdType K, util::StrongIdType K2, class W>
InputArray2<K, K2, typename detail::InputExprValueOr<W>::type> Input(
    std::string name, const util::IdVector<K, util::IdVector<K2, W>>& values) {
    static_assert(detail::InputElement<W>,
                  "入力の要素の型が未対応です。bool・StrongId・int64 へ値を変えずに入る整数・double へ値を変えずに入る"
                  "浮動小数・それらの util::Interval のどれか (区間以外は std::optional で包んでもよい) にしてください "
                  "(enum・文字型は整数か StrongId へ、uint64 は範囲を確かめて int64 へ直す)。");
    using T = typename detail::InputExprValueOr<W>::type;
    auto source = std::make_shared<const detail::InputSource>(
        detail::InputSource{.name = std::move(name),
                            .key_types = {util::TypeIdOf<K>(), util::TypeIdOf<K2>()},
                            .extent = [&values](std::span<const std::size_t> prefix) -> std::size_t {
                                return prefix.empty() ? values.size() : values[K::FromIndex(prefix[0])].size();
                            },
                            .read = [&values](std::span<const std::size_t> indices) -> detail::Value {
                                return detail::ToValue<W>(values[K::FromIndex(indices[0])][K2::FromIndex(indices[1])]);
                            }});
    return detail::InputAccess::MakeArray2<K, K2, T>(std::move(source));
}

template <util::StrongIdType K, util::StrongIdType E>
InputArray<K, List<E>> Input(std::string name, const util::IdVector<K, std::vector<E>>& values) {
    auto source = std::make_shared<const detail::InputSource>(
        detail::InputSource{.name = std::move(name),
                            .key_types = {util::TypeIdOf<K>()},
                            .extent = [&values](std::span<const std::size_t> prefix) -> std::size_t {
                                return prefix.empty() ? values.size() : values[K::FromIndex(prefix[0])].size();
                            },
                            .read = [&values](std::span<const std::size_t> indices) -> detail::Value {
                                return detail::ToValue<E>(values[K::FromIndex(indices[0])][indices[1]]);
                            }});
    return detail::InputAccess::MakeArray<K, List<E>>(std::move(source));
}

template <util::StrongIdType K, class V>
    requires(!util::IsIdVectorV<V> && !detail::IsKeyVector<V>::value)
InputArray<K, typename detail::InputExprValueOr<V>::type> Input(std::string name, const util::IdVector<K, V>& values) {
    static_assert(
        detail::InputElement<V>,
        "入力の要素の型が未対応です。bool・StrongId・int64 へ値を変えずに入る整数・double へ値を変えずに入る"
        "浮動小数・それらの util::Interval のどれか (区間以外は std::optional で包んでもよい)、またはキーの "
        "std::vector にしてください (enum・文字型は整数か StrongId へ、uint64 は範囲を確かめて int64 へ直す)。");
    using T = typename detail::InputExprValueOr<V>::type;
    auto source = std::make_shared<const detail::InputSource>(
        detail::InputSource{.name = std::move(name),
                            .key_types = {util::TypeIdOf<K>()},
                            .extent = [&values](std::span<const std::size_t>) -> std::size_t { return values.size(); },
                            .read = [&values](std::span<const std::size_t> indices) -> detail::Value {
                                return detail::ToValue<V>(values[K::FromIndex(indices[0])]);
                            }});
    return detail::InputAccess::MakeArray<K, T>(std::move(source));
}

template <util::StrongIdType K, class V>
void Input(std::string name, const util::IdVector<K, V>&& values) = delete;

/**
 * @brief キーの並びを、表示名を付けて検算の入力にする。
 * @param values 検算を終えるまで生きていること。
 */
template <util::StrongIdType K>
Expr<List<K>> Input(std::string name, const std::vector<K>& values) {
    auto source = std::make_shared<const detail::InputSource>(
        detail::InputSource{.name = std::move(name),
                            .key_types = {},
                            .extent = [&values](std::span<const std::size_t>) -> std::size_t { return values.size(); },
                            .read = [&values](std::span<const std::size_t> indices) -> detail::Value {
                                return detail::ToValue<K>(values[indices[0]]);
                            }});
    return detail::MakeRead<List<K>>(source, {});
}

template <util::StrongIdType K>
void Input(std::string name, const std::vector<K>&& values) = delete;

template <class... V>
class TableInput;

namespace detail {

template <class V>
concept ScalarCellElement = ScalarInputElement<V> || std::same_as<V, std::string>;

template <class V>
struct IsOptionalCell : std::false_type {};

template <ScalarCellElement W>
struct IsOptionalCell<std::optional<W>> : std::true_type {
    using Element = W;
};

template <class V>
concept CellElement = ScalarCellElement<V> || IsOptionalCell<V>::value;

template <ScalarCellElement V>
auto ScalarCellValueOf() {
    if constexpr (std::same_as<V, std::string>) {
        return std::string{};
    } else {
        return ScalarInputValue<V>{};
    }
}

template <ScalarCellElement V>
using ScalarCellValue = decltype(ScalarCellValueOf<V>());

template <CellElement V>
Value ToCellValue(const V& value) {
    if constexpr (IsOptionalCell<V>::value) {
        if (!value.has_value()) {
            return NoValue{};
        }
        return ToCellValue<typename IsOptionalCell<V>::Element>(*value);
    } else if constexpr (std::same_as<V, std::string>) {
        return Value{value};
    } else {
        return ToValue<V>(value);
    }
}

template <CellElement V>
auto CellExprValueOf() {
    if constexpr (IsOptionalCell<V>::value) {
        return std::optional<ScalarCellValue<typename IsOptionalCell<V>::Element>>{};
    } else {
        return ScalarCellValue<V>{};
    }
}

template <CellElement V>
using CellExprValue = decltype(CellExprValueOf<V>());

template <class M>
concept TableColumn = ScalarCellElement<M> && !std::floating_point<M>;

template <TableColumn M>
using TableColumnValue = ScalarCellValue<M>;

template <class... T>
struct TypeList {};

template <class V, class X>
concept ColumnOperand = Operand<X> && std::same_as<V, OperandValue<X>>;

template <std::size_t Position, class V, class X>
struct ColumnTypeCheck {
    static_assert(
        ColumnOperand<V, X>,
        "Matches の被演算子の型が、同じ位置の表の列の型と一致しません。エラーに出る ColumnTypeCheck の第 1 引数が"
        "列の位置 (0 起点)、第 2 引数が列の型、第 3 引数が被演算子の型です。整数の定数は int64 の列に、文字列は "
        "std::string の列に、キーは同じキー型の列に合わせてください。");
    static constexpr bool kValue = true;
};

template <class Columns, class Operands, class Positions>
struct ColumnTypes;

template <class... V, class... X, std::size_t... Position>
struct ColumnTypes<TypeList<V...>, TypeList<X...>, std::index_sequence<Position...>> {
    static constexpr bool kValue = (ColumnTypeCheck<Position, V, X>::kValue && ...);
};

struct TableAccess {
    template <class... V>
    static TableInput<V...> Make(std::shared_ptr<const TableSource> source) noexcept {
        return TableInput<V...>(std::move(source));
    }

    template <class... V>
    static const std::shared_ptr<const TableSource>& SourceOf(const TableInput<V...>& table) noexcept {
        return table.source_;
    }
};

}  // namespace detail

/**
 * @brief 許される (または禁じる) 値の組の表。`Table` が作り、`Matches` に渡す。`V...` は列の式の値の型。
 */
template <class... V>
class TableInput {
   private:
    friend struct detail::TableAccess;

    explicit TableInput(std::shared_ptr<const detail::TableSource> source) noexcept : source_(std::move(source)) {}

    std::shared_ptr<const detail::TableSource> source_;
};

/**
 * @brief 利用者の行のベクタを、表示名を付けた値の組の表にする。列は行のメンバで、同じ組が複数の行にあってもよい。
 * @param columns 1 つ以上。列の順が `Matches` の被演算子の順になる。
 * @param rows 検算を終えるまで生きていること。行の追加・変更は、次の `Checker::Check` から読まれる。
 */
template <class Row, class... M>
auto Table(std::string name, const std::vector<Row>& rows, M Row::*... columns) {
    static_assert(sizeof...(M) >= 1, "Table には列を 1 つ以上渡してください。");
    static_assert(
        (!std::floating_point<M> && ...),
        "double・float の列は表にできません。近似の一致は推移しないので、表の所属が一意に決まりません。整数かキーに"
        "直してください。");
    static_assert((!util::IsOptionalV<M> && ...),
                  "std::optional の列は表にできません。値の無い行は表に入れず、列を optional でない型にしてください。");
    static_assert(
        (detail::TableColumn<M> && ...),
        "表の列の型が未対応です。bool・キー・int64 へ値を変えずに入る整数・std::string のどれかにしてください (enum・"
        "文字型は整数かキーへ、uint64 は範囲を確かめて int64 へ直す)。");
    auto source = std::make_shared<const detail::TableSource>(detail::TableSource{
        .name = std::move(name),
        .columns = sizeof...(M),
        .rows = [&rows] { return rows.size(); },
        .cell = [&rows, columns...](std::size_t row, std::size_t column) -> detail::Value {
            detail::Value value;
            std::size_t position = 0;
            ((position++ == column ? (void)(value = detail::ToCellValue<M>(rows[row].*columns)) : (void)0), ...);
            return value;
        }});
    return detail::TableAccess::Make<detail::TableColumnValue<M>...>(std::move(source));
}

template <class Row, class... M>
void Table(std::string name, const std::vector<Row>&& rows, M Row::*... columns) = delete;

template <class Row>
class RowsInput;

/**
 * @brief 出力の行の表の、1 行を指す参照。`rows[position]` が返し、`Get` でメンバを読む式にする。
 */
template <class Row>
class RowRef {
   public:
    /**
     * @brief 行のメンバの値を読む式を返す。`std::optional<W>` のメンバは、値の無いことがある式になる。
     * @return 位置が負か行数以上なら、評価で範囲外として「評価できない」になる。
     */
    template <class M>
    auto Get(M Row::* member) const {
        static_assert(
            detail::CellElement<M>,
            "行のメンバの型が未対応です。bool・int64 へ値を変えずに入る整数・double へ値を変えずに入る浮動小数・"
            "std::string のどれか (std::optional で包んでもよい) にしてください (uint64 は範囲を確かめて int64 へ"
            "直す)。");
        using T = detail::CellExprValue<M>;
        auto source = std::make_shared<const detail::InputSource>(detail::InputSource{
            .name = name_,
            .key_types = {nullptr},
            .extent = [rows = rows_](std::span<const std::size_t>) -> std::size_t { return rows->size(); },
            .read = [rows = rows_, member](std::span<const std::size_t> indices) -> detail::Value {
                return detail::ToCellValue<M>((*rows)[indices[0]].*member);
            },
            .field = std::string(data::detail::FieldNames<Row>()[data::detail::FieldIndexOf(member)])});
        return detail::MakeRead<T>(source, {position_});
    }

   private:
    friend class RowsInput<Row>;

    RowRef(std::string name, const std::vector<Row>* rows, std::shared_ptr<const detail::Node> position) noexcept
        : name_(std::move(name)), rows_(rows), position_(std::move(position)) {}

    std::string name_;
    const std::vector<Row>* rows_;
    std::shared_ptr<const detail::Node> position_;
};

namespace detail {

struct RowsAccess;

}  // namespace detail

/**
 * @brief 出力の行の表。`Rows` が作り、`Index<std::int64_t>::In` で全行を回り、`rows[position]` で 1 行を指す。
 */
template <class Row>
class RowsInput {
   public:
    /**
     * @brief 行の位置の式で、1 行を指す参照を返す。
     */
    template <detail::IntOperand P>
    RowRef<Row> operator[](const P& position) const {
        return RowRef<Row>(name_, rows_, detail::NodeOfOperand(position));
    }

   private:
    friend struct detail::RowsAccess;

    RowsInput(std::string name, const std::vector<Row>* rows, std::shared_ptr<const detail::RowsSource> source) noexcept
        : name_(std::move(name)), rows_(rows), source_(std::move(source)) {}

    std::string name_;
    const std::vector<Row>* rows_;
    std::shared_ptr<const detail::RowsSource> source_;
};

namespace detail {

struct RowsAccess {
    template <class Row>
    static RowsInput<Row> Make(std::string name, const std::vector<Row>* rows,
                               std::shared_ptr<const RowsSource> source) noexcept {
        return RowsInput<Row>(std::move(name), rows, std::move(source));
    }

    template <class Row>
    static const std::shared_ptr<const RowsSource>& SourceOf(const RowsInput<Row>& rows) noexcept {
        return rows.source_;
    }
};

template <class Row>
Binder<std::int64_t> BinderOfRows(const std::shared_ptr<const IndexVar>& var, const RowsInput<Row>& rows) {
    return ExprAccess::MakeBinder<std::int64_t>(std::make_shared<const BinderSpec>(BinderSpec{
        .index = var, .source = BinderSource::Rows, .bounds = {}, .filters = {}, .rows = RowsAccess::SourceOf(rows)}));
}

}  // namespace detail

/**
 * @brief 書き戻しの行 (`data::Record` のベクタ) を、表示名を付けた出力の行の表にする。
 * @param rows 検算を終えるまで生きていること。行の追加・変更は、次の `Checker::Check` から読まれる。
 * @param labels 行を名指す列 (キーの列など)。この表を回る束縛は、違反の束縛 (`RowPosition::label`) に、行の位置と
 *        並べてこの列の値を載せる。省けば位置だけを載せる。
 */
template <data::Record Row, class... M>
RowsInput<Row> Rows(std::string name, const std::vector<Row>& rows, M Row::*... labels) {
    static_assert(
        (detail::CellElement<M> && ...),
        "行を名指す列の型が未対応です。bool・int64 へ値を変えずに入る整数・double へ値を変えずに入る浮動小数・"
        "std::string のどれか (std::optional で包んでもよい) にしてください。");
    auto source = std::make_shared<const detail::RowsSource>(detail::RowsSource{
        .name = name,
        .size = [&rows] { return rows.size(); },
        .labels = {detail::RowLabel{
            .field = std::string(data::detail::FieldNames<Row>()[data::detail::FieldIndexOf(labels)]),
            .read = [&rows, labels](std::size_t row) { return detail::ToCellValue<M>(rows[row].*labels); }}...}});
    return detail::RowsAccess::Make<Row>(std::move(name), &rows, std::move(source));
}

template <class Row, class... M>
void Rows(std::string name, const std::vector<Row>&& rows, M Row::*... labels) = delete;

/**
 * @brief 被演算子の値の組が、表のどれかの行に一致すること `Matches(table, a, b, ...)`。「許される組合せ」は
 *        `Matches(table, ...)`、「禁じる組合せ」は `!Matches(table, ...)` と書く。
 * @param operands 表の列の順。左から評価し、どれかが評価できなければ式も評価できない。
 * @return 表は `Checker::Check` の時点の行を読む。違反の文は、一致しない組 (`∉`) か、一致した最初の行
 *         (`∈`、行はベクタの 0 起点の位置) を示す。
 * @complexity 表ごとに `Checker::Check` 1 回あたり行数 N に線形の索引の構築と、評価 1 回あたり平均 O(列数) の引き。
 *             想定規模は行数 N = 10〜10⁵ (典型 10²〜10³)。
 */
template <class... V, class... X>
    requires(sizeof...(V) == sizeof...(X) && (detail::Operand<X> && ...))
Expr<bool> Matches(const TableInput<V...>& table, const X&... operands) {
    static_assert(
        detail::ColumnTypes<detail::TypeList<V...>, detail::TypeList<X...>, std::index_sequence_for<X...>>::kValue);
    detail::NodeList nodes{detail::NodeOfOperand(operands)...};
    return detail::ExprAccess::Make<bool>(
        std::make_shared<const detail::Node>(detail::Node{.op = detail::Op::Matches,
                                                          .kind = detail::ValueKind::Bool,
                                                          .children = std::move(nodes),
                                                          .table = detail::TableAccess::SourceOf(table)}));
}

}  // namespace raden::audit

#endif  // RADEN_AUDIT_INPUT_H
