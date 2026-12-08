#ifndef NACRE_AUDIT_EXPR_H
#define NACRE_AUDIT_EXPR_H

#include <cmath>
#include <concepts>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/audit/detail/node.h"
#include "nacre/audit/round.h"
#include "nacre/util/exception.h"
#include "nacre/util/interval.h"
#include "nacre/util/strong_id.h"
#include "nacre/util/traits.h"
#include "nacre/util/type_id.h"

namespace nacre::audit {

/**
 * @brief 並びの値の型の印。`Expr<List<K>>` は、キー K の並び (`Input` の `std::vector<K>`) を表す式。`Size`・`[]`・
 *        `PositionOf`・`Index::In` で使い、算術・比較・論理・`If` には使えない。
 */
template <util::StrongIdType K>
struct List {};

/**
 * @brief 式の値になるスカラーの型。文字列 (`std::string`) は `==` と `!=` で比べる。
 */
template <class T>
concept ScalarValue = std::same_as<T, std::int64_t> || std::same_as<T, double> || std::same_as<T, bool> ||
                      std::same_as<T, std::string> || util::StrongIdType<T>;

/**
 * @brief 区間の端点になる型。区間の式 (`Expr<util::Interval<V>>`) の V は int64 か double で、
 *        整数と実数は混ぜられない。
 */
template <class V>
concept IntervalEndpoint = std::same_as<V, std::int64_t> || std::same_as<V, double>;

namespace detail {

template <class T>
struct IsIntervalValue : std::false_type {};

template <IntervalEndpoint V>
struct IsIntervalValue<util::Interval<V>> : std::true_type {
    using Endpoint = V;
};

template <class T>
struct IsOptionalValue : std::false_type {};

template <ScalarValue S>
struct IsOptionalValue<std::optional<S>> : std::true_type {
    using Value = S;
};

template <class T>
struct IsListValue : std::false_type {};

template <util::StrongIdType K>
struct IsListValue<List<K>> : std::true_type {
    using Key = K;
};

}  // namespace detail

/**
 * @brief 式の値として使える型。optional は値の無いことがある式で、`HasValue`・`ValueOf`・`ValueOr` で読む。区間
 *        (`util::Interval<V>`) は半開区間 [start, end) の式で、`Start`・`End` で端を読み、`NoOverlap`・`Cumulative`
 *        に渡す。optional と並びと区間は、算術・比較・論理・`If` の被演算子にならない。
 */
template <class T>
concept ExprValue = ScalarValue<T> || detail::IsOptionalValue<T>::value || detail::IsListValue<T>::value ||
                    detail::IsIntervalValue<T>::value;

template <ExprValue T>
class Expr;

template <class K>
class Index;

template <class K>
class Binder;

class Range;

template <class Row>
class RowsInput;

namespace detail {

template <class Row>
Binder<std::int64_t> BinderOfRows(const std::shared_ptr<const IndexVar>& var, const RowsInput<Row>& rows);

template <class T>
concept LosslessInteger =
    std::integral<T> && !std::same_as<T, bool> && !util::CharacterType<T> && util::NonNarrowingTo<T, std::int64_t>;

template <class T>
concept LosslessFloating = std::floating_point<T> && util::NonNarrowingTo<T, double>;

template <class X>
struct OperandTraits {
    static constexpr bool kIsOperand = false;
};

template <class K>
concept IndexKey = util::StrongIdType<K> || std::same_as<K, std::int64_t>;

template <ScalarValue T>
struct OperandTraits<Expr<T>> {
    using Value = T;
    static constexpr bool kIsOperand = true;
    static constexpr bool kIsExpr = true;
};

template <IndexKey K>
struct OperandTraits<Index<K>> {
    using Value = K;
    static constexpr bool kIsOperand = true;
    static constexpr bool kIsExpr = true;
};

template <class X>
struct OptionalExprTraits {
    static constexpr bool kIsOptionalExpr = false;
};

template <ScalarValue S>
struct OptionalExprTraits<Expr<std::optional<S>>> {
    using Value = S;
    static constexpr bool kIsOptionalExpr = true;
};

template <class X>
concept OptionalExprOperand = OptionalExprTraits<std::remove_cvref_t<X>>::kIsOptionalExpr;

template <class X>
using OptionalExprValue = typename OptionalExprTraits<std::remove_cvref_t<X>>::Value;

template <LosslessInteger I>
struct OperandTraits<I> {
    using Value = std::int64_t;
    static constexpr bool kIsOperand = true;
    static constexpr bool kIsExpr = false;
};

template <LosslessFloating F>
struct OperandTraits<F> {
    using Value = double;
    static constexpr bool kIsOperand = true;
    static constexpr bool kIsExpr = false;
};

template <>
struct OperandTraits<bool> {
    using Value = bool;
    static constexpr bool kIsOperand = true;
    static constexpr bool kIsExpr = false;
};

template <util::StrongIdType K>
struct OperandTraits<K> {
    using Value = K;
    static constexpr bool kIsOperand = true;
    static constexpr bool kIsExpr = false;
};

template <>
struct OperandTraits<std::string> {
    using Value = std::string;
    static constexpr bool kIsOperand = true;
    static constexpr bool kIsExpr = false;
};

template <>
struct OperandTraits<std::string_view> : OperandTraits<std::string> {};

template <>
struct OperandTraits<const char*> : OperandTraits<std::string> {};

template <>
struct OperandTraits<char*> : OperandTraits<std::string> {};

template <std::size_t N>
struct OperandTraits<char[N]> : OperandTraits<std::string> {};

template <class X>
concept Operand = OperandTraits<std::remove_cvref_t<X>>::kIsOperand;

template <class X>
using OperandValue = typename OperandTraits<std::remove_cvref_t<X>>::Value;

template <class X>
concept ExprOperand = Operand<X> && OperandTraits<std::remove_cvref_t<X>>::kIsExpr;

template <class L, class R>
concept BinaryOperands = Operand<L> && Operand<R> && (ExprOperand<L> || ExprOperand<R>);

template <class X>
concept StringOperand = Operand<X> && std::same_as<OperandValue<X>, std::string>;

template <class X>
concept NonKeyOperand = Operand<X> && !util::StrongIdType<OperandValue<X>> && !StringOperand<X>;

template <class X>
concept NumberOperand =
    Operand<X> && (std::same_as<OperandValue<X>, std::int64_t> || std::same_as<OperandValue<X>, double>);

template <class X>
concept BoolOperand = Operand<X> && std::same_as<OperandValue<X>, bool>;

template <class X>
concept IntOperand = Operand<X> && std::same_as<OperandValue<X>, std::int64_t>;

template <class L, class R>
concept MixesIntAndReal = Operand<L> && Operand<R> &&
                          ((std::same_as<OperandValue<L>, std::int64_t> && std::same_as<OperandValue<R>, double>) ||
                           (std::same_as<OperandValue<L>, double> && std::same_as<OperandValue<R>, std::int64_t>));

template <class L, class R>
concept ArithmeticOnBool = Operand<L> && Operand<R> && (BoolOperand<L> || BoolOperand<R>);

template <class L, class R>
concept DividesIntegers = IntOperand<L> && IntOperand<R>;

template <class A, class B>
concept SameValueOrMixed =
    Operand<A> && Operand<B> && (std::same_as<OperandValue<A>, OperandValue<B>> || MixesIntAndReal<A, B>);

template <class L, class R>
concept EqualityOperands = BinaryOperands<L, R> && SameValueOrMixed<L, R>;

template <ExprValue T>
constexpr ValueKind KindOf() noexcept {
    if constexpr (std::same_as<T, std::int64_t>) {
        return ValueKind::Int;
    } else if constexpr (std::same_as<T, double>) {
        return ValueKind::Real;
    } else if constexpr (std::same_as<T, bool>) {
        return ValueKind::Bool;
    } else if constexpr (std::same_as<T, std::string>) {
        return ValueKind::String;
    } else if constexpr (util::StrongIdType<T>) {
        return ValueKind::Key;
    } else if constexpr (IsOptionalValue<T>::value) {
        return ValueKind::Optional;
    } else if constexpr (IsListValue<T>::value) {
        return ValueKind::List;
    } else if constexpr (IsIntervalValue<T>::value) {
        return std::same_as<typename IsIntervalValue<T>::Endpoint, std::int64_t> ? ValueKind::IntInterval
                                                                                 : ValueKind::RealInterval;
    } else {
        static_assert(util::AlwaysFalseV<T>, "KindOf: ExprValue に足した値の型の種類を ValueKind に足してください。");
    }
}

template <ExprValue T>
constexpr util::TypeId KeyTypeOf() noexcept {
    if constexpr (util::StrongIdType<T>) {
        return util::TypeIdOf<T>();
    } else if constexpr (IsOptionalValue<T>::value) {
        return KeyTypeOf<typename IsOptionalValue<T>::Value>();
    } else if constexpr (IsListValue<T>::value) {
        return util::TypeIdOf<typename IsListValue<T>::Key>();
    } else {
        return nullptr;
    }
}

struct ExprAccess {
    template <ExprValue T>
    static Expr<T> Make(std::shared_ptr<const Node> node) {
        return Expr<T>(std::move(node));
    }

    template <ExprValue T>
    static const std::shared_ptr<const Node>& NodeOf(const Expr<T>& expr) noexcept {
        return expr.node_;
    }

    template <class K>
    static const std::shared_ptr<const IndexVar>& IndexVarOf(const Index<K>& index) noexcept {
        return index.var_;
    }

    template <class K>
    static const std::shared_ptr<const Node>& NodeOf(const Index<K>& index) noexcept {
        return index.node_;
    }

    template <class K>
    static Binder<K> MakeBinder(std::shared_ptr<const BinderSpec> spec) {
        return Binder<K>(std::move(spec));
    }

    template <class K>
    static const std::shared_ptr<const BinderSpec>& SpecOf(const Binder<K>& binder) noexcept {
        return binder.spec_;
    }

    static const std::shared_ptr<const Node>& LowerOf(const Range& range) noexcept;

    static const std::shared_ptr<const Node>& UpperOf(const Range& range) noexcept;
};

template <ScalarValue T>
std::shared_ptr<const Node> MakeConstant(T value) {
    if constexpr (std::same_as<T, double>) {
        if (!std::isfinite(value)) {
            throw util::Exception("audit: 実数の定数が非有限 (" + std::to_string(value) +
                                  ") です。有限の値で書いてください (上限が無い制約は、制約ごと外してください)。");
        }
    }
    Node node{.op = Op::Constant, .kind = KindOf<T>(), .key_type = KeyTypeOf<T>()};
    if constexpr (util::StrongIdType<T>) {
        node.constant = KeyValue{util::TypeIdOf<T>(), value.ToIndex()};
    } else {
        node.constant = value;
    }
    return std::make_shared<const Node>(std::move(node));
}

template <Operand X>
std::shared_ptr<const Node> NodeOfOperand(const X& operand) {
    using V = OperandValue<X>;
    if constexpr (ExprOperand<X>) {
        return ExprAccess::NodeOf(Expr<V>(operand));
    } else {
        return MakeConstant<V>(static_cast<V>(operand));
    }
}

template <ExprValue T>
Expr<T> MakeOperation(Op op, std::vector<std::shared_ptr<const Node>> children) {
    return ExprAccess::Make<T>(std::make_shared<const Node>(
        Node{.op = op, .kind = KindOf<T>(), .key_type = KeyTypeOf<T>(), .children = std::move(children)}));
}

template <ExprValue T>
Expr<T> MakeAggregate(Op op, std::shared_ptr<const BinderSpec> spec,
                      std::vector<std::shared_ptr<const Node>> children) {
    return ExprAccess::Make<T>(std::make_shared<const Node>(Node{.op = op,
                                                                 .kind = KindOf<T>(),
                                                                 .key_type = KeyTypeOf<T>(),
                                                                 .children = std::move(children),
                                                                 .binder = std::move(spec)}));
}

template <Op kOp, class L, class R>
Expr<OperandValue<L>> MakeArithmetic(const L& lhs, const R& rhs) {
    static_assert(!ArithmeticOnBool<L, R>, "bool の式は算術に使えません。件数は If(c, 1, 0) で数にしてください。");
    static_assert(
        !MixesIntAndReal<L, R>,
        "整数と実数の式は混ぜられません。整数の式は ToReal(x) で実数にし、実数の定数は 100.0 と書いてください。");
    static_assert(
        kOp != Op::DivReal || !DividesIntegers<L, R>,
        "整数どうしの / は使えません。Div(a, b, Round::Floor / Round::Ceil / Round::TowardZero) で丸めの向きを"
        "明示してください。");
    return MakeOperation<OperandValue<L>>(kOp, {NodeOfOperand(lhs), NodeOfOperand(rhs)});
}

template <Op kOp, class L, class R>
auto MakeComparison(const L& lhs, const R& rhs) {
    static_assert(
        !MixesIntAndReal<L, R>,
        "整数と実数の式は比べられません。整数の式は ToReal(x) で実数にし、実数の定数は 100.0 と書いてください。");
    return MakeOperation<bool>(kOp, {NodeOfOperand(lhs), NodeOfOperand(rhs)});
}

}  // namespace detail

/**
 * @brief 検算の式。演算子・`Input` の読み・`Index` から組み、C++ の値は暗黙に定数の式になる。
 */
template <ExprValue T>
class Expr {
   public:
    template <detail::LosslessInteger I>
        requires std::same_as<T, std::int64_t>
    Expr(I value) : node_(detail::MakeConstant<std::int64_t>(static_cast<std::int64_t>(value))) {}

    /**
     * @brief 浮動小数の定数の式を作る。
     * @throws nacre::util::Exception 値が非有限 (±Inf・NaN) の場合。
     */
    template <detail::LosslessFloating F>
        requires std::same_as<T, double>
    Expr(F value) : node_(detail::MakeConstant<double>(static_cast<double>(value))) {}

    template <std::same_as<bool> B>
        requires std::same_as<T, bool>
    Expr(B value) : node_(detail::MakeConstant<bool>(value)) {}

    Expr(T value)
        requires util::StrongIdType<T>
        : node_(detail::MakeConstant<T>(value)) {}

    template <detail::StringOperand S>
        requires(std::same_as<T, std::string> && !detail::ExprOperand<S>)
    Expr(const S& value) : node_(detail::MakeConstant<std::string>(std::string(value))) {}

    /**
     * @brief 並びの位置の要素を読む式 `list[p]` を返す。
     * @param position 先頭は 0。
     * @return 位置が負か要素数以上なら、評価で範囲外として「評価できない」になる。
     */
    template <detail::IntOperand P>
        requires detail::IsListValue<T>::value
    auto operator[](const P& position) const {
        return detail::MakeOperation<typename detail::IsListValue<T>::Key>(detail::Op::At,
                                                                           {node_, detail::NodeOfOperand(position)});
    }

   private:
    friend struct detail::ExprAccess;

    explicit Expr(std::shared_ptr<const detail::Node> node) noexcept : node_(std::move(node)) {}

    std::shared_ptr<const detail::Node> node_;
};

/**
 * @brief 整数の範囲 [lo, hi)。`Index<std::int64_t>::In` に渡して、整数の位置を回る範囲にする。hi が lo 以下なら
 *        空 (例: `Range(0, Size(経路) - 1)` は、経路が空でも 1 要素でも空になる)。
 */
class Range {
   public:
    template <detail::IntOperand L, detail::IntOperand H>
    Range(const L& lo, const H& hi) : lo_(detail::NodeOfOperand(lo)), hi_(detail::NodeOfOperand(hi)) {}

   private:
    friend struct detail::ExprAccess;

    std::shared_ptr<const detail::Node> lo_;
    std::shared_ptr<const detail::Node> hi_;
};

namespace detail {

inline const std::shared_ptr<const Node>& ExprAccess::LowerOf(const Range& range) noexcept { return range.lo_; }

inline const std::shared_ptr<const Node>& ExprAccess::UpperOf(const Range& range) noexcept { return range.hi_; }

}  // namespace detail

/**
 * @brief 添字 1 つと、それが回る範囲 (定義域・並び・整数の範囲) と、絞り込みの列。`Index` から作り、`ForAll`・`Sum`・
 *        `Max`・`Min`・`Count` に渡す。
 */
template <class K>
class Binder {
   public:
    /**
     * @brief 絞り込みを足した範囲を返す。絞り込みは足した順に左から評価し、偽なら残りを評価せずその要素を飛ばす
     *        (前の条件で、後ろの条件の範囲外の評価を防げる)。評価できない絞り込みは、評価できない違反になる。
     * @param condition 残す要素の条件。ここまでの範囲の添字を使える。
     */
    Binder Where(const Expr<bool>& condition) const {
        detail::BinderSpec spec = *spec_;
        spec.filters.push_back(detail::ExprAccess::NodeOf(condition));
        return Binder(std::make_shared<const detail::BinderSpec>(std::move(spec)));
    }

   private:
    friend struct detail::ExprAccess;

    explicit Binder(std::shared_ptr<const detail::BinderSpec> spec) noexcept : spec_(std::move(spec)) {}

    std::shared_ptr<const detail::BinderSpec> spec_;
};

namespace detail {

template <IndexKey K>
class IndexBase {
   public:
    operator Expr<K>() const { return ExprAccess::Make<K>(node_); }

   protected:
    explicit IndexBase(std::string name)
        : var_(std::make_shared<const IndexVar>(IndexVar{std::move(name), KeyTypeOf<K>()})),
          node_(std::make_shared<const Node>(
              Node{.op = Op::Index, .kind = KindOf<K>(), .key_type = KeyTypeOf<K>(), .index = var_})) {}

    std::shared_ptr<const IndexVar> var_;
    std::shared_ptr<const Node> node_;

   private:
    friend struct ExprAccess;
};

inline std::shared_ptr<const BinderSpec> MakeBinderSpec(const std::shared_ptr<const IndexVar>& var, BinderSource source,
                                                        NodeList bounds) {
    return std::make_shared<const BinderSpec>(
        BinderSpec{.index = var, .source = source, .bounds = std::move(bounds), .filters = {}});
}

}  // namespace detail

/**
 * @brief 添字。式の中ではキー型 K の式として使え、`ForAll`・集約の範囲を作る。同一性はオブジェクト (とそのコピー) で
 *        決まり、名前は表示に使う。キー型 K の添字 (`Index<StrongId>`) は、定義域の全キーを回る範囲に暗黙に変わり、
 *        `Where` で絞り込み、`In` で並びの要素を回る。`Index<std::int64_t>` は整数の位置で、`In(Range)` で範囲を
 *        付けた後でないと `ForAll`・集約に渡せない (型で拒む)。`In(RowsInput)` は出力の行の表の全行を、先頭から回る。
 */
template <class K>
class Index;

template <util::StrongIdType K>
class Index<K> : public detail::IndexBase<K> {
   public:
    explicit Index(std::string name) : detail::IndexBase<K>(std::move(name)) {}

    operator Binder<K>() const {
        return detail::ExprAccess::MakeBinder<K>(
            detail::MakeBinderSpec(detail::ExprAccess::IndexVarOf(*this), detail::BinderSource::Domain, {}));
    }

    /**
     * @brief 定義域の全キーのうち、条件を満たすものを回る範囲を返す。
     */
    Binder<K> Where(const Expr<bool>& condition) const { return static_cast<Binder<K>>(*this).Where(condition); }

    /**
     * @brief 並びの要素を、並びの順に回る範囲を返す。
     * @param list 式の中の外側の添字は束縛された値で引く。
     */
    Binder<K> In(const Expr<List<K>>& list) const {
        return detail::ExprAccess::MakeBinder<K>(detail::MakeBinderSpec(
            detail::ExprAccess::IndexVarOf(*this), detail::BinderSource::List, {detail::ExprAccess::NodeOf(list)}));
    }
};

template <>
class Index<std::int64_t> : public detail::IndexBase<std::int64_t> {
   public:
    explicit Index(std::string name) : detail::IndexBase<std::int64_t>(std::move(name)) {}

    /**
     * @brief 整数の範囲 [lo, hi) を回る範囲を返す。
     */
    Binder<std::int64_t> In(const Range& range) const {
        return detail::ExprAccess::MakeBinder<std::int64_t>(
            detail::MakeBinderSpec(detail::ExprAccess::IndexVarOf(*this), detail::BinderSource::Range,
                                   {detail::ExprAccess::LowerOf(range), detail::ExprAccess::UpperOf(range)}));
    }

    /**
     * @brief 出力の行の表の全行の位置を、0 から行数の手前まで昇順に回る範囲を返す。行数は `Checker::Check` の時点の
     *        値で、行の位置の添字は `rows[index]` で行を指す。
     */
    template <class Row>
    Binder<std::int64_t> In(const RowsInput<Row>& rows) const {
        return detail::BinderOfRows(detail::ExprAccess::IndexVarOf(*this), rows);
    }
};

/**
 * @brief 和 `lhs + rhs`。
 * @return int64 の桁あふれと double の非有限は、評価で「評価できない」になる。
 * @throws nacre::util::Exception 被演算子の浮動小数の定数が非有限の場合。
 */
template <class L, class R>
    requires detail::BinaryOperands<L, R> && detail::NonKeyOperand<L> && detail::NonKeyOperand<R>
Expr<detail::OperandValue<L>> operator+(const L& lhs, const R& rhs) {
    return detail::MakeArithmetic<detail::Op::Add>(lhs, rhs);
}

/**
 * @brief 差 `lhs - rhs`。
 * @return int64 の桁あふれと double の非有限は、評価で「評価できない」になる。
 * @throws nacre::util::Exception 被演算子の浮動小数の定数が非有限の場合。
 */
template <class L, class R>
    requires detail::BinaryOperands<L, R> && detail::NonKeyOperand<L> && detail::NonKeyOperand<R>
Expr<detail::OperandValue<L>> operator-(const L& lhs, const R& rhs) {
    return detail::MakeArithmetic<detail::Op::Subtract>(lhs, rhs);
}

/**
 * @brief 積 `lhs * rhs`。
 * @return int64 の桁あふれと double の非有限は、評価で「評価できない」になる。
 * @throws nacre::util::Exception 被演算子の浮動小数の定数が非有限の場合。
 */
template <class L, class R>
    requires detail::BinaryOperands<L, R> && detail::NonKeyOperand<L> && detail::NonKeyOperand<R>
Expr<detail::OperandValue<L>> operator*(const L& lhs, const R& rhs) {
    return detail::MakeArithmetic<detail::Op::Multiply>(lhs, rhs);
}

/**
 * @brief double どうしの商 `lhs / rhs`。
 * @return 除数が 0.0 か -0.0 なら 0 除算、結果が非有限なら非有限として、評価で「評価できない」になる。
 * @throws nacre::util::Exception 被演算子の浮動小数の定数が非有限の場合。
 */
template <class L, class R>
    requires detail::BinaryOperands<L, R> && detail::NonKeyOperand<L> && detail::NonKeyOperand<R>
Expr<detail::OperandValue<L>> operator/(const L& lhs, const R& rhs) {
    return detail::MakeArithmetic<detail::Op::DivReal>(lhs, rhs);
}

/**
 * @brief 符号の反転 `-operand`。
 * @return int64 の最小値の反転は、評価で桁あふれとして「評価できない」になる。
 */
template <ScalarValue T>
    requires(!util::StrongIdType<T> && !std::same_as<T, std::string>)
Expr<T> operator-(const Expr<T>& operand) {
    static_assert(!detail::ArithmeticOnBool<Expr<T>, Expr<T>>,
                  "bool の式は算術に使えません。否定は !c と書いてください。");
    return detail::MakeOperation<T>(detail::Op::Negate, {detail::ExprAccess::NodeOf(operand)});
}

/**
 * @brief 等しいこと `lhs == rhs`。double は `util::NearEqual` の許容で比べ、それ以外は厳密に比べる。
 * @throws nacre::util::Exception 被演算子の浮動小数の定数が非有限の場合。
 */
template <class L, class R>
    requires detail::EqualityOperands<L, R>
Expr<bool> operator==(const L& lhs, const R& rhs) {
    return detail::MakeComparison<detail::Op::Equal>(lhs, rhs);
}

/**
 * @brief 等しくないこと `lhs != rhs`。`==` の否定。
 * @throws nacre::util::Exception 被演算子の浮動小数の定数が非有限の場合。
 */
template <class L, class R>
    requires detail::EqualityOperands<L, R>
Expr<bool> operator!=(const L& lhs, const R& rhs) {
    return detail::MakeComparison<detail::Op::NotEqual>(lhs, rhs);
}

/**
 * @brief 小さいこと `lhs < rhs`。double は `lhs < rhs` かつ `util::NearEqual` で等しくないときだけ真。
 * @throws nacre::util::Exception 被演算子の浮動小数の定数が非有限の場合。
 */
template <class L, class R>
    requires detail::BinaryOperands<L, R> && detail::NumberOperand<L> && detail::NumberOperand<R>
Expr<bool> operator<(const L& lhs, const R& rhs) {
    return detail::MakeComparison<detail::Op::Less>(lhs, rhs);
}

/**
 * @brief 以下であること `lhs <= rhs`。double は `lhs < rhs` か `util::NearEqual` で等しいとき真。
 * @throws nacre::util::Exception 被演算子の浮動小数の定数が非有限の場合。
 */
template <class L, class R>
    requires detail::BinaryOperands<L, R> && detail::NumberOperand<L> && detail::NumberOperand<R>
Expr<bool> operator<=(const L& lhs, const R& rhs) {
    return detail::MakeComparison<detail::Op::LessEq>(lhs, rhs);
}

/**
 * @brief 大きいこと `lhs > rhs`。`rhs < lhs` と同じ意味。
 * @throws nacre::util::Exception 被演算子の浮動小数の定数が非有限の場合。
 */
template <class L, class R>
    requires detail::BinaryOperands<L, R> && detail::NumberOperand<L> && detail::NumberOperand<R>
Expr<bool> operator>(const L& lhs, const R& rhs) {
    return detail::MakeComparison<detail::Op::Greater>(lhs, rhs);
}

/**
 * @brief 以上であること `lhs >= rhs`。`rhs <= lhs` と同じ意味。
 * @throws nacre::util::Exception 被演算子の浮動小数の定数が非有限の場合。
 */
template <class L, class R>
    requires detail::BinaryOperands<L, R> && detail::NumberOperand<L> && detail::NumberOperand<R>
Expr<bool> operator>=(const L& lhs, const R& rhs) {
    return detail::MakeComparison<detail::Op::GreaterEq>(lhs, rhs);
}

/**
 * @brief かつ `lhs && rhs`。左から評価し、左が偽なら右を評価しない。左が評価できなければ式も評価できない。
 */
template <class L, class R>
    requires detail::BinaryOperands<L, R> && detail::BoolOperand<L> && detail::BoolOperand<R>
Expr<bool> operator&&(const L& lhs, const R& rhs) {
    return detail::MakeOperation<bool>(detail::Op::And, {detail::NodeOfOperand(lhs), detail::NodeOfOperand(rhs)});
}

/**
 * @brief または `lhs || rhs`。左から評価し、左が真なら右を評価しない。左が評価できなければ式も評価できない。
 */
template <class L, class R>
    requires detail::BinaryOperands<L, R> && detail::BoolOperand<L> && detail::BoolOperand<R>
Expr<bool> operator||(const L& lhs, const R& rhs) {
    return detail::MakeOperation<bool>(detail::Op::Or, {detail::NodeOfOperand(lhs), detail::NodeOfOperand(rhs)});
}

inline Expr<bool> operator!(const Expr<bool>& operand) {
    return detail::MakeOperation<bool>(detail::Op::Not, {detail::ExprAccess::NodeOf(operand)});
}

/**
 * @brief 条件で値を選ぶ式 `If(condition, when_true, when_false)`。選ばれた枝だけを評価し、条件が評価できなければ
 *        式も評価できない。
 * @throws nacre::util::Exception 被演算子の浮動小数の定数が非有限の場合。
 */
template <class C, class A, class B>
    requires detail::BoolOperand<C> && detail::SameValueOrMixed<A, B> && (!detail::StringOperand<A>) &&
             (detail::ExprOperand<C> || detail::ExprOperand<A> || detail::ExprOperand<B>)
Expr<detail::OperandValue<A>> If(const C& condition, const A& when_true, const B& when_false) {
    static_assert(!detail::MixesIntAndReal<A, B>,
                  "If の 2 つの枝の値の型が整数と実数で異なります。整数の式は ToReal(x) で実数にし、実数の定数は 100.0 "
                  "と書いてください。");
    return detail::MakeOperation<detail::OperandValue<A>>(
        detail::Op::If,
        {detail::NodeOfOperand(condition), detail::NodeOfOperand(when_true), detail::NodeOfOperand(when_false)});
}

/**
 * @brief int64 の式を double の式に直す。
 * @return double で正確に表せない値は、評価で精度の喪失として「評価できない」になる。
 */
inline Expr<double> ToReal(const Expr<std::int64_t>& operand) {
    return detail::MakeOperation<double>(detail::Op::ToReal, {detail::ExprAccess::NodeOf(operand)});
}

/**
 * @brief int64 どうしの除算を、丸めの向きを明示して行う。
 * @return 除数 0 は 0 除算、商が表せない (最小値 ÷ −1) ときは桁あふれとして、評価で「評価できない」になる。
 */
template <class L, class R>
    requires detail::BinaryOperands<L, R> && detail::IntOperand<L> && detail::IntOperand<R>
Expr<std::int64_t> Div(const L& lhs, const R& rhs, Round round) {
    auto node = std::make_shared<detail::Node>(
        detail::Node{.op = detail::Op::DivInt,
                     .kind = detail::ValueKind::Int,
                     .children = {detail::NodeOfOperand(lhs), detail::NodeOfOperand(rhs)},
                     .round = round});
    return detail::ExprAccess::Make<std::int64_t>(std::move(node));
}

namespace detail {

template <class B>
struct BinderTraits {
    static constexpr bool kIsBinder = false;
};

template <IndexKey K>
struct BinderTraits<Binder<K>> {
    static constexpr bool kIsBinder = true;
};

template <util::StrongIdType K>
struct BinderTraits<Index<K>> {
    static constexpr bool kIsBinder = true;
};

template <class B>
concept BinderOperand = BinderTraits<std::remove_cvref_t<B>>::kIsBinder;

template <IndexKey K>
Binder<K> ToBinder(const Binder<K>& binder) {
    return binder;
}

template <util::StrongIdType K>
Binder<K> ToBinder(const Index<K>& index) {
    return index;
}

template <class B>
std::shared_ptr<const BinderSpec> SpecOfBinder(const B& binder) {
    return ExprAccess::SpecOf(ToBinder(binder));
}

template <class X>
concept AggregateBody = NonKeyOperand<X>;

}  // namespace detail

/**
 * @brief 範囲を回って本体の値を足し合わせる集約 `Sum(binder, body)`。範囲の元の順に左から足す。
 * @param body ここまでの範囲の添字を使える。
 * @return 範囲が空なら 0 (0.0)。int64 の桁あふれと double の非有限は、評価で「評価できない」になる。
 * @throws nacre::util::Exception 被演算子の浮動小数の定数が非有限の場合。
 * @complexity 評価の費用は範囲の大きさと本体の費用の積で、入れ子の量化・集約では範囲の大きさの積になる
 *             (例: `ForAll(i, Sum(j.Where(割当[j] == i), 負荷[j]) <= 容量[i])` は |I|·|J|)。
 */
template <class B, class E>
    requires detail::BinderOperand<B> && detail::AggregateBody<E>
Expr<detail::OperandValue<E>> Sum(const B& binder, const E& body) {
    static_assert(!detail::BoolOperand<E>,
                  "bool の式は合計できません。条件を満たす件数は Count(binder.Where(c)) か Sum(binder, If(c, 1, 0)) で"
                  "数えてください。");
    return detail::MakeAggregate<detail::OperandValue<E>>(detail::Op::SumOver, detail::SpecOfBinder(binder),
                                                          {detail::NodeOfOperand(body)});
}

/**
 * @brief 範囲を回って本体の最大を返す集約 `Max(binder, body)`。
 * @return 範囲が空なら値無し。
 * @throws nacre::util::Exception 被演算子の浮動小数の定数が非有限の場合。
 */
template <class B, class E>
    requires detail::BinderOperand<B> && detail::AggregateBody<E>
Expr<std::optional<detail::OperandValue<E>>> Max(const B& binder, const E& body) {
    static_assert(!detail::BoolOperand<E>,
                  "bool の式の最大は取れません。件数は Count(binder.Where(c)) で数えてください。");
    return detail::MakeAggregate<std::optional<detail::OperandValue<E>>>(
        detail::Op::MaxOver, detail::SpecOfBinder(binder), {detail::NodeOfOperand(body)});
}

/**
 * @brief 範囲を回って本体の最小を返す集約 `Min(binder, body)`。
 * @return 範囲が空なら値無し。
 * @throws nacre::util::Exception 被演算子の浮動小数の定数が非有限の場合。
 */
template <class B, class E>
    requires detail::BinderOperand<B> && detail::AggregateBody<E>
Expr<std::optional<detail::OperandValue<E>>> Min(const B& binder, const E& body) {
    static_assert(!detail::BoolOperand<E>,
                  "bool の式の最小は取れません。件数は Count(binder.Where(c)) で数えてください。");
    return detail::MakeAggregate<std::optional<detail::OperandValue<E>>>(
        detail::Op::MinOver, detail::SpecOfBinder(binder), {detail::NodeOfOperand(body)});
}

/**
 * @brief 範囲の要素の件数を数える集約 `Count(binder)`。絞り込みを満たした要素だけを数える。
 */
template <class B>
    requires detail::BinderOperand<B>
Expr<std::int64_t> Count(const B& binder) {
    return detail::MakeAggregate<std::int64_t>(detail::Op::CountOver, detail::SpecOfBinder(binder), {});
}

/**
 * @brief 2 つの数の大きい方 `Max(a, b)`。
 * @throws nacre::util::Exception 被演算子の浮動小数の定数が非有限の場合。
 */
template <class L, class R>
    requires detail::BinaryOperands<L, R> && detail::NumberOperand<L> && detail::NumberOperand<R>
Expr<detail::OperandValue<L>> Max(const L& lhs, const R& rhs) {
    static_assert(
        !detail::MixesIntAndReal<L, R>,
        "整数と実数の式は混ぜられません。整数の式は ToReal(x) で実数にし、実数の定数は 100.0 と書いてください。");
    return detail::MakeOperation<detail::OperandValue<L>>(detail::Op::Max,
                                                          {detail::NodeOfOperand(lhs), detail::NodeOfOperand(rhs)});
}

/**
 * @brief 2 つの数の小さい方 `Min(a, b)`。
 * @throws nacre::util::Exception 被演算子の浮動小数の定数が非有限の場合。
 */
template <class L, class R>
    requires detail::BinaryOperands<L, R> && detail::NumberOperand<L> && detail::NumberOperand<R>
Expr<detail::OperandValue<L>> Min(const L& lhs, const R& rhs) {
    static_assert(
        !detail::MixesIntAndReal<L, R>,
        "整数と実数の式は混ぜられません。整数の式は ToReal(x) で実数にし、実数の定数は 100.0 と書いてください。");
    return detail::MakeOperation<detail::OperandValue<L>>(detail::Op::Min,
                                                          {detail::NodeOfOperand(lhs), detail::NodeOfOperand(rhs)});
}

/**
 * @brief 区間の始点を取り出す式 `Start(x)`。半開区間 [start, end) の start。
 * @return 区間の式が評価できなければ (入力から読んだ区間か `IntervalOf` の端が逆、入力の端が非有限)
 *        式も評価できない。
 */
template <IntervalEndpoint V>
Expr<V> Start(const Expr<util::Interval<V>>& span) {
    return detail::MakeOperation<V>(detail::Op::Start, {detail::ExprAccess::NodeOf(span)});
}

/**
 * @brief 区間の終点を取り出す式 `End(x)`。半開区間 [start, end) の end。評価できない場合は `Start` と同じ。
 */
template <IntervalEndpoint V>
Expr<V> End(const Expr<util::Interval<V>>& span) {
    return detail::MakeOperation<V>(detail::Op::End, {detail::ExprAccess::NodeOf(span)});
}

/**
 * @brief 半開区間 [start, end) を組む式 `IntervalOf(start, end)`。整数どうしか実数どうしで、混ぜられない。
 * @return 端が逆の区間は、評価で「評価できない」(理由は端が逆) になる。整数は `start > end` で、実数は `start > end`
 *        かつ `util::NearEqual` で等しくないときに逆とする (近い端は長さ 0 の区間)。区間は算術・比較・`If`・並び・
 *        optional の被演算子にならず、`Start`・`End` と `NoOverlap`・`Cumulative` で使う。
 * @throws nacre::util::Exception 被演算子の浮動小数の定数が非有限の場合。
 */
template <class S, class E>
    requires detail::BinaryOperands<S, E> && detail::NumberOperand<S> && detail::NumberOperand<E>
Expr<util::Interval<detail::OperandValue<S>>> IntervalOf(const S& start, const E& end) {
    static_assert(!detail::MixesIntAndReal<S, E>,
                  "IntervalOf の両端が整数と実数で異なります。整数の式は ToReal(x) で実数にし、実数の定数は 100.0 "
                  "と書いてください。");
    return detail::MakeOperation<util::Interval<detail::OperandValue<S>>>(
        detail::Op::IntervalOf, {detail::NodeOfOperand(start), detail::NodeOfOperand(end)});
}

/**
 * @brief 文字列の名前を、キー型 K の定義域に登録した辞書の元のキーとして引き、キーにする式 `KeyOf<K>(name)`。
 * @return 辞書に無い名前は、評価で「評価できない」(理由は辞書に無い名前) になる。辞書は `Checker::Check` の時点のものを
 *         読む。使えるのは、元のキーが `std::string` の辞書 (`Checker::AddDomain(名前, IdRemapper<std::string, K>)`) で
 *         登録した定義域だけで、それ以外は `Checker::Add` が定義の誤りとして送出する。
 * @complexity 評価 1 回ごとに辞書の引き O(log n) (n は辞書の大きさ)。
 */
template <util::StrongIdType K>
Expr<K> KeyOf(const Expr<std::string>& name) {
    return detail::MakeOperation<K>(detail::Op::KeyOf, {detail::ExprAccess::NodeOf(name)});
}

/**
 * @brief 並びの要素数 `Size(list)`。
 * @return 要素数の上下限は、これを比べて書く (`Size(経路) <= 10`)。
 */
template <util::StrongIdType K>
Expr<std::int64_t> Size(const Expr<List<K>>& list) {
    return detail::MakeOperation<std::int64_t>(detail::Op::Size, {detail::ExprAccess::NodeOf(list)});
}

/**
 * @brief 並びの中でキーが最初に現れる位置 `PositionOf(list, key)`。
 * @return 並びに無ければ値無し。
 * @complexity 評価 1 回ごとに、並びの長さに線形。
 */
template <util::StrongIdType K, class X>
    requires detail::Operand<X> && std::same_as<detail::OperandValue<X>, K>
Expr<std::optional<std::int64_t>> PositionOf(const Expr<List<K>>& list, const X& key) {
    return detail::MakeOperation<std::optional<std::int64_t>>(
        detail::Op::PositionOf, {detail::ExprAccess::NodeOf(list), detail::NodeOfOperand(key)});
}

/**
 * @brief 値があるか `HasValue(x)`。
 */
template <detail::OptionalExprOperand X>
Expr<bool> HasValue(const X& operand) {
    return detail::MakeOperation<bool>(detail::Op::HasValue, {detail::ExprAccess::NodeOf(operand)});
}

/**
 * @brief 値を取り出す `ValueOf(x)`。
 * @return 値が無ければ、評価で「評価できない」(理由は値無し) になる。値が無いことがあるなら、
 *         `HasValue` で先に確かめるか `ValueOr` を使う。
 */
template <detail::OptionalExprOperand X>
Expr<detail::OptionalExprValue<X>> ValueOf(const X& operand) {
    return detail::MakeOperation<detail::OptionalExprValue<X>>(detail::Op::ValueOf,
                                                               {detail::ExprAccess::NodeOf(operand)});
}

/**
 * @brief 値が無いときの既定値を決めて取り出す `ValueOr(x, fallback)`。
 * @param fallback 値があれば評価しない。
 * @throws nacre::util::Exception 被演算子の浮動小数の定数が非有限の場合。
 */
template <detail::OptionalExprOperand X, class D>
    requires detail::Operand<D> && detail::SameValueOrMixed<detail::OptionalExprValue<X>, D>
Expr<detail::OptionalExprValue<X>> ValueOr(const X& operand, const D& fallback) {
    static_assert(
        std::same_as<detail::OperandValue<D>, detail::OptionalExprValue<X>>,
        "ValueOr の既定値の型が、optional の中身の型と整数・実数で異なります。整数の式は ToReal(x) で実数にし、"
        "実数の定数は 100.0 と書いてください。");
    return detail::MakeOperation<detail::OptionalExprValue<X>>(
        detail::Op::ValueOr, {detail::ExprAccess::NodeOf(operand), detail::NodeOfOperand(fallback)});
}

}  // namespace nacre::audit

#endif  // NACRE_AUDIT_EXPR_H
