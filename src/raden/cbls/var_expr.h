#ifndef RADEN_CBLS_VAR_EXPR_H
#define RADEN_CBLS_VAR_EXPR_H

#include <algorithm>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "raden/cbls/definition.h"
#include "raden/cbls/detail/constant_pool.h"
#include "raden/cbls/detail/expr_label.h"
#include "raden/cbls/detail/invariant_key.h"
#include "raden/cbls/expr_leaf.h"
#include "raden/cbls/input_descriptor.h"
#include "raden/cbls/input_slot.h"
#include "raden/cbls/var.h"
#include "raden/cbls/var_array.h"
#include "raden/cbls/var_array_fwd.h"
#include "raden/cbls/var_ref.h"
#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/hash.h"
#include "raden/util/id_vector.h"
#include "raden/util/strong_id.h"
#include "raden/util/traits.h"

namespace raden::cbls {

class VarAccessor;
class Model;

/** @brief 式ノードの演算種別。 */
enum class ExprOp {
    Add,
    Sub,
    Mul,
    Div,
    Mod,
    Eq,
    Ne,
    Lt,
    Gt,
    Le,
    Ge,
    And,
    Or,
    Neg,
    Not,
    Abs,
    Pow2,
    Sqrt,
    Log,
    Exp,
    Round,
    Floor,
    Ceil,
    Pow,
    Max,
    Min
};

namespace detail {
template <class T, bool Lift>
using LiftIfT = std::conditional_t<Lift, std::optional<T>, T>;

template <class V>
using FloatingResultT = std::conditional_t<std::is_floating_point_v<V>, V, double>;

template <class T>
struct IsVarExprImpl : std::false_type {};
}  // namespace detail

template <class T>
inline constexpr bool IsVarExprV = detail::IsVarExprImpl<std::remove_cvref_t<T>>::value;

namespace detail {
template <class T>
concept ContainerValueType = requires(const T& c) {
    { c.contains(*c.begin()) } -> std::convertible_to<bool>;
    { c.size() } -> std::convertible_to<std::size_t>;
    { c.empty() } -> std::convertible_to<bool>;
};
}  // namespace detail

/**
 * @brief 二項演算ノード。比較・論理演算は bool、Pow は浮動小数 (整数オペランドなら double)、極値 (Max / Min) と
 *        算術は両辺の型を返す。いずれかの辺が optional なら結果も optional で、nullopt は伝播する (&& と || は
 *        Kleene の 3 値論理で、確定値の側が決めれば nullopt を返さない)。
 * @tparam Op 二項演算の種別。
 * @invariant Lhs と Rhs の value_type は optional を剥がして同一 (static_assert で強制)。
 * @invariant value_type は Op により決まる: 比較・論理は bool、Pow は FloatingResultT<両辺の value_type>、
 *            それ以外 (算術・極値) は両辺の value_type。いずれかの辺が optional ならその optional。
 */
template <ExprOp Op, class Lhs, class Rhs>
struct VarExpr {
    Lhs lhs;
    Rhs rhs;

    using lhs_bare_type = raden::util::UnwrapOptionalT<typename Lhs::value_type>;
    using rhs_bare_type = raden::util::UnwrapOptionalT<typename Rhs::value_type>;
    static constexpr bool is_lifted = raden::util::IsOptionalV<typename Lhs::value_type> ||
                                      raden::util::IsOptionalV<typename Rhs::value_type>;

    static constexpr bool is_comparison = (Op == ExprOp::Eq || Op == ExprOp::Ne || Op == ExprOp::Lt ||
                                           Op == ExprOp::Gt || Op == ExprOp::Le || Op == ExprOp::Ge);

    static constexpr bool is_logical = (Op == ExprOp::And || Op == ExprOp::Or);

    static constexpr bool is_arithmetic =
        (Op == ExprOp::Add || Op == ExprOp::Sub || Op == ExprOp::Mul || Op == ExprOp::Div || Op == ExprOp::Mod);

    static constexpr bool returns_floating = (Op == ExprOp::Pow);

    static constexpr bool is_extremum = (Op == ExprOp::Max || Op == ExprOp::Min);

    static_assert(
        !detail::ContainerValueType<lhs_bare_type> && !detail::ContainerValueType<rhs_bare_type>,
        "容器の値に算術・比較・論理の演算子は置けません。容器に意味のある演算子は条件の分岐 (If(c, A, B)) と"
        "添字の引き (xs[k]) だけで、和集合・要素数・所属などは model を取るヘルパー (Union / Size / Contains) で"
        "書いてください。");

    static_assert(
        detail::SameUnwrappedValueType<lhs_bare_type, rhs_bare_type>,
        "二項演算の両辺の value_type (optional を剥がして) が同じ型ではありません。ライブラリは型を揃えません。"
        "式どうしは Cast<T>() で変換点を明示し (Cast<std::int64_t>(x) + y)、値は相手の式と同じ型で書いて"
        "ください (x + std::int64_t{1})。");

    static_assert(!is_logical || std::is_same_v<lhs_bare_type, bool>,
                  "論理演算 (&& と ||) の両辺は bool の式でなければなりません (整数を bool と読む変換はしません)。"
                  "整数の式は比較で bool にしてください (x != std::int64_t{0}。リテラルは相手の式と同じ型で書く)。");

    static_assert(!(is_arithmetic || returns_floating || is_extremum) || !std::is_same_v<lhs_bare_type, bool>,
                  "bool 値式の算術・極値演算は結果が bool に縮退します。"
                  "違反数のカウント等は If(cond, std::int64_t{1}, std::int64_t{0}) で明示的に整数化してください。");

    using bare_type =
        std::conditional_t<is_comparison || is_logical, bool,
                           std::conditional_t<returns_floating, detail::FloatingResultT<lhs_bare_type>, lhs_bare_type>>;
    using value_type = detail::LiftIfT<bare_type, is_lifted>;
};

/**
 * @brief 単項演算ノード。Not は bool、Sqrt/Log/Exp は浮動小数 (整数オペランドなら double) を返す。オペランドが
 *        optional なら結果も optional (nullopt は伝播する)。
 * @tparam Op 単項演算の種別。
 * @invariant value_type は Op により決まる: Not は bool、Sqrt/Log/Exp は FloatingResultT<Operand の value_type>、
 *            それ以外は Operand の value_type。オペランドが optional ならその optional。
 */
template <ExprOp Op, class Operand>
struct UnaryVarExpr {
    Operand operand;

    using operand_bare_type = raden::util::UnwrapOptionalT<typename Operand::value_type>;
    static constexpr bool is_lifted = raden::util::IsOptionalV<typename Operand::value_type>;
    static constexpr bool returns_bool = (Op == ExprOp::Not);
    static constexpr bool returns_floating = (Op == ExprOp::Sqrt || Op == ExprOp::Log || Op == ExprOp::Exp);

    static_assert(!detail::ContainerValueType<operand_bare_type>,
                  "容器の値に算術・論理の演算子は置けません。容器に意味のある演算子は条件の分岐 (If(c, A, B)) と添字の"
                  "引き (xs[k]) だけで、要素数・所属などは model を取るヘルパー (Size / Contains) で書いてください。");

    static_assert(Op != ExprOp::Not || std::is_same_v<operand_bare_type, bool>,
                  "論理否定 (!) のオペランドは bool の式でなければなりません (整数を bool と読む変換はしません)。"
                  "整数の式は比較で bool にしてください (x != std::int64_t{0}。リテラルは相手の式と同じ型で書く)。");

    static_assert(Op == ExprOp::Not || !std::is_same_v<operand_bare_type, bool>,
                  "bool 値式の数値演算は結果が恒等または bool に縮退します。"
                  "数値として扱う場合は If(cond, std::int64_t{1}, std::int64_t{0}) で明示的に整数化してください。");

    static_assert(Op != ExprOp::Neg || !std::is_unsigned_v<operand_bare_type> ||
                      std::is_same_v<operand_bare_type, bool>,
                  "符号なし整数の式の符号反転 (-expr) は wrap するため受けません。Cast<符号付き整数型>() で"
                  "符号付きに変換してから反転してください。");

    static_assert(!(Op == ExprOp::Round || Op == ExprOp::Floor || Op == ExprOp::Ceil) ||
                      std::is_floating_point_v<operand_bare_type> || std::is_same_v<operand_bare_type, bool>,
                  "Round/Floor/Ceil のオペランドは数値の式でなければなりません (整数の式はビルダがそのまま返すので、"
                  "このノードに来る数値の式は浮動小数の式だけです)。");

    using bare_type = std::conditional_t<
        returns_bool, bool,
        std::conditional_t<returns_floating, detail::FloatingResultT<operand_bare_type>, operand_bare_type>>;
    using value_type = detail::LiftIfT<bare_type, is_lifted>;
};

/**
 * @brief 区分線形関数の式ノード (定数の折れ点)。値は PiecewiseLinear の契約に従い、nullopt は伝播する。
 * @tparam Operand オペランドの式ノード型 (値型は bool 以外の算術型、またはその optional)。
 * @invariant value_type は double (オペランドが optional ならその optional)。
 * @invariant 折れ点は PiecewiseLinear ビルダの検査を通っている (2 点以上・有限・x は非減少で同じ x は 2 点まで・
 *            両端の x は重複しない)。
 */
template <class Operand>
struct PiecewiseLinearExpr {
    static constexpr bool is_lifted = raden::util::IsOptionalV<typename Operand::value_type>;
    using value_type = detail::LiftIfT<double, is_lifted>;
    Operand operand;
    ConstLeaf<std::vector<std::pair<double, double>>> points;
};

/**
 * @brief 三項式ノード (条件 ? then : else)。then / else のいずれかが optional なら結果も optional (採用した側の
 *        nullopt がそのまま結果になる)。
 * @invariant Then と Else の value_type は optional を剥がして同一 (static_assert で強制)。
 * @note 評価時は短絡し、条件値に応じて then / else の採用側のみを評価する。
 */
template <class Cond, class Then, class Else>
struct TernaryVarExpr {
    Cond cond;
    Then then_;
    Else else_;

    static_assert(std::is_same_v<typename Cond::value_type, bool>,
                  "TernaryVarExpr の条件は bool の式です (optional<bool> の条件はビルダ If が ValueOr で包みます)。");
    static_assert(
        detail::SameUnwrappedValueType<typename Then::value_type, typename Else::value_type>,
        "If の then/else の value_type (optional を剥がして) が同じ型ではありません。ライブラリは型を揃えません。"
        "式は Cast<T>() で変換点を明示し、値は相手の枝と同じ型で書いてください (If(c, x, std::int64_t{0}))。");

    using value_type = detail::LiftIfT<raden::util::UnwrapOptionalT<typename Then::value_type>,
                                       raden::util::IsOptionalV<typename Then::value_type> ||
                                           raden::util::IsOptionalV<typename Else::value_type>>;
};

/**
 * @brief 明示型変換式ノード。nullopt は伝播する。
 * @tparam To 変換先の算術型。
 * @invariant value_type は To (オペランドが optional なら optional<To>)。
 */
template <class To, class Operand>
struct CastExpr {
    Operand operand;
    static constexpr bool is_lifted = raden::util::IsOptionalV<typename Operand::value_type>;
    using value_type = detail::LiftIfT<To, is_lifted>;
};

/**
 * @brief 構造体値の式からデータメンバを取り出す式ノード。
 * @invariant value_type は M。オペランドかメンバの一方が optional なら、M の optional を剥がした型の optional
 *            (1 段に平坦化する。欠損レコードと欠損フィールドは同じ nullopt で、nullopt は伝播する)。
 */
template <class Operand, class Member>
struct FieldExpr {
    Operand operand;
    Member member;
    std::size_t offset;
    using object_type = raden::util::UnwrapOptionalT<typename Operand::value_type>;
    using member_type = std::remove_cvref_t<decltype(std::declval<const object_type&>().*std::declval<Member>())>;
    static constexpr bool is_operand_optional = raden::util::IsOptionalV<typename Operand::value_type>;
    static constexpr bool is_lifted = is_operand_optional || raden::util::IsOptionalV<member_type>;
    using bare_type = raden::util::UnwrapOptionalT<member_type>;
    using value_type = detail::LiftIfT<bare_type, is_lifted>;
};

/**
 * @brief 添字付きの式の葉になる選択記述子 (表をキーの添字付きの式で引く `Select`)。要素 k の値は表をキー式の値
 *        key_k で引いた値。
 */
template <class X>
concept IndexedLeafDescriptor = requires {
    typename std::remove_cvref_t<X>::table_type;
    typename std::remove_cvref_t<X>::keys_type;
    typename std::remove_cvref_t<X>::index_key_type;
    typename std::remove_cvref_t<X>::value_type;
};

/**
 * @brief optional 値の式を既定値で解いて式に載せるノード。源の値が nullopt のとき fallback の値を返す。
 * @invariant value_type は T (Fallback が optional なら `std::optional<T>`)。
 */
template <class Source, class Fallback>
struct ValueOrExpr {
    static_assert(IsVarExprV<Source> && raden::util::IsOptionalV<typename Source::value_type>,
                  "ValueOr の源は optional の値を持つ式でなければなりません。");
    static_assert(
        IsVarExprV<Fallback> &&
            detail::SameUnwrappedValueType<typename Source::value_type, typename Fallback::value_type>,
        "ValueOr の源と既定値の value_type (optional を剥がして) が同じ型ではありません。ライブラリは型を"
        "揃えません。既定値は源と同じ型で書くか (ValueOr(x, std::int64_t{0}))、Cast<T>() で明示してください。");
    using value_type = detail::LiftIfT<raden::util::UnwrapOptionalT<typename Source::value_type>,
                                       raden::util::IsOptionalV<typename Fallback::value_type>>;
    Source source;
    Fallback fallback;
};

/**
 * @brief optional 値の式の値の有無を bool に写すノード。
 * @invariant value_type は bool。
 */
template <class Source>
struct HasValueExpr {
    static_assert(IsVarExprV<Source> && raden::util::IsOptionalV<typename Source::value_type>,
                  "HasValue の源は optional の値を持つ式でなければなりません。");
    Source source;
    using value_type = bool;
};

/**
 * @brief 構造の空の印: 要素ごとの式が、要素数 0 の配列からも組まれうることを集約へ伝えるノード。値は源の式のまま。
 * @tparam Source 源の式ノード型 (添字付きの式)。
 * @invariant value_type は源と同じ。
 */
template <class Source>
struct MaybeEmptyExpr {
    static_assert(IsVarExprV<Source>, "MaybeEmpty の源は式でなければなりません。");
    Source source;
    using value_type = typename Source::value_type;
};

namespace detail {
template <class Node>
struct ExprChildren {};
template <ExprOp Op, class L, class R>
struct ExprChildren<VarExpr<Op, L, R>> {
    static auto Of(auto& node) noexcept { return std::tie(node.lhs, node.rhs); }
};
template <ExprOp Op, class T>
struct ExprChildren<UnaryVarExpr<Op, T>> {
    static auto Of(auto& node) noexcept { return std::tie(node.operand); }
};
template <class O>
struct ExprChildren<PiecewiseLinearExpr<O>> {
    static auto Of(auto& node) noexcept { return std::tie(node.operand, node.points); }
};
template <class C, class T, class E>
struct ExprChildren<TernaryVarExpr<C, T, E>> {
    static auto Of(auto& node) noexcept { return std::tie(node.cond, node.then_, node.else_); }
};
template <class To, class O>
struct ExprChildren<CastExpr<To, O>> {
    static auto Of(auto& node) noexcept { return std::tie(node.operand); }
};
template <class O, class M>
struct ExprChildren<FieldExpr<O, M>> {
    static auto Of(auto& node) noexcept { return std::tie(node.operand); }
};
template <class S, class F>
struct ExprChildren<ValueOrExpr<S, F>> {
    static auto Of(auto& node) noexcept { return std::tie(node.source, node.fallback); }
};
template <class S>
struct ExprChildren<HasValueExpr<S>> {
    static auto Of(auto& node) noexcept { return std::tie(node.source); }
};
template <class S>
struct ExprChildren<MaybeEmptyExpr<S>> {
    static auto Of(auto& node) noexcept { return std::tie(node.source); }
};

template <class E>
concept InnerExprNode = requires(E& node) { ExprChildren<std::remove_const_t<E>>::Of(node); };

template <class E>
using ExprChildTupleT = decltype(ExprChildren<E>::Of(std::declval<const E&>()));

template <InnerExprNode E, class Fn>
decltype(auto) ApplyToChildren(E& node, Fn&& fn) {
    return std::apply(std::forward<Fn>(fn), ExprChildren<std::remove_const_t<E>>::Of(node));
}

template <class T>
struct IsVarExprImpl<VarLeaf<T>> : std::true_type {};
template <class T>
struct IsVarExprImpl<ConstLeaf<T>> : std::true_type {};
template <class Key, class T>
struct IsVarExprImpl<VarArrayLeaf<Key, T>> : std::true_type {};
template <class Key, class T>
struct IsVarExprImpl<ConstArrayLeaf<Key, T>> : std::true_type {};
template <IndexedLeafDescriptor S>
struct IsVarExprImpl<S> : std::true_type {};
template <class S>
struct IsVarExprImpl<EntryLeaf<S>> : std::true_type {};
template <InnerExprNode E>
struct IsVarExprImpl<E> : std::true_type {};
}  // namespace detail

namespace detail {

template <class... Keys>
struct MergeIndexKey;
template <>
struct MergeIndexKey<> {
    using type = void;
};
template <class... Rest>
struct MergeIndexKey<void, Rest...> : MergeIndexKey<Rest...> {};
template <class Key, class... Rest>
struct MergeIndexKey<Key, Rest...> {
    using Other = typename MergeIndexKey<Rest...>::type;
    static_assert(std::is_void_v<Other> || std::is_same_v<Key, Other>,
                  "添字付きの式の部分式は同一の Key 型でなければなりません。"
                  "異なるキー空間の配列は同じ式に載せられません。");
    using type = Key;
};

template <class E>
struct IndexKeyOf {
    using type = void;
};
template <class Key, class T>
struct IndexKeyOf<VarArrayLeaf<Key, T>> {
    using type = Key;
};
template <class Key, class T>
struct IndexKeyOf<ConstArrayLeaf<Key, T>> {
    using type = Key;
};
template <IndexedLeafDescriptor S>
struct IndexKeyOf<S> {
    using type = typename S::index_key_type;
};
template <class Children>
struct ChildIndexKey;
template <class... C>
struct ChildIndexKey<std::tuple<C...>> : MergeIndexKey<typename IndexKeyOf<std::remove_cvref_t<C>>::type...> {};
template <InnerExprNode E>
struct IndexKeyOf<E> : ChildIndexKey<ExprChildTupleT<E>> {};

template <class X>
struct IsVar : std::false_type {};
template <class T>
struct IsVar<Var<T>> : std::true_type {};

template <class X>
struct IsVarIdVector : std::false_type {};
template <class Key, class T>
struct IsVarIdVector<raden::util::IdVector<Key, Var<T>>> : std::true_type {};

}  // namespace detail

/** @brief 式木の添字のキー型 (配列を含まなければ void)。 */
template <class E>
using IndexKeyOfT = typename detail::IndexKeyOf<std::remove_cvref_t<E>>::type;

template <class E>
inline constexpr bool IsIndexedExprV = !std::is_void_v<IndexKeyOfT<E>>;

template <class E>
concept ScalarExpr = IsVarExprV<E> && !IsIndexedExprV<E>;

/**
 * @brief 配列の葉を含む式ノード型 (キーごとに評価される要素ごとの式) を要求する concept。
 * @note スカラーの定数・スカラーの変数の部分式はキー全体へブロードキャストされる。optional 値の葉は演算子を透過し、
 *       式も optional 値になる。
 */
template <class E>
concept IndexedExpr = IsVarExprV<E> && IsIndexedExprV<E>;

/** @brief bool の消費点 (If の条件・Filter・CountIf・AnyOf・AllOf・AddConstr) が受ける値型の concept。 */
template <class V>
concept BoolCondition = std::same_as<V, bool> || std::same_as<V, std::optional<bool>>;

namespace detail {
template <bool kNullAs, BoolCondition V>
constexpr bool ReadCondition(const V& v) noexcept {
    if constexpr (raden::util::IsOptionalV<V>) {
        return v.value_or(kNullAs);
    } else {
        return v;
    }
}
}  // namespace detail

/**
 * @brief 式ノード型、単一の Var、または単一の定数 Const (式の側) を要求する concept。
 * @note 定数 `Const<T>` の型の規則は変数と同じ。配列は添字で引いた葉 (`x[t]`) として式に入り、配列そのものや
 *       変数の並び (`IdVector` / `std::vector`) は満たさない。
 */
template <class T>
concept ExprSide =
    IsVarExprV<std::remove_cvref_t<T>> || detail::IsVar<std::remove_cvref_t<T>>::value || detail::IsConstV<T>;

namespace detail {
template <class T>
inline constexpr bool IsValueOperandShapeV =
    CblsVarType<T> && !ExprSide<T> && !IsVarLikeV<T> && !raden::util::IsIdVectorV<T> && !IsIndexingTypeV<T> &&
    !InputDescriptor<T> && std::is_copy_constructible_v<T> && !std::is_array_v<T> && !std::is_pointer_v<T>;
template <class T>
inline constexpr bool IsValueOperandV =
    IsValueOperandShapeV<T> && IsValueOperandShapeV<raden::util::UnwrapOptionalT<T>> &&
    !raden::util::IsOptionalV<raden::util::UnwrapOptionalT<T>>;
}  // namespace detail

/** @brief ExprSide に加え、定数になれる値 (算術スカラー・StrongId・構造体等) も受け入れる concept。 */
template <class T>
concept ExprOperand = ExprSide<T> || detail::IsValueOperandV<std::remove_cvref_t<T>>;

namespace detail {

template <class T>
VarLeaf<T> WrapOperand(const Var<T>& h) noexcept(std::is_nothrow_copy_constructible_v<Var<T>>) {
    return {h};
}

template <class T>
ConstLeaf<T> WrapOperand(const Const<T>& constant) {
    detail::CheckIssued(detail::Issuer::Of(constant.GetModelId()), "式に置く定数", detail::IssuedKind::Const);
    if constexpr (std::is_arithmetic_v<raden::util::UnwrapOptionalT<T>>) {
        return {constant.Value(), detail::Issuer::Of(constant.GetModelId())};
    } else if constexpr (detail::kSharesConstValue<T>) {
        return detail::MakeConstLeaf<T>(constant.SharedValue(), constant.GetConstantId(),
                                        detail::Issuer::Of(constant.GetModelId()));
    } else {
        return detail::MakeConstLeaf<T>(constant.Value(), constant.GetConstantId(),
                                        detail::Issuer::Of(constant.GetModelId()));
    }
}

template <class T>
    requires IsVarExprV<std::remove_cvref_t<T>>
const T& WrapOperand(const T& e) noexcept {
    return e;
}

template <CblsScalar U>
U CheckFiniteLiteral(const U u) {
    if constexpr (std::is_floating_point_v<U>) {
        if (!std::isfinite(u)) [[unlikely]] {
            throw raden::util::Exception("式の定数が非有限値 (NaN / ±Inf) です。");
        }
    }
    return u;
}

template <class Target, class T>
auto MakeConstLeafAs(const T& x) {
    using Raw = std::remove_cvref_t<T>;
    static_assert(!std::is_same_v<Raw, std::nullopt_t>,
                  "std::nullopt は If の枝 (If(cond, x, std::nullopt)) にだけ置けます。"
                  "「無」との比較は HasValue(expr) で表してください。");
    using Inner = raden::util::UnwrapOptionalT<Raw>;
    if constexpr (std::is_arithmetic_v<Inner>) {
        static_assert(CblsScalar<Inner>,
                      "文字型は式のオペランドに使用できません。式の値域は数値型のみをサポートします。");
        static_assert(
            CblsScalar<Target>,
            "スカラーの定数は非算術型 (構造体等) の式とは組み合わせられません。同じ型の値を式に載せてください。");
        static_assert(
            detail::SameUnwrappedValueType<Inner, Target>,
            "スカラーの値の型が相手の式の value_type と違います。ライブラリは値の型を変えません。相手と同じ型の"
            "値で書くか (x + std::int64_t{1}、d > 3.0)、Cast<T>() で変換点を明示してください。");
        if constexpr (raden::util::IsOptionalV<Raw>) {
            std::optional<Target> value;
            if (x.has_value()) value = CheckFiniteLiteral(*x);
            return detail::MakeLiteralConstLeaf<std::optional<Target>>(value);
        } else {
            return detail::MakeLiteralConstLeaf<Target>(CheckFiniteLiteral(x));
        }
    } else {
        static_assert(detail::SameUnwrappedValueType<Inner, Target>,
                      "非算術型 (StrongId・構造体等) の定数は同じ型の式にだけ載せられます (型の変換はしません)。");
        return detail::MakeLiteralConstLeaf<Raw>(x);
    }
}

template <class T>
    requires IsValueOperandV<std::remove_cvref_t<T>>
auto WrapOperand(const T& v) noexcept(
    std::is_arithmetic_v<raden::util::UnwrapOptionalT<std::remove_cvref_t<T>>>
        ? !std::is_floating_point_v<raden::util::UnwrapOptionalT<std::remove_cvref_t<T>>>
        : !detail::kSharesConstValue<std::remove_cvref_t<T>> &&
              std::is_nothrow_copy_constructible_v<std::remove_cvref_t<T>>) {
    using Raw = std::remove_cvref_t<T>;
    using Inner = raden::util::UnwrapOptionalT<Raw>;
    if constexpr (!std::is_arithmetic_v<Inner>) {
        return detail::MakeLiteralConstLeaf<Raw>(v);
    } else {
        return MakeConstLeafAs<Inner>(v);
    }
}

template <raden::util::StrongIdType Key, class T>
    requires(!IsVarArrayV<T>)
VarArrayLeaf<Key, T> WrapOperand(const VarArray<Key, T>& array) {
    detail::CheckIssued(detail::Issuer::Of(array.GetModelId()), "式に置く変数配列", detail::IssuedKind::Array);
    return detail::MakeVarArrayLeaf(detail::VarsOf(array));
}

template <raden::util::StrongIdType Key, class V>
    requires(!IsConstArrayV<V>)
ConstArrayLeaf<Key, V> WrapOperand(const ConstArray<Key, V>& array) {
    detail::CheckIssued(detail::Issuer::Of(array.GetModelId()), "式に置く定数配列", detail::IssuedKind::Array);
    return detail::MakeConstArrayLeaf(array.SharedValues(), array.GetConstantId(),
                                      detail::Issuer::Of(array.GetModelId()));
}

template <class T>
inline constexpr bool IsNothrowWrappableV =
    noexcept(WrapOperand(std::declval<const T&>())) &&
    std::is_nothrow_copy_constructible_v<std::remove_cvref_t<decltype(WrapOperand(std::declval<const T&>()))>>;

template <class X>
using WrappedT = std::remove_cvref_t<decltype(WrapOperand(std::declval<const std::remove_cvref_t<X>&>()))>;

template <class F>
using LeafValueT = typename WrappedT<F>::value_type;

template <class V>
concept SummableLeafValue = !std::same_as<raden::util::UnwrapOptionalT<V>, bool> &&
                            requires(raden::util::UnwrapOptionalT<V> a, raden::util::UnwrapOptionalT<V> b) {
                                { a - b } -> std::convertible_to<raden::util::UnwrapOptionalT<V>>;
                                { a += b } -> std::same_as<raden::util::UnwrapOptionalT<V>&>;
                            };

template <class V>
concept AccumulableLeafValue = !std::same_as<raden::util::UnwrapOptionalT<V>, bool> &&
                               requires(raden::util::UnwrapOptionalT<V> a, raden::util::UnwrapOptionalT<V> b) {
                                   { a += b } -> std::same_as<raden::util::UnwrapOptionalT<V>&>;
                               };

template <class V>
concept OrderedLeafValue = !std::same_as<raden::util::UnwrapOptionalT<V>, bool> &&
                           std::totally_ordered<raden::util::UnwrapOptionalT<V>>;

template <class V>
concept RankLeafValue = std::is_arithmetic_v<raden::util::UnwrapOptionalT<V>> &&
                        !std::same_as<raden::util::UnwrapOptionalT<V>, bool>;

template <class V>
concept RangeLeafValue =
    CblsScalar<raden::util::UnwrapOptionalT<V>> && !std::same_as<raden::util::UnwrapOptionalT<V>, bool>;

template <class V>
concept DistinctLeafValue =
    std::equality_comparable<raden::util::UnwrapOptionalT<V>> &&
    (raden::util::DeterministicHashable<raden::util::UnwrapOptionalT<V>> ||
     requires(const raden::util::UnwrapOptionalT<V>& v) { std::hash<raden::util::UnwrapOptionalT<V>>{}(v); });

template <class Target, class T>
auto WrapOperandAs(const T& x) noexcept(IsNothrowWrappableV<T>) {
    using Raw = std::remove_cvref_t<T>;
    if constexpr (IsValueOperandV<Raw> && !std::is_void_v<Target>) {
        return MakeConstLeafAs<raden::util::UnwrapOptionalT<Target>>(x);
    } else {
        return WrapOperand(x);
    }
}

template <class L, class R>
struct PeerValueType {
    using type = void;
};
template <class L, class R>
    requires(IsValueOperandV<std::remove_cvref_t<L>> && !IsValueOperandV<std::remove_cvref_t<R>>)
struct PeerValueType<L, R> {
    using type = typename WrappedT<R>::value_type;
};
template <class L, class R>
    requires(!IsValueOperandV<std::remove_cvref_t<L>> && IsValueOperandV<std::remove_cvref_t<R>>)
struct PeerValueType<L, R> {
    using type = typename WrappedT<L>::value_type;
};
template <class L, class R>
using PeerValueTypeT = typename PeerValueType<L, R>::type;

template <class X>
inline constexpr bool IsNulloptV = std::is_same_v<std::remove_cvref_t<X>, std::nullopt_t>;

template <class T, class E>
struct IfBranchPeer {
    using type = PeerValueTypeT<T, E>;
};
template <class T, class E>
    requires(!IsNulloptV<T> && IsNulloptV<E>)
struct IfBranchPeer<T, E> {
    using type = typename WrappedT<T>::value_type;
};
template <class T, class E>
    requires(IsNulloptV<T> && !IsNulloptV<E>)
struct IfBranchPeer<T, E> {
    using type = typename WrappedT<E>::value_type;
};
template <class T, class E>
    requires(IsNulloptV<T> && IsNulloptV<E>)
struct IfBranchPeer<T, E> {
    using type = void;
};
template <class T, class E>
using IfBranchPeerT = typename IfBranchPeer<T, E>::type;

template <class X>
inline constexpr bool IsNothrowBranchV = [] {
    if constexpr (IsNulloptV<X>) {
        return true;
    } else {
        return IsNothrowWrappableV<X>;
    }
}();

template <class Peer, class X>
auto WrapBranchAs(const X& x) noexcept(IsNothrowBranchV<X>) {
    if constexpr (IsNulloptV<X>) {
        return detail::MakeLiteralConstLeaf<std::optional<raden::util::UnwrapOptionalT<Peer>>>(std::nullopt);
    } else {
        return WrapOperandAs<Peer>(x);
    }
}

}  // namespace detail

/**
 * @brief 二項演算子 (+ - * / % == != < > <= >= && ||) を式の側に定義するマクロ。VarExpr ノードを返す。
 * @complexity 構築 O(N + A) (N は両部分式の合計ノード数、A は両部分式の配列の葉の要素数の和)。部分式を値で
 *             写す。動的確保は、変数配列の葉・選択の葉の写しと、非算術の値の定数化で起こりうる。
 * @throws raden::util::Exception 浮動小数の値のオペランドが非有限値 (NaN / ±Inf) の場合 (構築時に常時検査)。
 * @throws raden::util::Exception (Debug 限定、評価時) 比較 (== != < > <= >=) の辺が浮動小数の非有限値の場合、
 *         または浮動小数の算術の結果が非有限値の場合。
 * @note / と % の評価時に除数が 0 なら、Debug では送出する。浮動小数点型の / は除数が非有限値 (NaN / ±inf)
 *       でも送出する。Release では検査せず、除数が 0 なら整数型では未定義動作、浮動小数点型では ±inf / NaN となる。
 *       構築時は除数の 0 を検査しない。
 * @note && と || は評価時に短絡し、左辺で結果が確定すれば右辺を評価しない。
 * @note optional を透過する && と || は SQL と同じ Kleene の 3 値論理で読む。片側が確定値 (&& は false、|| は true)
 *       なら他方の nullopt に依らずその値 (`false && nullopt` は false、`true || nullopt` は true)、それ以外で
 *       いずれかが nullopt なら nullopt。
 * @note 整数の算術は 64 bit 未満の型でも結果を宣言の value_type に戻す (C++ の整数昇格の型にしない)。加減乗除の
 *       オーバーフロー (符号付きは未定義動作、符号なしは wrap) は value_type の幅で Debug では評価時に送出し、
 *       Release では検査しない。剰余の溢れ (符号付きの最小値 % -1) も同じ。
 */
#define RADEN_DEFINE_VAR_EXPR_BINARY_OP(op_symbol, op_enum)                                                        \
    template <ExprOperand L, ExprOperand R>                                                                            \
        requires(ExprSide<L> || ExprSide<R>)                                                                           \
    auto operator op_symbol(const L& lhs,                                                                              \
                            const R& rhs) noexcept(detail::IsNothrowWrappableV<L> && detail::IsNothrowWrappableV<R>) { \
        using Peer = detail::PeerValueTypeT<L, R>;                                                                     \
        auto wl = detail::WrapOperandAs<Peer>(lhs);                                                                    \
        auto wr = detail::WrapOperandAs<Peer>(rhs);                                                                    \
        return VarExpr<ExprOp::op_enum, decltype(wl), decltype(wr)>{wl, wr};                                           \
    }

RADEN_DEFINE_VAR_EXPR_BINARY_OP(+, Add)
RADEN_DEFINE_VAR_EXPR_BINARY_OP(-, Sub)
RADEN_DEFINE_VAR_EXPR_BINARY_OP(*, Mul)
RADEN_DEFINE_VAR_EXPR_BINARY_OP(/, Div)
RADEN_DEFINE_VAR_EXPR_BINARY_OP(%, Mod)
RADEN_DEFINE_VAR_EXPR_BINARY_OP(==, Eq)
RADEN_DEFINE_VAR_EXPR_BINARY_OP(!=, Ne)
RADEN_DEFINE_VAR_EXPR_BINARY_OP(<, Lt)
RADEN_DEFINE_VAR_EXPR_BINARY_OP(>, Gt)
RADEN_DEFINE_VAR_EXPR_BINARY_OP(<=, Le)
RADEN_DEFINE_VAR_EXPR_BINARY_OP(>=, Ge)
RADEN_DEFINE_VAR_EXPR_BINARY_OP(&&, And)
RADEN_DEFINE_VAR_EXPR_BINARY_OP(||, Or)

#undef RADEN_DEFINE_VAR_EXPR_BINARY_OP

/**
 * @brief 単項否定 (-expr)。
 * @complexity 構築 O(N + A) (N はオペランドの部分式のノード数、A はその配列の葉の要素数の和)。
 * @note 符号付き整数の最小値の反転は Debug では評価時に送出する。
 */
template <ExprSide T>
auto operator-(const T& operand) noexcept(detail::IsNothrowWrappableV<T>) {
    auto w = detail::WrapOperand(operand);
    return UnaryVarExpr<ExprOp::Neg, decltype(w)>{w};
}

/**
 * @brief 論理否定 (!expr)。
 * @complexity 構築 O(N + A) (N はオペランドの部分式のノード数、A はその配列の葉の要素数の和)。
 */
template <ExprSide T>
auto operator!(const T& operand) noexcept(detail::IsNothrowWrappableV<T>) {
    auto w = detail::WrapOperand(operand);
    return UnaryVarExpr<ExprOp::Not, decltype(w)>{w};
}

/**
 * @brief 絶対値 |x|。
 * @complexity 構築 O(N + A) (N はオペランドの部分式のノード数、A はその配列の葉の要素数の和)。
 * @note 符号付き整数の最小値は Debug では評価時に送出し、Release では未定義動作となる。
 */
template <ExprSide T>
auto Abs(const T& operand) noexcept(detail::IsNothrowWrappableV<T>) {
    auto w = detail::WrapOperand(operand);
    return UnaryVarExpr<ExprOp::Abs, decltype(w)>{w};
}

/**
 * @brief 二乗 x^2。`x * x` と同じ値で、オペランドは 1 回だけ評価する。
 * @complexity 構築 O(N + A) (N はオペランドの部分式のノード数、A はその配列の葉の要素数の和)。
 * @throws raden::util::Exception (Debug 限定、評価時) 整数の二乗が value_type の幅で溢れるとき、または浮動小数の
 *         結果が非有限のとき。
 */
template <ExprSide T>
auto Pow2(const T& operand) noexcept(detail::IsNothrowWrappableV<T>) {
    auto w = detail::WrapOperand(operand);
    return UnaryVarExpr<ExprOp::Pow2, decltype(w)>{w};
}

/**
 * @brief 平方根。戻り値型は、浮動小数のオペランドなら同じ浮動小数型、整数のオペランドなら double。
 * @complexity 構築 O(N + A) (N はオペランドの部分式のノード数、A はその配列の葉の要素数の和)。
 * @throws raden::util::Exception (Debug 限定、評価時) 結果が非有限 (オペランドが負・NaN・+Inf) のとき。
 */
template <ExprSide T>
auto Sqrt(const T& operand) noexcept(detail::IsNothrowWrappableV<T>) {
    auto w = detail::WrapOperand(operand);
    return UnaryVarExpr<ExprOp::Sqrt, decltype(w)>{w};
}

/**
 * @brief 自然対数。戻り値型は、浮動小数のオペランドなら同じ浮動小数型、整数のオペランドなら double。
 * @complexity 構築 O(N + A) (N はオペランドの部分式のノード数、A はその配列の葉の要素数の和)。
 * @throws raden::util::Exception (Debug 限定、評価時) 結果が非有限 (オペランドが 0・負・NaN・+Inf) のとき。
 */
template <ExprSide T>
auto Log(const T& operand) noexcept(detail::IsNothrowWrappableV<T>) {
    auto w = detail::WrapOperand(operand);
    return UnaryVarExpr<ExprOp::Log, decltype(w)>{w};
}

/**
 * @brief 指数関数 e^x。戻り値型は、浮動小数のオペランドなら同じ浮動小数型、整数のオペランドなら double。
 * @complexity 構築 O(N + A) (N はオペランドの部分式のノード数、A はその配列の葉の要素数の和)。
 * @throws raden::util::Exception (Debug 限定、評価時) 浮動小数のオペランドが非有限のとき、または結果が
 *   非有限 (オーバーフロー) のとき。
 */
template <ExprSide T>
auto Exp(const T& operand) noexcept(detail::IsNothrowWrappableV<T>) {
    auto w = detail::WrapOperand(operand);
    return UnaryVarExpr<ExprOp::Exp, decltype(w)>{w};
}

namespace detail {
template <ExprOp Op, class W>
auto MakeRoundingExpr(W operand) noexcept(std::is_nothrow_move_constructible_v<W>) {
    using Bare = raden::util::UnwrapOptionalT<typename W::value_type>;
    if constexpr (std::is_integral_v<Bare> && !std::is_same_v<Bare, bool>) {
        return operand;
    } else {
        return UnaryVarExpr<Op, W>{std::move(operand)};
    }
}
}  // namespace detail

/**
 * @brief 最も近い整数への丸め (0.5 は 0 から遠い側へ。std::round と同じ)。戻り値型はオペランドと同型。整数の
 *        オペランドならオペランドの式をそのまま返す。
 * @complexity 構築 O(N + A) (N はオペランドの部分式のノード数、A はその配列の葉の要素数の和)。
 * @throws raden::util::Exception (Debug 限定、評価時) 浮動小数のオペランドが非有限値 (NaN / ±Inf) のとき。
 */
template <ExprSide T>
auto Round(const T& operand) noexcept(detail::IsNothrowWrappableV<T>) {
    return detail::MakeRoundingExpr<ExprOp::Round>(detail::WrapOperand(operand));
}

/**
 * @brief 床関数 (以下で最大の整数)。戻り値型はオペランドと同型。整数のオペランドならオペランドの式をそのまま返す。
 * @complexity 構築 O(N + A) (N はオペランドの部分式のノード数、A はその配列の葉の要素数の和)。
 * @throws raden::util::Exception (Debug 限定、評価時) 浮動小数のオペランドが非有限値 (NaN / ±Inf) のとき。
 */
template <ExprSide T>
auto Floor(const T& operand) noexcept(detail::IsNothrowWrappableV<T>) {
    return detail::MakeRoundingExpr<ExprOp::Floor>(detail::WrapOperand(operand));
}

/**
 * @brief 天井関数 (以上で最小の整数)。戻り値型はオペランドと同型。整数のオペランドならオペランドの式をそのまま返す。
 * @complexity 構築 O(N + A) (N はオペランドの部分式のノード数、A はその配列の葉の要素数の和)。
 * @throws raden::util::Exception (Debug 限定、評価時) 浮動小数のオペランドが非有限値 (NaN / ±Inf) のとき。
 */
template <ExprSide T>
auto Ceil(const T& operand) noexcept(detail::IsNothrowWrappableV<T>) {
    return detail::MakeRoundingExpr<ExprOp::Ceil>(detail::WrapOperand(operand));
}

/**
 * @brief 冪乗 base^exp。戻り値型は、浮動小数のオペランドなら同じ浮動小数型、整数のオペランドなら double。
 * @complexity 構築 O(N + A) (N は両部分式の合計ノード数、A は両部分式の配列の葉の要素数の和)。
 * @throws raden::util::Exception 浮動小数の値のオペランドが非有限値 (NaN / ±Inf) の場合 (構築時に常時検査)。
 * @throws raden::util::Exception (Debug 限定、評価時) 浮動小数の底か指数が非有限値の場合、または結果が非有限値
 *         (負の底と非整数の指数などの域外入力の NaN・溢れ) の場合。
 * @note 評価時は std::pow に委譲する。Release では非有限の結果もそのまま返す。
 */
template <ExprOperand L, ExprOperand R>
    requires(ExprSide<L> || ExprSide<R>)
auto Pow(const L& base, const R& exp) noexcept(detail::IsNothrowWrappableV<L> && detail::IsNothrowWrappableV<R>) {
    using Peer = detail::PeerValueTypeT<L, R>;
    auto wl = detail::WrapOperandAs<Peer>(base);
    auto wr = detail::WrapOperandAs<Peer>(exp);
    return VarExpr<ExprOp::Pow, decltype(wl), decltype(wr)>{wl, wr};
}

/**
 * @brief 2 値の最大値 max(lhs, rhs)。戻り値型は両辺の value_type。
 * @complexity 構築 O(N + A) (N は両部分式の合計ノード数、A は両部分式の配列の葉の要素数の和)。
 * @throws raden::util::Exception 浮動小数の値のオペランドが非有限値 (NaN / ±Inf) の場合 (構築時に常時検査)。
 * @throws raden::util::Exception (Debug 限定、評価時) 浮動小数の辺が非有限値 (NaN / ±Inf) のとき。
 * @note 評価時は std::max に委譲し、同値のときは左辺を返す (±0.0 は区別しない)。
 */
template <ExprOperand L, ExprOperand R>
    requires(ExprSide<L> || ExprSide<R>)
auto Max(const L& lhs, const R& rhs) noexcept(detail::IsNothrowWrappableV<L> && detail::IsNothrowWrappableV<R>) {
    using Peer = detail::PeerValueTypeT<L, R>;
    auto wl = detail::WrapOperandAs<Peer>(lhs);
    auto wr = detail::WrapOperandAs<Peer>(rhs);
    return VarExpr<ExprOp::Max, decltype(wl), decltype(wr)>{wl, wr};
}

/**
 * @brief 2 値の最小値 min(lhs, rhs)。戻り値型は両辺の value_type。
 * @complexity 構築 O(N + A) (N は両部分式の合計ノード数、A は両部分式の配列の葉の要素数の和)。
 * @throws raden::util::Exception 浮動小数の値のオペランドが非有限値 (NaN / ±Inf) の場合 (構築時に常時検査)。
 * @throws raden::util::Exception (Debug 限定、評価時) 浮動小数の辺が非有限値 (NaN / ±Inf) のとき。
 * @note 評価時は std::min に委譲し、同値のときは左辺を返す (±0.0 は区別しない)。
 */
template <ExprOperand L, ExprOperand R>
    requires(ExprSide<L> || ExprSide<R>)
auto Min(const L& lhs, const R& rhs) noexcept(detail::IsNothrowWrappableV<L> && detail::IsNothrowWrappableV<R>) {
    using Peer = detail::PeerValueTypeT<L, R>;
    auto wl = detail::WrapOperandAs<Peer>(lhs);
    auto wr = detail::WrapOperandAs<Peer>(rhs);
    return VarExpr<ExprOp::Min, decltype(wl), decltype(wr)>{wl, wr};
}

namespace detail {
inline void CheckPiecewiseLinearPoints(const std::vector<std::pair<double, double>>& points) {
    const std::size_t n = points.size();
    if (!(2 <= n)) [[unlikely]] {
        throw raden::util::Exception("PiecewiseLinear の折れ点は 2 つ以上必要です。");
    }
    for (const auto& [x, y] : points) {
        if (!std::isfinite(x) || !std::isfinite(y)) [[unlikely]] {
            throw raden::util::Exception("PiecewiseLinear の折れ点に非有限値 (NaN / ±Inf) が含まれています。");
        }
    }
    for (std::size_t i = 0; i + 1 < n; ++i) {
        if (!(points[i].first <= points[i + 1].first)) [[unlikely]] {
            throw raden::util::Exception("PiecewiseLinear の折れ点の x が非減少になっていません。");
        }
        if (!std::isfinite(points[i + 1].first - points[i].first)) [[unlikely]] {
            throw raden::util::Exception(
                std::format("PiecewiseLinear の隣り合う折れ点の x の幅が double の範囲を超えます。x = {}, {}",
                            points[i].first, points[i + 1].first));
        }
    }
    for (std::size_t i = 0; i + 2 < n; ++i) {
        if (points[i].first == points[i + 2].first) [[unlikely]] {
            throw raden::util::Exception(
                std::format("PiecewiseLinear の同じ x に置ける折れ点は 2 つまでです。x = {}", points[i].first));
        }
    }
    if (points[0].first == points[1].first || points[n - 2].first == points[n - 1].first) [[unlikely]] {
        throw raden::util::Exception(
            "PiecewiseLinear の両端の折れ点は x が重複してはなりません (外挿の傾きが決まらない)。");
    }
}
}  // namespace detail

/**
 * @brief 定数の折れ点による区分線形関数 PiecewiseLinear(x, points)。戻り値型は double (オペランドが optional の式なら
 *        optional<double>)。折れ点 (x_i, y_i) の間を線形補間し、両端の外側は端の区間の傾きで外挿する。同じ x に
 *        2 点を置くと不連続点になり、その x ちょうどでは後ろの点の値をとる (右連続)。
 * @throws raden::util::Exception 折れ点が 2 つ未満、座標に非有限値を含む、x が非減少でない、隣り合う折れ点の x の
 * 幅が double で溢れる、同じ x に 3 点以上ある、 または両端の x が重複するとき (無条件検査、モデル構築フェーズ)。
 * @throws raden::util::Exception (Debug 限定、評価時) x が非有限、x が double で正確に表せない整数
 * (double へ変換して戻すと値が変わる。絶対値が 2^53 を超える整数の一部)、または外挿の結果が非有限のとき
 * (文言は `PiecewiseLinear` を名指しする)。
 * @note 同じ内容の折れ点の表を使う式は同じ形になる。
 * @complexity 構築 O(N + A + B) (N はオペランドの部分式のノード数、A はその配列の葉の要素数の和、B は折れ点の数)、
 *   評価 O(log B)。
 *   想定規模は折れ点の数 B = 2〜10³ (典型 2〜10)。
 */
template <ExprSide E>
auto PiecewiseLinear(const E& operand, std::vector<std::pair<double, double>> points) {
    auto w = detail::WrapOperand(operand);
    using V = raden::util::UnwrapOptionalT<typename std::remove_cvref_t<decltype(w)>::value_type>;
    static_assert(std::is_arithmetic_v<V> && !std::is_same_v<V, bool>,
                  "PiecewiseLinear のオペランドは bool 以外の算術型の式でなければなりません。");
    detail::CheckPiecewiseLinearPoints(points);
    return PiecewiseLinearExpr<decltype(w)>{w, detail::MakeLiteralConstLeaf(std::move(points))};
}

/**
 * @brief 明示型変換 Cast<To>(expr)。
 * @throws raden::util::Exception (Debug 限定、評価時) 浮動小数 → 整数の非有限・範囲外、整数 → 整数の範囲外、
 *         整数 → 浮動小数の精度落ち (往復不一致)、浮動小数 → 浮動小数の非有限化。
 * @note 評価時に static_cast を適用する。浮動小数 → 整数の切り捨て、浮動小数 → 浮動小数の丸め、整数 → bool の
 *       `!= 0` は C++ の static_cast と同じで、検査しない。
 * @complexity 構築 O(N + A) (N はオペランドの部分式のノード数、A はその配列の葉の要素数の和)。
 */
template <class To, ExprSide E>
auto Cast(const E& operand) noexcept(detail::IsNothrowWrappableV<E>) {
    static_assert(CblsScalar<To>, "Cast の変換先は文字型以外のスカラー型でなければなりません。");
    auto w = detail::WrapOperand(operand);
    return CastExpr<To, decltype(w)>{w};
}

/**
 * @brief 構造体値の式からデータメンバを取り出す Field(expr, &S::m)。
 * @throws オペランドの値型の既定構築が送出した例外。
 * @note 同じ式に同じメンバを指定すれば同じノードへ畳まれ、別のメンバ (多重継承の別々の基底の同じ相対位置にある
 *       メンバを含む) なら別のノードになる。
 * @complexity 構築 O(N + A) (N はオペランドの部分式のノード数、A はその配列の葉の要素数の和)。評価はオペランドの
 *             評価 + メンバの読み出し 1 回。
 */
template <ExprOperand E, class S, class M>
auto Field(const E& operand, M S::* member) {
    static_assert(!std::is_function_v<M>, "Field のメンバはデータメンバでなければなりません (メンバ関数は不可)。");
    auto w = detail::WrapOperand(operand);
    using Object = raden::util::UnwrapOptionalT<typename decltype(w)::value_type>;
    static_assert(std::derived_from<Object, S>,
                  "Field のメンバはオペランドの値型 (またはその基底) のデータメンバでなければなりません。");
    static_assert(std::is_default_constructible_v<Object>,
                  "Field のオペランドの値型はデフォルト構築可能でなければなりません (変数値型の契約と同じ)。");
    const Object probe{};
    const S& base = probe;
    const auto offset = static_cast<std::size_t>(reinterpret_cast<const char*>(std::addressof(base.*member)) -
                                                 reinterpret_cast<const char*>(std::addressof(probe)));
    return FieldExpr<decltype(w), M S::*>{w, member, offset};
}

/**
 * @brief optional 値の式を既定値で解いて式に載せる ValueOr(source, fallback)。
 * @throws raden::util::Exception fallback の値が非有限 (NaN / ±Inf) の場合 (構築時に常時検査)。
 * @complexity 構築は源と既定値の複製 (O(ノード数)。配列の葉は O(N))。
 */
template <ExprSide Source, ExprOperand U>
auto ValueOr(const Source& source,
             const U& fallback) noexcept(detail::IsNothrowWrappableV<Source> && detail::IsNothrowWrappableV<U>) {
    using Peer = detail::PeerValueTypeT<Source, U>;
    auto w = detail::WrapOperandAs<Peer>(source);
    using W = std::remove_cvref_t<decltype(w)>;
    static_assert(raden::util::IsOptionalV<typename W::value_type>,
                  "ValueOr の源は optional の値を持つ式 (optional 変数・optional 変数配列の葉・optional キーで引く"
                  "選択・それらの演算) でなければなりません。");
    auto f = detail::WrapOperandAs<Peer>(fallback);
    return ValueOrExpr<W, std::remove_cvref_t<decltype(f)>>{w, f};
}

/**
 * @brief optional 値の式の値の有無を bool の式に載せる HasValue(source)。
 * @complexity 構築は源の複製 (O(源のノード数)。配列の葉は O(N))。
 */
template <ExprSide Source>
auto HasValue(const Source& source) noexcept(detail::IsNothrowWrappableV<Source>) {
    auto w = detail::WrapOperand(source);
    using W = std::remove_cvref_t<decltype(w)>;
    static_assert(raden::util::IsOptionalV<typename W::value_type>,
                  "HasValue の源は optional の値を持つ式 (optional 変数・optional 変数配列の葉・optional キーで引く"
                  "選択・それらの演算) でなければなりません。");
    return HasValueExpr<W>{w};
}

/**
 * @brief 要素ごとの式に構造の空の印を付ける MaybeEmpty(source)。値の無い集約 (`Max` / `Min` / `ArgMax` /
 *        `ArgMin` / `Average` / `Median`) は印の付いた式の出力を optional にし、要素が 1 つも無ければ nullopt を返す。
 * @note 印の無い式の空の配列は、それらの集約が登録時に送出する。単位元のある集約 (`Sum` / `CountIf` / `AllOf`
 *       など) では印は何もしない。
 * @note 印の有無・位置だけが違う同じ式の登録は、出力の値型が同じなら同じ変数に解決される。
 * @complexity 構築は源の複製 (O(源のノード数)。配列の葉は O(N))。
 */
template <ExprSide Source>
auto MaybeEmpty(const Source& source) noexcept(detail::IsNothrowWrappableV<Source>) {
    auto w = detail::WrapOperand(source);
    using W = std::remove_cvref_t<decltype(w)>;
    static_assert(!std::is_void_v<typename detail::IndexKeyOf<W>::type>,
                  "MaybeEmpty の源は添字付きの式 (配列を添字で引いた葉を含む式) でなければなりません。");
    return MaybeEmptyExpr<W>{w};
}

/**
 * @brief 三項条件式 cond ? then : else。条件の nullopt は偽と読み else_val を採る (SQL の CASE WHEN と同じ)。
 * @note 片側に `std::nullopt` を置くと、その枝は「無」になり、value_type はもう片側の値型の optional になる
 *       (`If(cond, x, std::nullopt)` は SQL の `CASE WHEN cond THEN x END`)。
 * @throws raden::util::Exception 浮動小数の値のオペランドが非有限値 (NaN / ±Inf) の場合 (構築時に常時検査)。
 * @complexity 構築 O(N + A) (N は各部分式の合計ノード数、A は各部分式の配列の葉の要素数の和)。
 * @note 評価時は短絡し、条件値に応じて then_val / else_val の採用側のみが評価される。
 */
template <ExprOperand C, ExprOperand T, ExprOperand E>
    requires(ExprSide<C> || ExprSide<T> || ExprSide<E>)
auto If(const C& cond, const T& then_val, const E& else_val) noexcept(detail::IsNothrowWrappableV<C> &&
                                                                      detail::IsNothrowBranchV<T> &&
                                                                      detail::IsNothrowBranchV<E>) {
    static_assert(!(detail::IsNulloptV<T> && detail::IsNulloptV<E>),
                  "If の両方の枝を std::nullopt にはできません (値の型が定まりません)。"
                  "片方の枝に値か式を置いてください。");
    using Peer = detail::IfBranchPeerT<T, E>;
    auto wc = detail::WrapOperandAs<bool>(cond);
    using CondValue = typename decltype(wc)::value_type;
    static_assert(BoolCondition<CondValue>,
                  "If の条件は bool か optional<bool> の式でなければなりません (整数を bool と読む変換はしません)。"
                  "整数の式は比較で bool にしてください (x != std::int64_t{0}。リテラルは相手の式と同じ型で書く)。");
    auto wt = detail::WrapBranchAs<Peer>(then_val);
    auto we = detail::WrapBranchAs<Peer>(else_val);
    if constexpr (std::same_as<CondValue, std::optional<bool>>) {
        auto vc = ValueOr(wc, false);
        return TernaryVarExpr<decltype(vc), decltype(wt), decltype(we)>{vc, wt, we};
    } else if constexpr (std::same_as<CondValue, bool>) {
        return TernaryVarExpr<decltype(wc), decltype(wt), decltype(we)>{wc, wt, we};
    }
}

namespace detail {

struct CollectByValue {
    template <class X>
    static auto Wrap(const X& leaf) {
        return std::make_tuple(leaf);
    }
};

struct CollectByRef {
    template <class X>
    static std::tuple<const X&> Wrap(const X& leaf) {
        return std::tuple<const X&>(leaf);
    }
};

template <class Collector, class T>
auto CollectVarsWith(const VarLeaf<T>&);
template <class Collector, class T>
auto CollectVarsWith(const ConstLeaf<T>&);
template <class Collector, class Key, class T>
auto CollectVarsWith(const VarArrayLeaf<Key, T>&);
template <class Collector, class Key, class T>
auto CollectVarsWith(const ConstArrayLeaf<Key, T>&);
template <class Collector, IndexedLeafDescriptor S>
auto CollectVarsWith(const S&);
template <class Collector, class S>
auto CollectVarsWith(const EntryLeaf<S>&);
template <class Collector, InnerExprNode E>
auto CollectVarsWith(const E&);

template <class Collector, class T>
auto CollectVarsWith(const VarLeaf<T>& leaf) {
    return Collector::Wrap(leaf.var);
}

template <class Collector, class T>
auto CollectVarsWith(const ConstLeaf<T>&) {
    return std::tuple<>();
}

template <class Collector, class Key, class T>
auto CollectVarsWith(const VarArrayLeaf<Key, T>& leaf) {
    return Collector::Wrap(detail::LeafVarsOf(leaf));
}

template <class Collector, class Key, class T>
auto CollectVarsWith(const ConstArrayLeaf<Key, T>&) {
    return std::tuple<>();
}

template <class Collector, IndexedLeafDescriptor S>
auto CollectVarsWith(const S& selection) {
    return Collector::Wrap(selection);
}

template <class Collector, class S>
auto CollectVarsWith(const EntryLeaf<S>& leaf) {
    const auto var = detail::EntryVarOf(leaf);
    if (var.GetVarId().IsUndefined()) [[unlikely]] {
        throw raden::util::Exception(
            "単一のキーで引いた表の要素 (w[k]) を含む式は、モデルの外から読めません。登録 API に渡すか、ToVar で変数に"
            "してから読んでください。");
    }
    return std::make_tuple(var);
}

template <class Collector, InnerExprNode E>
auto CollectVarsWith(const E& expr) {
    return ApplyToChildren(expr,
                           [](const auto&... child) { return std::tuple_cat(CollectVarsWith<Collector>(child)...); });
}

template <class E>
auto CollectVars(const E& expr) {
    return CollectVarsWith<CollectByValue>(expr);
}

template <class E>
auto CollectVarsByRef(const E& expr) {
    return CollectVarsWith<CollectByRef>(expr);
}

}  // namespace detail

namespace detail {

template <class E>
struct LeafCount;

template <class T>
struct LeafCount<VarLeaf<T>> : std::integral_constant<std::size_t, 1> {};

template <class T>
struct LeafCount<ConstLeaf<T>> : std::integral_constant<std::size_t, 0> {};

template <class Key, class T>
struct LeafCount<VarArrayLeaf<Key, T>> : std::integral_constant<std::size_t, 1> {};

template <class Key, class T>
struct LeafCount<ConstArrayLeaf<Key, T>> : std::integral_constant<std::size_t, 0> {};

template <IndexedLeafDescriptor S>
struct LeafCount<S> : std::integral_constant<std::size_t, 1> {};

template <class S>
struct LeafCount<EntryLeaf<S>> : std::integral_constant<std::size_t, 1> {};

template <class Children>
struct ChildLeafCount;
template <class... C>
struct ChildLeafCount<std::tuple<C...>>
    : std::integral_constant<std::size_t, (std::size_t{0} + ... + LeafCount<std::remove_cvref_t<C>>::value)> {};
template <InnerExprNode E>
struct LeafCount<E> : ChildLeafCount<ExprChildTupleT<E>> {};

template <class E>
struct MayBeEmptyFlag : std::false_type {};

template <class Children>
struct AnyChildMayBeEmpty;
template <class... C>
struct AnyChildMayBeEmpty<std::tuple<C...>>
    : std::bool_constant<(MayBeEmptyFlag<std::remove_cvref_t<C>>::value || ...)> {};
template <InnerExprNode E>
struct MayBeEmptyFlag<E> : AnyChildMayBeEmpty<ExprChildTupleT<E>> {};

template <class S>
struct MayBeEmptyFlag<MaybeEmptyExpr<S>> : std::true_type {};

template <class E>
inline constexpr bool kMayBeEmptyV = MayBeEmptyFlag<std::remove_cvref_t<E>>::value;

}  // namespace detail

namespace detail {

template <class Expr, std::size_t Index>
struct ExprEvaluator;

template <class Result, class Promoted>
constexpr Result UndoIntegerPromotion(const Promoted value) {
    return static_cast<Result>(value);
}

template <class T, std::size_t Index>
struct ExprEvaluator<VarLeaf<T>, Index> {
    template <class Reader, class RefsTuple>
    static auto Eval(const VarLeaf<T>&, const Reader& reader, const RefsTuple& refs) {
        return reader.GetValue(std::get<Index>(refs));
    }
};

template <class S, std::size_t Index>
struct ExprEvaluator<EntryLeaf<S>, Index> {
    template <class Reader, class RefsTuple>
    static auto Eval(const EntryLeaf<S>&, const Reader& reader, const RefsTuple& refs) {
        return reader.GetValue(std::get<Index>(refs));
    }
};

template <class T, std::size_t Index>
struct ExprEvaluator<ConstLeaf<T>, Index> {
    template <class Reader, class RefsTuple>
    static const T& Eval(const ConstLeaf<T>& leaf, const Reader&, const RefsTuple&) {
        return detail::LeafValueOf(leaf);
    }
};

template <class Key, class T, std::size_t Index>
struct ExprEvaluator<VarArrayLeaf<Key, T>, Index> {
    template <class Reader, class RefsTuple>
    static auto Eval(const VarArrayLeaf<Key, T>&, const Reader& reader, const RefsTuple& refs) {
        return reader.template GetArrayValue<Index>(std::get<Index>(refs));
    }
};

template <class Key, class T, std::size_t Index>
struct ExprEvaluator<ConstArrayLeaf<Key, T>, Index> {
    template <class Reader, class RefsTuple>
    static decltype(auto) Eval(const ConstArrayLeaf<Key, T>& leaf, const Reader& reader, const RefsTuple&) {
        return reader.GetConstant(detail::LeafValuesOf(leaf));
    }
};

template <class V>
constexpr bool IsEngaged(const V& v) noexcept {
    if constexpr (raden::util::IsOptionalV<V>) {
        return v.has_value();
    } else {
        return true;
    }
}

template <class V>
constexpr const auto& Payload(const V& v) noexcept {
    if constexpr (raden::util::IsOptionalV<V>) {
        return *v;
    } else {
        return v;
    }
}

template <class V>
constexpr bool TryUnwrap(const V& v, raden::util::UnwrapOptionalT<V>& out) {
    if (!IsEngaged(v)) return false;
    out = Payload(v);
    return true;
}

template <ExprOp Op, class L, class R, std::size_t Index>
struct ExprEvaluator<VarExpr<Op, L, R>, Index> {
    using Node = VarExpr<Op, L, R>;
    using Result = typename Node::bare_type;

    template <class Reader, class RefsTuple>
    static auto Eval(const Node& expr, const Reader& reader, const RefsTuple& refs) {
        constexpr std::size_t RhsIndex = Index + LeafCount<L>::value;

        if constexpr (!Node::is_lifted) {
            if constexpr (Op == ExprOp::And) {
                if (!ExprEvaluator<L, Index>::Eval(expr.lhs, reader, refs)) {
                    return false;
                }
                return static_cast<bool>(ExprEvaluator<R, RhsIndex>::Eval(expr.rhs, reader, refs));
            } else if constexpr (Op == ExprOp::Or) {
                if (ExprEvaluator<L, Index>::Eval(expr.lhs, reader, refs)) {
                    return true;
                }
                return static_cast<bool>(ExprEvaluator<R, RhsIndex>::Eval(expr.rhs, reader, refs));
            } else {
                return Apply(ExprEvaluator<L, Index>::Eval(expr.lhs, reader, refs),
                             ExprEvaluator<R, RhsIndex>::Eval(expr.rhs, reader, refs));
            }
        } else if constexpr (Op == ExprOp::And || Op == ExprOp::Or) {
            using Lifted = typename Node::value_type;
            constexpr bool kDecisive = (Op == ExprOp::Or);
            const auto& lhs_val = ExprEvaluator<L, Index>::Eval(expr.lhs, reader, refs);
            if (IsEngaged(lhs_val) && static_cast<bool>(Payload(lhs_val)) == kDecisive) {
                return Lifted{kDecisive};
            }
            const auto& rhs_val = ExprEvaluator<R, RhsIndex>::Eval(expr.rhs, reader, refs);
            if (IsEngaged(rhs_val) && static_cast<bool>(Payload(rhs_val)) == kDecisive) {
                return Lifted{kDecisive};
            }
            if (!IsEngaged(lhs_val) || !IsEngaged(rhs_val)) [[unlikely]] {
                return Lifted{};
            }
            return Lifted{!kDecisive};
        } else {
            using Lifted = typename Node::value_type;
            const auto& lhs_val = ExprEvaluator<L, Index>::Eval(expr.lhs, reader, refs);
            const auto& rhs_val = ExprEvaluator<R, RhsIndex>::Eval(expr.rhs, reader, refs);
            if (!IsEngaged(lhs_val) || !IsEngaged(rhs_val)) [[unlikely]] {
                return Lifted{};
            }
            return Lifted{Apply(Payload(lhs_val), Payload(rhs_val))};
        }
    }

    template <class LT, class RT>
    static Result Apply(const LT& lhs_val, const RT& rhs_val) {
        if constexpr (raden::kIsDebug) {
            if constexpr ((Op == ExprOp::Div || Op == ExprOp::Mod) && std::is_arithmetic_v<RT>) {
                if (rhs_val == RT{0}) [[unlikely]] {
                    throw raden::util::Exception("Div/Mod の右辺値が 0 です (0 除算)。");
                }
            }
            if constexpr (Op == ExprOp::Div && std::is_floating_point_v<RT>) {
                if (!std::isfinite(rhs_val)) [[unlikely]] {
                    throw raden::util::Exception("Div の右辺が非有限値 (NaN / ±Inf) です。");
                }
            }
            if constexpr (Op == ExprOp::Eq || Op == ExprOp::Ne || Op == ExprOp::Lt || Op == ExprOp::Gt ||
                          Op == ExprOp::Le || Op == ExprOp::Ge || Op == ExprOp::Max || Op == ExprOp::Min ||
                          Op == ExprOp::Pow) {
                if constexpr (std::is_floating_point_v<LT>) {
                    if (!std::isfinite(lhs_val)) [[unlikely]] {
                        throw raden::util::Exception("比較・極値・冪乗演算の左辺が非有限値 (NaN / ±Inf) です。");
                    }
                }
                if constexpr (std::is_floating_point_v<RT>) {
                    if (!std::isfinite(rhs_val)) [[unlikely]] {
                        throw raden::util::Exception("比較・極値・冪乗演算の右辺が非有限値 (NaN / ±Inf) です。");
                    }
                }
            }
            if constexpr (raden::util::OverflowCheckable<LT>) {
                if constexpr (Op == ExprOp::Add)
                    raden::util::CheckAddOverflow(lhs_val, rhs_val);
                else if constexpr (Op == ExprOp::Sub)
                    raden::util::CheckSubOverflow(lhs_val, rhs_val);
                else if constexpr (Op == ExprOp::Mul)
                    raden::util::CheckMulOverflow(lhs_val, rhs_val);
                else if constexpr (Op == ExprOp::Div)
                    raden::util::CheckDiv(lhs_val, rhs_val);
                else if constexpr (Op == ExprOp::Mod)
                    raden::util::CheckMod(lhs_val, rhs_val);
            }
        }

        if constexpr (Op == ExprOp::Eq)
            return lhs_val == rhs_val;
        else if constexpr (Op == ExprOp::Ne)
            return lhs_val != rhs_val;
        else if constexpr (Op == ExprOp::Lt)
            return lhs_val < rhs_val;
        else if constexpr (Op == ExprOp::Gt)
            return lhs_val > rhs_val;
        else if constexpr (Op == ExprOp::Le)
            return lhs_val <= rhs_val;
        else if constexpr (Op == ExprOp::Ge)
            return lhs_val >= rhs_val;
        else {
            const auto result = [&] {
                if constexpr (Op == ExprOp::Add)
                    return lhs_val + rhs_val;
                else if constexpr (Op == ExprOp::Sub)
                    return lhs_val - rhs_val;
                else if constexpr (Op == ExprOp::Mul)
                    return lhs_val * rhs_val;
                else if constexpr (Op == ExprOp::Div)
                    return lhs_val / rhs_val;
                else if constexpr (Op == ExprOp::Mod)
                    return lhs_val % rhs_val;
                else if constexpr (Op == ExprOp::Pow)
                    return std::pow(static_cast<Result>(lhs_val), static_cast<Result>(rhs_val));
                else if constexpr (Op == ExprOp::Max)
                    return std::max(lhs_val, rhs_val);
                else if constexpr (Op == ExprOp::Min)
                    return std::min(lhs_val, rhs_val);
                else
                    static_assert(raden::util::AlwaysFalseV<L>, "未対応の二項 ExprOp です");
            }();
            if constexpr (raden::kIsDebug && std::is_floating_point_v<Result>) {
                if (!std::isfinite(result)) [[unlikely]] {
                    throw raden::util::Exception("二項算術の結果が非有限値 (NaN / ±Inf) です。");
                }
            }
            return UndoIntegerPromotion<Result>(result);
        }
    }
};

template <ExprOp Op, class T, std::size_t Index>
struct ExprEvaluator<UnaryVarExpr<Op, T>, Index> {
    using Node = UnaryVarExpr<Op, T>;
    using Result = typename Node::bare_type;

    template <class Reader, class RefsTuple>
    static auto Eval(const Node& expr, const Reader& reader, const RefsTuple& refs) {
        if constexpr (!Node::is_lifted) {
            return Apply(ExprEvaluator<T, Index>::Eval(expr.operand, reader, refs));
        } else {
            using Lifted = typename Node::value_type;
            const auto val = ExprEvaluator<T, Index>::Eval(expr.operand, reader, refs);
            if (!val.has_value()) [[unlikely]] {
                return Lifted{};
            }
            return Lifted{Apply(*val)};
        }
    }

    template <class VT>
    static Result Apply(const VT& val) {
        if constexpr (raden::kIsDebug) {
            if constexpr ((Op == ExprOp::Neg || Op == ExprOp::Abs) && std::is_integral_v<VT> && std::is_signed_v<VT>) {
                if (val == std::numeric_limits<VT>::min()) [[unlikely]] {
                    throw raden::util::Exception("Neg/Abs の被演算子が符号付き整数の最小値です (符号反転で UB)。");
                }
            }
            if constexpr (Op == ExprOp::Pow2 && raden::util::OverflowCheckable<VT>) {
                raden::util::CheckMulOverflow(val, val);
            }
        }

        if constexpr (Op == ExprOp::Neg)
            return UndoIntegerPromotion<Result>(-val);
        else if constexpr (Op == ExprOp::Not)
            return !val;
        else if constexpr (Op == ExprOp::Abs) {
            if constexpr (std::is_unsigned_v<VT>) {
                return val;
            } else {
                return UndoIntegerPromotion<Result>(std::abs(val));
            }
        } else if constexpr (Op == ExprOp::Pow2) {
            const auto result = val * val;
            if constexpr (raden::kIsDebug && std::is_floating_point_v<VT>) {
                if (!std::isfinite(result)) [[unlikely]] {
                    throw raden::util::Exception("Pow2 の結果が非有限値 (NaN / ±Inf) です。");
                }
            }
            return UndoIntegerPromotion<Result>(result);
        } else if constexpr (Op == ExprOp::Round || Op == ExprOp::Floor || Op == ExprOp::Ceil) {
            const Result result = [&] {
                if constexpr (Op == ExprOp::Round)
                    return std::round(val);
                else if constexpr (Op == ExprOp::Floor)
                    return std::floor(val);
                else
                    return std::ceil(val);
            }();
            if constexpr (raden::kIsDebug) {
                if (!std::isfinite(result)) [[unlikely]] {
                    throw raden::util::Exception(
                        "丸め (Round/Floor/Ceil) の被演算子が非有限値 (NaN / ±Inf) です。");
                }
            }
            return result;
        } else {
            if constexpr (raden::kIsDebug && Op == ExprOp::Exp && std::is_floating_point_v<VT>) {
                if (!std::isfinite(val)) [[unlikely]] {
                    throw raden::util::Exception("単項演算 Exp の被演算子が非有限値 (NaN / ±Inf) です。");
                }
            }
            const auto result = [&] {
                if constexpr (Op == ExprOp::Sqrt)
                    return std::sqrt(static_cast<Result>(val));
                else if constexpr (Op == ExprOp::Log)
                    return std::log(static_cast<Result>(val));
                else if constexpr (Op == ExprOp::Exp)
                    return std::exp(static_cast<Result>(val));
                else
                    static_assert(raden::util::AlwaysFalseV<T>, "未対応の単項 ExprOp です");
            }();
            if constexpr (raden::kIsDebug) {
                if (!std::isfinite(result)) [[unlikely]] {
                    throw raden::util::Exception("単項演算 (Sqrt/Log/Exp) の結果が非有限値 (NaN / ±Inf) です。");
                }
            }
            return result;
        }
    }
};

template <class To, class From>
To ConvertScalar(const From& operand, [[maybe_unused]] std::string_view node) {
    if constexpr (raden::kIsDebug && std::is_integral_v<To> && !std::is_same_v<To, bool> &&
                  std::is_integral_v<From> && !std::is_same_v<From, bool>) {
        if (!std::in_range<To>(operand)) [[unlikely]] {
            throw raden::util::Exception(std::format("{} の変換元が変換先の表現範囲外です。", node));
        }
    }
    if constexpr (raden::kIsDebug && std::is_integral_v<To> && std::is_floating_point_v<From>) {
        if (!std::isfinite(operand)) [[unlikely]] {
            throw raden::util::Exception(std::format("{} の変換元が非有限値 (NaN / ±Inf) です。", node));
        }
        if constexpr (!std::is_same_v<To, bool>) {
            if (!raden::util::TruncatesInto<To>(operand)) [[unlikely]] {
                throw raden::util::Exception(std::format("{} の変換元が変換先の表現範囲外です。", node));
            }
        }
    }
    if constexpr (raden::kIsDebug && std::is_floating_point_v<To> && std::is_integral_v<From> &&
                  !std::is_same_v<From, bool>) {
        if (!raden::util::ExactlyRepresentableAs<To>(operand)) [[unlikely]] {
            throw raden::util::Exception(std::format("{} の変換元の整数が変換先で正確に表せません。", node));
        }
    }
    if constexpr (raden::kIsDebug && std::is_floating_point_v<To> && std::is_floating_point_v<From>) {
        if (!std::isfinite(static_cast<To>(operand))) [[unlikely]] {
            throw raden::util::Exception(std::format("{} の結果が非有限値 (NaN / ±Inf) です。", node));
        }
    }

    return static_cast<To>(operand);
}

template <class O, std::size_t Index>
struct ExprEvaluator<PiecewiseLinearExpr<O>, Index> {
    template <class Reader, class RefsTuple>
    static auto Eval(const PiecewiseLinearExpr<O>& expr, const Reader& reader, const RefsTuple& refs) {
        using Result = typename PiecewiseLinearExpr<O>::value_type;
        const auto val = ExprEvaluator<O, Index>::Eval(expr.operand, reader, refs);
        if constexpr (!raden::util::IsOptionalV<Result>) {
            return Interpolate(detail::LeafValueOf(expr.points), val);
        } else {
            if (!val.has_value()) [[unlikely]] {
                return Result{};
            }
            return Result{Interpolate(detail::LeafValueOf(expr.points), *val)};
        }
    }

   private:
    template <class T>
    static double Interpolate(const std::vector<std::pair<double, double>>& points, const T& operand) {
        const double x = ConvertScalar<double>(operand, "PiecewiseLinear(x, ...) の x → double");
        const auto upper = std::ranges::upper_bound(points, x, {}, &std::pair<double, double>::first);
        const std::size_t i =
            std::clamp<std::size_t>(static_cast<std::size_t>(upper - points.begin()), 1, points.size() - 1);
        const auto& [x0, y0] = points[i - 1];
        const auto& [x1, y1] = points[i];
        const double y = std::lerp(y0, y1, (x - x0) / (x1 - x0));
        if constexpr (raden::kIsDebug) {
            if (!std::isfinite(y)) [[unlikely]] {
                throw raden::util::Exception(
                    "PiecewiseLinear の値が非有限値 (NaN / ±Inf) です (x が非有限、または外挿で溢れた)。");
            }
        }
        return y;
    }
};

template <class To, class O, std::size_t Index>
struct ExprEvaluator<CastExpr<To, O>, Index> {
    static constexpr std::string_view kNode = std::is_integral_v<To> ? "Cast<整数型>(...)" : "Cast<浮動小数型>(...)";

    template <class Reader, class RefsTuple>
    static auto Eval(const CastExpr<To, O>& expr, const Reader& reader, const RefsTuple& refs) {
        if constexpr (!CastExpr<To, O>::is_lifted) {
            return ConvertScalar<To>(ExprEvaluator<O, Index>::Eval(expr.operand, reader, refs), kNode);
        } else {
            using Lifted = typename CastExpr<To, O>::value_type;
            const auto val = ExprEvaluator<O, Index>::Eval(expr.operand, reader, refs);
            if (!val.has_value()) [[unlikely]] {
                return Lifted{};
            }
            return Lifted{ConvertScalar<To>(*val, kNode)};
        }
    }
};

template <class O, class M, std::size_t Index>
struct ExprEvaluator<FieldExpr<O, M>, Index> {
    template <class Reader, class RefsTuple>
    static auto Eval(const FieldExpr<O, M>& expr, const Reader& reader, const RefsTuple& refs) {
        using Result = typename FieldExpr<O, M>::value_type;
        const auto& object = ExprEvaluator<O, Index>::Eval(expr.operand, reader, refs);
        if constexpr (!FieldExpr<O, M>::is_operand_optional) {
            return Result{object.*(expr.member)};
        } else {
            if (!object.has_value()) [[unlikely]] {
                return Result{};
            }
            return Result{(*object).*(expr.member)};
        }
    }
};

template <IndexedLeafDescriptor S, std::size_t Index>
struct ExprEvaluator<S, Index> {
    template <class Reader, class RefsTuple>
    static decltype(auto) Eval(const S&, const Reader& reader, const RefsTuple& refs) {
        return reader.template GetArrayValue<Index>(std::get<Index>(refs));
    }
};

template <class S, class F, std::size_t Index>
struct ExprEvaluator<ValueOrExpr<S, F>, Index> {
    using T = typename ValueOrExpr<S, F>::value_type;
    template <class Reader, class RefsTuple>
    static T Eval(const ValueOrExpr<S, F>& expr, const Reader& reader, const RefsTuple& refs) {
        constexpr std::size_t FallbackIndex = Index + LeafCount<S>::value;
        const auto& opt = ExprEvaluator<S, Index>::Eval(expr.source, reader, refs);
        if (opt.has_value()) return static_cast<T>(*opt);
        return static_cast<T>(ExprEvaluator<F, FallbackIndex>::Eval(expr.fallback, reader, refs));
    }
};

template <class S, std::size_t Index>
struct ExprEvaluator<HasValueExpr<S>, Index> {
    template <class Reader, class RefsTuple>
    static bool Eval(const HasValueExpr<S>& expr, const Reader& reader, const RefsTuple& refs) {
        return ExprEvaluator<S, Index>::Eval(expr.source, reader, refs).has_value();
    }
};

template <class S, std::size_t Index>
struct ExprEvaluator<MaybeEmptyExpr<S>, Index> {
    template <class Reader, class RefsTuple>
    static decltype(auto) Eval(const MaybeEmptyExpr<S>& expr, const Reader& reader, const RefsTuple& refs) {
        return ExprEvaluator<S, Index>::Eval(expr.source, reader, refs);
    }
};

template <class C, class T, class E, std::size_t Index>
struct ExprEvaluator<TernaryVarExpr<C, T, E>, Index> {
    template <class Reader, class RefsTuple>
    static auto Eval(const TernaryVarExpr<C, T, E>& expr, const Reader& reader, const RefsTuple& refs) {
        auto cond_val = ExprEvaluator<C, Index>::Eval(expr.cond, reader, refs);
        constexpr std::size_t ThenIndex = Index + LeafCount<C>::value;
        constexpr std::size_t ElseIndex = ThenIndex + LeafCount<T>::value;

        using Result = typename TernaryVarExpr<C, T, E>::value_type;
        if (cond_val) {
            return static_cast<Result>(ExprEvaluator<T, ThenIndex>::Eval(expr.then_, reader, refs));
        }
        return static_cast<Result>(ExprEvaluator<E, ElseIndex>::Eval(expr.else_, reader, refs));
    }
};

}  // namespace detail

namespace detail {

inline const char* ExprOpToString(ExprOp op) {
    switch (op) {
        case ExprOp::Add:
            return "+";
        case ExprOp::Sub:
            return "-";
        case ExprOp::Mul:
            return "*";
        case ExprOp::Div:
            return "/";
        case ExprOp::Mod:
            return "%";
        case ExprOp::Eq:
            return "==";
        case ExprOp::Ne:
            return "!=";
        case ExprOp::Lt:
            return "<";
        case ExprOp::Gt:
            return ">";
        case ExprOp::Le:
            return "<=";
        case ExprOp::Ge:
            return ">=";
        case ExprOp::And:
            return "&&";
        case ExprOp::Or:
            return "||";
        case ExprOp::Neg:
            return "-";
        case ExprOp::Not:
            return "!";
        case ExprOp::Abs:
            return "abs";
        case ExprOp::Pow2:
            return "pow2";
        case ExprOp::Sqrt:
            return "sqrt";
        case ExprOp::Log:
            return "log";
        case ExprOp::Exp:
            return "exp";
        case ExprOp::Round:
            return "round";
        case ExprOp::Floor:
            return "floor";
        case ExprOp::Ceil:
            return "ceil";
        case ExprOp::Pow:
            return "pow";
        case ExprOp::Max:
            return "max";
        case ExprOp::Min:
            return "min";
    }
    // MSVC C4715: switch が全 case で返しても、関数の末尾に return が要る
    return "?";
}

template <class T>
constexpr const char* ArithmeticTypeName() {
    static_assert(CblsScalar<T>, "文字型以外のスカラー型のみサポートします。");
    using U = std::remove_cv_t<T>;
    if constexpr (std::is_same_v<U, bool>) {
        return "bool";
    } else if constexpr (std::is_same_v<U, signed char>) {
        return "signed char";
    } else if constexpr (std::is_same_v<U, unsigned char>) {
        return "unsigned char";
    } else if constexpr (std::is_same_v<U, short>) {
        return "short";
    } else if constexpr (std::is_same_v<U, unsigned short>) {
        return "unsigned short";
    } else if constexpr (std::is_same_v<U, int>) {
        return "int";
    } else if constexpr (std::is_same_v<U, unsigned int>) {
        return "unsigned int";
    } else if constexpr (std::is_same_v<U, long>) {
        return "long";
    } else if constexpr (std::is_same_v<U, unsigned long>) {
        return "unsigned long";
    } else if constexpr (std::is_same_v<U, long long>) {
        return "long long";
    } else if constexpr (std::is_same_v<U, unsigned long long>) {
        return "unsigned long long";
    } else if constexpr (std::is_same_v<U, float>) {
        return "float";
    } else if constexpr (std::is_same_v<U, double>) {
        return "double";
    } else if constexpr (std::is_same_v<U, long double>) {
        return "long double";
    } else {
        static_assert(raden::util::AlwaysFalseV<T>, "標準のスカラー型のみサポートします。");
    }
}

template <class T, class NameOf>
void ExprToString(const VarLeaf<T>&, std::string&, const NameOf&);
template <class T, class NameOf>
void ExprToString(const ConstLeaf<T>&, std::string&, const NameOf&);
template <class Key, class T, class NameOf>
void ExprToString(const VarArrayLeaf<Key, T>&, std::string&, const NameOf&);
template <class Key, class T, class NameOf>
void ExprToString(const ConstArrayLeaf<Key, T>&, std::string&, const NameOf&);
template <ExprOp Op, class L, class R, class NameOf>
void ExprToString(const VarExpr<Op, L, R>&, std::string&, const NameOf&);
template <ExprOp Op, class T, class NameOf>
void ExprToString(const UnaryVarExpr<Op, T>&, std::string&, const NameOf&);
template <class O, class NameOf>
void ExprToString(const PiecewiseLinearExpr<O>&, std::string&, const NameOf&);
template <class C, class T, class E, class NameOf>
void ExprToString(const TernaryVarExpr<C, T, E>&, std::string&, const NameOf&);
template <class To, class O, class NameOf>
void ExprToString(const CastExpr<To, O>&, std::string&, const NameOf&);
template <class O, class M, class NameOf>
void ExprToString(const FieldExpr<O, M>&, std::string&, const NameOf&);
template <IndexedLeafDescriptor S, class NameOf>
void ExprToString(const S&, std::string&, const NameOf&);
template <class S, class F, class NameOf>
void ExprToString(const ValueOrExpr<S, F>&, std::string&, const NameOf&);
template <class S, class NameOf>
void ExprToString(const HasValueExpr<S>&, std::string&, const NameOf&);
template <class S, class NameOf>
void ExprToString(const MaybeEmptyExpr<S>&, std::string&, const NameOf&);
template <class S, class NameOf>
void ExprToString(const EntryLeaf<S>&, std::string&, const NameOf&);

template <class T, class NameOf>
void ExprToString(const VarLeaf<T>& leaf, std::string& out, const NameOf& name_of) {
    out.append(name_of(leaf.var));
}

template <class S, class NameOf>
void ExprToString(const EntryLeaf<S>& leaf, std::string& out, const NameOf& name_of) {
    out.append(name_of(detail::EntryVarOf(leaf)));
}

template <class T>
void AppendScalarLiteral(const T value, std::string& out) {
    if constexpr (std::is_floating_point_v<T>) {
        const std::string text = std::format("{}", value);
        out.append(text);
        if (text.find_first_not_of("-0123456789") == std::string::npos) {
            out.append(".0");
        }
    } else {
        out.append(std::format("{}", value));
    }
}

template <class T>
void AppendTypedScalarLiteral(const T value, std::string& out) {
    AppendScalarLiteral(value, out);
    if constexpr (!std::same_as<T, std::int64_t> && !std::same_as<T, double> && !std::same_as<T, bool>) {
        out.push_back(':');
        out.append(ArithmeticTypeName<T>());
    }
}

template <class T, class NameOf>
void ExprToString(const ConstLeaf<T>& leaf, std::string& out, const NameOf& name_of) {
    if constexpr (std::is_arithmetic_v<T>) {
        AppendTypedScalarLiteral(leaf.value, out);
    } else if constexpr (raden::util::IsOptionalV<T> && std::is_arithmetic_v<raden::util::UnwrapOptionalT<T>>) {
        if (leaf.value.has_value()) {
            out.append("opt(");
            AppendTypedScalarLiteral(*leaf.value, out);
            out.push_back(')');
        } else {
            out.append("null<").append(ArithmeticTypeName<raden::util::UnwrapOptionalT<T>>()).push_back('>');
        }
    } else {
        const ConstantId id = detail::LeafConstantIdOf(leaf);
        if (id.IsUndefined()) [[unlikely]] {
            throw raden::util::Exception("式の非スカラー定数が未束縛です (登録 API を経由せずに形を描いた)。");
        }
        if constexpr (requires { out.append(name_of.ConstLeafPart(id)); }) {
            out.append(name_of.ConstLeafPart(id));
        } else {
            out.append("c" + std::to_string(id.ToIndex()));
        }
    }
}

template <class Key, class T, class NameOf>
void ExprToString(const VarArrayLeaf<Key, T>& leaf, std::string& out, const NameOf& name_of) {
    out.append(name_of(detail::LeafVarsOf(leaf)));
}

template <class Key, class T, class NameOf>
void ExprToString(const ConstArrayLeaf<Key, T>& leaf, std::string& out, const NameOf& name_of) {
    out.append(name_of(leaf));
}

template <ExprOp Op, class L, class R, class NameOf>
void ExprToString(const VarExpr<Op, L, R>& expr, std::string& out, const NameOf& name_of) {
    if constexpr (Op == ExprOp::Pow || VarExpr<Op, L, R>::is_extremum) {
        out.append(ExprOpToString(Op));
        out.append("(");
        ExprToString(expr.lhs, out, name_of);
        out.append(", ");
        ExprToString(expr.rhs, out, name_of);
        out.append(")");
    } else {
        out.append("(");
        ExprToString(expr.lhs, out, name_of);
        out.append(" ");
        out.append(ExprOpToString(Op));
        out.append(" ");
        ExprToString(expr.rhs, out, name_of);
        out.append(")");
    }
}

template <ExprOp Op, class T, class NameOf>
void ExprToString(const UnaryVarExpr<Op, T>& expr, std::string& out, const NameOf& name_of) {
    if constexpr (Op == ExprOp::Neg || Op == ExprOp::Not) {
        out.append("(");
        out.append(ExprOpToString(Op));
        ExprToString(expr.operand, out, name_of);
        out.append(")");
    } else {
        out.append(ExprOpToString(Op));
        out.append("(");
        ExprToString(expr.operand, out, name_of);
        out.append(")");
    }
}

template <class O, class NameOf>
void ExprToString(const PiecewiseLinearExpr<O>& expr, std::string& out, const NameOf& name_of) {
    out.append("piecewise_linear(");
    ExprToString(expr.operand, out, name_of);
    out.append(", ");
    ExprToString(expr.points, out, name_of);
    out.append(")");
}

template <class C, class T, class E, class NameOf>
void ExprToString(const TernaryVarExpr<C, T, E>& expr, std::string& out, const NameOf& name_of) {
    out.append("if(");
    ExprToString(expr.cond, out, name_of);
    out.append(", ");
    ExprToString(expr.then_, out, name_of);
    out.append(", ");
    ExprToString(expr.else_, out, name_of);
    out.append(")");
}

template <class To, class O, class NameOf>
void ExprToString(const CastExpr<To, O>& expr, std::string& out, const NameOf& name_of) {
    out.append("cast<");
    out.append(ArithmeticTypeName<To>());
    out.append(">(");
    ExprToString(expr.operand, out, name_of);
    out.append(")");
}

template <class O, class M, class NameOf>
void ExprToString(const FieldExpr<O, M>& expr, std::string& out, const NameOf& name_of) {
    out.append("field<");
    out.append(std::to_string(expr.offset));
    out.append(">(");
    ExprToString(expr.operand, out, name_of);
    out.append(")");
}

template <IndexedLeafDescriptor S, class NameOf>
void ExprToString(const S& selection, std::string& out, const NameOf& name_of) {
    out.append(name_of(selection));
}

template <class S, class F, class NameOf>
void ExprToString(const ValueOrExpr<S, F>& expr, std::string& out, const NameOf& name_of) {
    out.append("value_or(");
    ExprToString(expr.source, out, name_of);
    out.append(", ");
    ExprToString(expr.fallback, out, name_of);
    out.append(")");
}

template <class S, class NameOf>
void ExprToString(const HasValueExpr<S>& expr, std::string& out, const NameOf& name_of) {
    out.append("has_value(");
    ExprToString(expr.source, out, name_of);
    out.append(")");
}

template <class S, class NameOf>
void ExprToString(const MaybeEmptyExpr<S>& expr, std::string& out, const NameOf& name_of) {
    ExprToString(expr.source, out, name_of);
}

inline constexpr char kExprLabelLeafMark = '\x1f';

inline void AppendExprLabelPart(std::vector<ExprLabelPart>& parts, ExprLabelPart part) {
    auto* text = std::get_if<std::string>(&part);
    auto* last = parts.empty() ? nullptr : std::get_if<std::string>(&parts.back());
    if (text != nullptr && last != nullptr) {
        last->append(*text);
    } else if (text == nullptr || !text->empty()) {
        parts.push_back(std::move(part));
    }
}

template <class LeafOf>
struct ExprLabelCollector {
    const LeafOf& leaf_of;
    std::vector<ExprLabelPart>& leaves;

    template <class Leaf>
    std::string operator()(const Leaf& leaf) const {
        leaves.push_back(leaf_of(leaf));
        return std::string(1, kExprLabelLeafMark);
    }

    std::string ConstLeafPart(const ConstantId id) const {
        leaves.emplace_back(ExprLabelConstLeaf{id, {}});
        return std::string(1, kExprLabelLeafMark);
    }
};

template <class E, class LeafOf>
std::vector<ExprLabelPart> MakeExprLabel(const E& expr, const LeafOf& leaf_of) {
    std::vector<ExprLabelPart> leaves;
    std::string text;
    ExprToString(expr, text, ExprLabelCollector<LeafOf>{leaf_of, leaves});
    std::vector<ExprLabelPart> parts;
    std::string run;
    std::size_t next_leaf = 0;
    for (const char c : text) {
        if (c != kExprLabelLeafMark) {
            run.push_back(c);
            continue;
        }
        AppendExprLabelPart(parts, std::move(run));
        run.clear();
        AppendExprLabelPart(parts, std::move(leaves[next_leaf++]));
    }
    AppendExprLabelPart(parts, std::move(run));
    return parts;
}

template <class Expr, class Leaves>
struct ExprRef {
    Expr expr;
    Leaves leaves;

    template <class Reader>
    auto Read(const Reader& reader) const {
        return ExprEvaluator<Expr, 0>::Eval(expr, reader, leaves);
    }

    template <class Fn>
    void ForEachStaticSlot(Fn&& fn) const {
        std::apply([&](const auto&... leaf) { (fn(leaf.GetVarId(), kNoInputSlot), ...); }, leaves);
    }
};

}  // namespace detail

namespace detail {

template <raden::util::StrongIdType Key, class T>
void CheckConstLeafModelId(const ConstArrayLeaf<Key, T>& leaf, const ModelId model_id) {
    CheckIssuer(detail::LeafIssuerOf(leaf), model_id, "式の定数配列", detail::IssuedKind::Array);
}

template <class T>
void CheckConstLeafModelId(const ConstLeaf<T>& leaf, const ModelId model_id) {
    CheckIssuer(detail::LeafIssuerOf(leaf), model_id, "式の定数", detail::IssuedKind::Const);
}

template <class ModelT, class T>
void CheckLiteralKeyRange(const ModelT& model, const T& value);

template <class X>
inline constexpr bool kHoldsNoConstLeafV = false;
template <class T>
inline constexpr bool kHoldsNoConstLeafV<VarLeaf<T>> = true;
template <raden::util::StrongIdType Key, class T>
inline constexpr bool kHoldsNoConstLeafV<VarArrayLeaf<Key, T>> = true;

template <class E, class OnConstLeaf, class OnSelectionLeaf>
void ForEachConstLeaf(E& expr, const OnConstLeaf& on_const_leaf, const OnSelectionLeaf& on_selection_leaf) {
    using X = std::remove_const_t<E>;
    const auto visit = [&](auto&... child) { (ForEachConstLeaf(child, on_const_leaf, on_selection_leaf), ...); };
    if constexpr (IndexedLeafDescriptor<X> || IsEntryLeafV<X>) {
        on_selection_leaf(expr);
    } else if constexpr (IsConstArrayLeafV<X> || IsConstLeafV<X>) {
        on_const_leaf(expr);
    } else if constexpr (InnerExprNode<X>) {
        ApplyToChildren(expr, visit);
    } else {
        static_assert(kHoldsNoConstLeafV<X>, "定数の葉の走査が式のノード型を扱っていません。");
    }
}

struct ConstCheck {
    ModelId model_id;
    const Model* literal_model = nullptr;

    void Issued(const Issuer issuer, const std::string_view subject, const IssuedKind kind) const {
        CheckIssuer(issuer, model_id, subject, kind);
    }
    template <class E>
    void Expr(const E& expr) const {
        ForEachConstLeaf(
            expr, [this](const auto& leaf) { ConstLeaf(leaf); },
            [this](const auto& leaf) {
                if constexpr (IsEntryLeafV<decltype(leaf)>) {
                    Selection(EntrySelectionOf(leaf));
                } else {
                    Selection(leaf);
                }
            });
    }

   private:
    template <class L>
    void ConstLeaf(const L& leaf) const {
        CheckConstLeafModelId(leaf, model_id);
        if constexpr (IsNonScalarConstLeafV<L>) {
            if (literal_model != nullptr && LeafConstantIdOf(leaf).IsUndefined()) {
                CheckLiteralKeyRange(*literal_model, LeafValueOf(leaf));
            }
        }
    }
    template <class S>
    void Selection(const S& selection) const {
        selection.table.CheckConstants(*this);
        selection.keys.CheckConstants(*this);
    }
};

template <class ModelT, class E>
void InternConstants(ModelT& model, E& expr) {
    ForEachConstLeaf(
        expr,
        [&model](auto& leaf) {
            using L = std::remove_cvref_t<decltype(leaf)>;
            CheckConstLeafModelId(leaf, model.GetModelId());
            if constexpr (IsConstArrayLeafV<L>) {
                if (LeafConstantIdOf(leaf).IsUndefined()) {
                    auto interned = model.InternConstant(LeafSharedValuesOf(leaf));
                    leaf = MakeConstArrayLeaf(std::move(interned.value), interned.id, LeafIssuerOf(leaf));
                }
            } else if constexpr (IsNonScalarConstLeafV<L>) {
                if (LeafConstantIdOf(leaf).IsUndefined()) {
                    CheckLiteralKeyRange(model, LeafValueOf(leaf));
                    if constexpr (kSharesConstValue<typename L::value_type>) {
                        auto interned = model.InternConstant(LeafSharedValueOf(leaf));
                        leaf = MakeConstLeaf<typename L::value_type>(std::move(interned.value), interned.id,
                                                                     LeafIssuerOf(leaf));
                    } else {
                        const ConstantId id = model.InternConstant(LeafValueOf(leaf)).id;
                        leaf = MakeConstLeaf<typename L::value_type>(LeafValueOf(leaf), id, LeafIssuerOf(leaf));
                    }
                }
            }
        },
        [&model](auto& leaf) {
            using L = std::remove_cvref_t<decltype(leaf)>;
            if constexpr (IsEntryLeafV<L>) {
                if (EntryVarOf(leaf).GetVarId().IsUndefined()) {
                    leaf = MakeEntryLeaf(EntrySelectionOf(leaf), LowerEntry(model, EntrySelectionOf(leaf)));
                }
            } else {
                leaf = InputTraits<L>::Intern(model, std::move(leaf));
            }
        });
}

template <class X>
inline constexpr bool kHoldsNoArrayV = false;
template <class T>
inline constexpr bool kHoldsNoArrayV<VarLeaf<T>> = true;
template <class T>
inline constexpr bool kHoldsNoArrayV<ConstLeaf<T>> = true;
template <class S>
inline constexpr bool kHoldsNoArrayV<EntryLeaf<S>> = true;

template <class E>
std::optional<std::size_t> ArraySizeIfAny(const E& expr) {
    if constexpr (IndexedLeafDescriptor<E>) {
        return expr.keys.Count();
    } else if constexpr (detail::IsVarArrayLeafV<E>) {
        return detail::LeafVarsOf(expr).size();
    } else if constexpr (detail::IsConstArrayLeafV<E>) {
        return detail::LeafValuesOf(expr).size();
    } else if constexpr (InnerExprNode<E>) {
        std::optional<std::size_t> n;
        ApplyToChildren(
            expr, [&n](const auto&... child) { static_cast<void>((... || (n = ArraySizeIfAny(child)).has_value())); });
        return n;
    } else if constexpr (kHoldsNoArrayV<E>) {
        return std::nullopt;
    } else {
        static_assert(kHoldsNoArrayV<E>, "要素数の読み出しが式のノード型を扱っていません。");
    }
}

template <class E>
std::size_t ArraySize(const E& expr) {
    return ArraySizeIfAny(expr).value_or(0);
}

template <class ModelT, raden::util::StrongIdType Key>
struct ModelArrayReader {
    const ModelT& model;
    Key key;

    template <class T>
    const T& GetValue(const Var<T>& var) const {
        return model.GetValue(var);
    }
    template <std::size_t, class T>
    const T& GetArrayValue(const raden::util::IdVector<Key, Var<T>>& vars) const {
        return model.GetValue(vars.at(key));
    }
    template <std::size_t, IndexedLeafDescriptor S>
    typename S::value_type GetArrayValue(const S& selection) const {
        return selection.ReadAt(model, key);
    }
    template <class T>
    std::conditional_t<std::is_same_v<T, bool>, bool, const T&> GetConstant(
        const raden::util::IdVector<Key, T>& values) const {
        return values.at(key);
    }
};

template <class ModelT, IndexedExpr E>
typename E::value_type ReadIndexedExprAt(const ModelT& model, const E& expr, const IndexKeyOfT<E> key) {
    return ExprEvaluator<E, 0>::Eval(expr, ModelArrayReader<ModelT, IndexKeyOfT<E>>{model, key},
                                     CollectVarsByRef(expr));
}

template <class ModelT, IndexedExpr E>
raden::util::IdVector<IndexKeyOfT<E>, typename E::value_type> ReadIndexedExpr(const ModelT& model, const E& expr) {
    using Key = IndexKeyOfT<E>;
    raden::util::IdVector<Key, typename E::value_type> out;
    const std::size_t n = ArraySize(expr);
    out.reserve(n);
    for (const Key key : raden::util::KeyRange<Key>(n)) out.push_back(ReadIndexedExprAt(model, expr, key));
    return out;
}

}  // namespace detail

template <ScalarExpr E>
    requires(!detail::IsEntryLeafV<E>)
struct InputTraits<E> {
    static auto StaticInputs(const E& expr) { return detail::CollectVars(expr); }
    /**
     * @brief 式の定数をモデルへ束縛する (非スカラー定数の intern)。冪等。
     * @throws raden::util::Exception 式の定数・定数配列が model 以外のモデルで発行された場合、または非スカラーの
     *         リテラルの定数がキー空間の範囲外のキーか非有限値の要素を含む場合。
     */
    static E Intern(Model& model, E expr) {
        detail::InternConstants(model, expr);
        return expr;
    }
    static void AppendIdentity(detail::IdentityRecord& record, const E& expr) {
        std::apply([&record](const auto&... leaf) { (detail::AppendVarStructure(record, leaf), ...); },
                   detail::CollectVars(expr));
        std::string shape;
        detail::ExprToString(expr, shape, [](const auto& var) { return detail::VarIdToken(var.GetVarId()); });
        record.AddString(shape);
    }
    static auto ToRef(const E& expr, const auto& make_ref, std::uint32_t) {
        auto leaves = std::apply([&make_ref](const auto&... leaf) { return std::make_tuple(make_ref(leaf)...); },
                                 detail::CollectVars(expr));
        return detail::ExprRef<E, decltype(leaves)>{expr, std::move(leaves)};
    }
    template <class ModelT>
    static auto Read(const ModelT& model, const E& expr) {
        return detail::ExprEvaluator<E, 0>::Eval(expr, model, detail::CollectVars(expr));
    }
};

namespace detail {

template <class T>
struct ConstInputRef {
    std::shared_ptr<const T> value;

    template <class Reader>
    const T& Read(const Reader&) const noexcept {
        return *value;
    }
    template <class Fn>
    void ForEachStaticSlot(Fn&&) const noexcept {}
};

}  // namespace detail

template <class T>
struct InputTraits<Const<T>> {
    static std::tuple<> StaticInputs(const Const<T>&) { return {}; }
    /**
     * @brief 発行元を照合する (束縛するものは無く、定数をそのまま返す)。
     * @throws raden::util::Exception 未発行の定数、または別モデルで発行した定数の場合。
     */
    template <class ModelT>
    static Const<T> Intern(ModelT& model, Const<T> constant) {
        detail::CheckIssuer(detail::Issuer::Of(constant.GetModelId()), model.GetModelId(), "In に置いた定数",
                            detail::IssuedKind::Const);
        return constant;
    }
    static void AppendIdentity(detail::IdentityRecord& record, const Const<T>& constant) {
        record.AddString("const");
        record.AddValue(constant.GetConstantId());
    }
    static detail::ConstInputRef<T> ToRef(const Const<T>& constant, const auto&, std::uint32_t) {
        return {constant.SharedValue()};
    }
};

}  // namespace raden::cbls

#endif  // RADEN_CBLS_VAR_EXPR_H
