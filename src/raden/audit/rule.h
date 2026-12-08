#ifndef RADEN_AUDIT_RULE_H
#define RADEN_AUDIT_RULE_H

#include <concepts>
#include <memory>
#include <utility>

#include "raden/audit/detail/node.h"
#include "raden/audit/expr.h"
#include "raden/util/interval.h"
#include "raden/util/strong_id.h"

namespace raden::audit {

class Rule;

namespace detail {

struct RuleAccess {
    static Rule Make(std::shared_ptr<const RuleNode> node);

    static const std::shared_ptr<const RuleNode>& NodeOf(const Rule& rule) noexcept;
};

}  // namespace detail

/**
 * @brief 検算する制約。違反は束縛の組ごとに 1 件と数える。
 */
class Rule {
   public:
    Rule(const Expr<bool>& predicate)
        : node_(std::make_shared<const detail::RuleNode>(detail::RuleNode{
              .kind = detail::RuleKind::Predicate, .predicate = detail::ExprAccess::NodeOf(predicate)})) {}

   private:
    friend struct detail::RuleAccess;

    explicit Rule(std::shared_ptr<const detail::RuleNode> node) noexcept : node_(std::move(node)) {}

    std::shared_ptr<const detail::RuleNode> node_;
};

namespace detail {

inline Rule RuleAccess::Make(std::shared_ptr<const RuleNode> node) { return Rule(std::move(node)); }

inline const std::shared_ptr<const RuleNode>& RuleAccess::NodeOf(const Rule& rule) noexcept { return rule.node_; }

}  // namespace detail

/**
 * @brief 範囲の全ての要素について制約が成り立つこと。添字を本体の中の式で使い、入れ子にできる (内側の範囲の端は
 *        外側の添字に依ってよい)。範囲が空なら成り立つ。違反は、絞り込みを通った束縛の組ごとに 1 件と数える。
 *        端や絞り込みが評価できない束縛は、その時点までの束縛で「評価できない」違反 1 件と数える。
 */
template <class B>
    requires detail::BinderOperand<B>
Rule ForAll(const B& binder, const Rule& body) {
    return detail::RuleAccess::Make(
        std::make_shared<const detail::RuleNode>(detail::RuleNode{.kind = detail::RuleKind::ForAll,
                                                                  .binder = detail::SpecOfBinder(binder),
                                                                  .body = detail::RuleAccess::NodeOf(body)}));
}

namespace detail {

inline Rule MakeBuiltinRule(RuleKind kind, std::shared_ptr<const BinderSpec> binder, NodeList operands) {
    return RuleAccess::Make(std::make_shared<const RuleNode>(
        RuleNode{.kind = kind, .binder = std::move(binder), .operands = NodeChildren(std::move(operands))}));
}

template <class X>
concept KeyOperand = Operand<X> && util::StrongIdType<OperandValue<X>>;

}  // namespace detail

/**
 * @brief 範囲の各束縛での値がすべて異なること `AllDifferent(binder, value)`。同じ値が 2 回以上現れたら、その値ごとに
 *        違反 1 件と数える (違反の文は現れた全ての出現を並べる)。`ForAll` の本体に置け、外側の束縛ごとに判定する。
 * @param binder 回る範囲。範囲が空なら成り立つ。
 * @param value 範囲の添字を使える。値の型は int64・std::string・キー・bool。定義域の外のキー (未定義を含む) も値として
 *        比べる。
 * @return 検査件数は、現れた値の種類の数に、評価できない束縛の数を足したもの。範囲の端・絞り込み・value が
 *         評価できない束縛は、その束縛までの束縛で「評価できない」違反 1 件と数え、集計から外して残りを判定する。
 *         違反の順は、評価できない違反が束縛を回った順で先、続いて値が最初に現れた順。
 * @complexity 現れた値の数 N に対し、期待 O(N) (値のハッシュ表) と、違反の出現の整列。
 */
template <class B, class X>
    requires detail::BinderOperand<B> && detail::Operand<X>
Rule AllDifferent(const B& binder, const X& value) {
    static_assert(
        !std::same_as<detail::OperandValue<X>, double>,
        "AllDifferent は double の値を比べられません。近い値の一致は推移しないので、重複の組が一意に決まりません。"
        "整数に直して比べてください (例: 単位を決めて丸めた int64 の式)。");
    return detail::MakeBuiltinRule(detail::RuleKind::AllDifferent, detail::SpecOfBinder(binder),
                                   detail::NodeList{detail::NodeOfOperand(value)});
}

/**
 * @brief キー型 E の定義域の各キーが、範囲の各束縛での key の中にちょうど 1 回現れること (順列・分割)
 *        `ExactlyOnce(binder, key)`。0 回か 2 回以上のキーごとに違反 1 件と数える。`ForAll` の本体に置ける。
 * @param binder 回る範囲。
 * @param key E のキーの式。範囲の添字を使える。
 * @return 検査件数は、E の定義域のキーの数に、評価できない束縛と範囲外の出現の数を足したもの。キーの密な添字が E の
 *         定義域の大きさ以上の出現は、「評価できない」(範囲外) の違反 1 件と数え、集計から外す。範囲や key が
 *         評価できない束縛も同様に 1 件と数え、残りを判定する。違反の順は、評価できない違反が束縛を回った順で先、
 *         続いてキーの昇順。範囲が空で E の定義域も空なら成り立つ。範囲が空で E の定義域が空でないと、全キーが
 *         0 回で違反になる。
 * @complexity 出現の数 N と E の定義域の大きさ D に対し O(N log N + D)。
 */
template <class B, class X>
    requires detail::BinderOperand<B> && detail::KeyOperand<X>
Rule ExactlyOnce(const B& binder, const X& key) {
    return detail::MakeBuiltinRule(detail::RuleKind::ExactlyOnce, detail::SpecOfBinder(binder),
                                   detail::NodeList{detail::NodeOfOperand(key)});
}

/**
 * @brief `ExactlyOnce(binder, key)` の群の形。範囲の各束縛での並びの全要素を出現と数える (例: 全車両の経路を合わせて
 *        各作業がちょうど 1 回)。並びが空の束縛は出現を足さない。
 */
template <class B, util::StrongIdType E>
    requires detail::BinderOperand<B>
Rule ExactlyOnce(const B& binder, const Expr<List<E>>& key) {
    return detail::MakeBuiltinRule(detail::RuleKind::ExactlyOnce, detail::SpecOfBinder(binder),
                                   detail::NodeList{detail::ExprAccess::NodeOf(key)});
}

/**
 * @brief キー型 E の定義域の各キーが、範囲の各束縛での key の中に 1 回以上現れること (被覆)
 *        `AtLeastOnce(binder, key)`。0 回のキーごとに違反 1 件と数える。範囲外の出現・検査件数・費用・空の扱いは
 *        `ExactlyOnce` と同じ。
 */
template <class B, class X>
    requires detail::BinderOperand<B> && detail::KeyOperand<X>
Rule AtLeastOnce(const B& binder, const X& key) {
    return detail::MakeBuiltinRule(detail::RuleKind::AtLeastOnce, detail::SpecOfBinder(binder),
                                   detail::NodeList{detail::NodeOfOperand(key)});
}

/**
 * @brief `AtLeastOnce(binder, key)` の群の形。範囲の各束縛での並びの全要素を出現と数える。
 */
template <class B, util::StrongIdType E>
    requires detail::BinderOperand<B>
Rule AtLeastOnce(const B& binder, const Expr<List<E>>& key) {
    return detail::MakeBuiltinRule(detail::RuleKind::AtLeastOnce, detail::SpecOfBinder(binder),
                                   detail::NodeList{detail::ExprAccess::NodeOf(key)});
}

/**
 * @brief a の要素がすべて b にあること `Subset(a, b)` (集合の意味。a の重複は許す)。b に無い値ごとに違反 1 件と数え、
 *        違反の文は a で現れた全ての位置を並べる。`ForAll` の本体に置ける。
 * @return 検査件数は、a に現れた値の種類の数に、評価できない被演算子の数を足したもの。a か b が評価できなければ、その
 *         束縛で「評価できない」違反 1 件と数え、判定しない。a が空なら成り立つ。違反の順は a で最初に現れた順。
 *         束縛ごとに最初の違反の途中の値にだけ、a と b の並びの値を載せる。定義域の外のキー (未定義を含む) も値として
 *         比べる。
 * @complexity a の長さ n と b の長さ m に対し、期待 O(n + m)。
 */
template <util::StrongIdType E>
Rule Subset(const Expr<List<E>>& a, const Expr<List<E>>& b) {
    return detail::MakeBuiltinRule(detail::RuleKind::Subset, nullptr,
                                   detail::NodeList{detail::ExprAccess::NodeOf(a), detail::ExprAccess::NodeOf(b)});
}

/**
 * @brief 範囲の各束縛の区間 `span` (半開区間 [start, end)) が互いに重ならないこと `NoOverlap(binder, span)`。
 *        重なる組ごとに違反 1 件と数える。`ForAll` の本体に置け、外側の束縛ごとに判定する (例: `ForAll(m,
 *        NoOverlap(t.Where(on[t] == m), s[t]))`)。
 * @param binder 回る範囲。範囲が空なら成り立つ。
 * @param span 範囲の添字を使える。端の型は int64 か double。整数は厳密に、double は `util::NearEqual` の許容で比べる
 *        (`a < b` は `a < b` かつ近くない)。
 * @return 長さが 0 の区間 [s, e) (整数は `s == e`、double は近い端) はどの時刻も含まないので、何とも重ならない。
 *        端が接する区間 [a, b) と [b, c) は重ならない。長さが 0 でない 2 つの区間は、`s1 < e2` かつ `s2 < e1`
 *        のとき重なり、重なりは [max(s1, s2), min(e1, e2))。違反の文は重なった区間の組と重なりを示す。違反の順は、
 *        区間を (始点、同じなら束縛の順) に整列し、後の区間の整列の位置の昇順、同じなら先の区間の整列の位置の昇順。
 *        `bindings` は外側の束縛。端が逆か非有限の区間 (評価できない区間) は、
 *        その束縛までの束縛で「評価できない」違反 1 件と数えて判定から外し、残りを判定する。検査件数は、
 *        評価できた区間 (長さ 0 も数える) と評価できない束縛の数の和。
 * @complexity 区間の数 N、重なる組の数 K に対し O(N log N + K)。
 */
template <class B, IntervalEndpoint V>
    requires detail::BinderOperand<B>
Rule NoOverlap(const B& binder, const Expr<util::Interval<V>>& span) {
    return detail::MakeBuiltinRule(detail::RuleKind::NoOverlap, detail::SpecOfBinder(binder),
                                   detail::NodeList{detail::ExprAccess::NodeOf(span)});
}

/**
 * @brief 範囲の各束縛の区間 `span` (半開区間 [start, end)) の端の各時刻で、掛かる区間の需要 `demand` の和が容量
 *        `capacity` 以下であること `Cumulative(binder, span, demand, capacity)`。和が容量を超える時間帯ごとに違反
 *        1 件と数える。
 *        `ForAll` の本体に置け、外側の束縛ごとに判定する。
 * @param binder 回る範囲。範囲が空なら成り立つ。
 * @param span 範囲の添字を使える。端の型 V は需要の型と独立で、`NoOverlap` と同じく比べる。
 * @param demand 範囲の添字を使える。int64 か double。長さが 0 の区間と需要が 0 の区間は、どの時刻にも掛からず、和にも
 *        掛かった区間にも入らず、時間帯を分けない。
 * @param capacity 外側の添字だけを使える (範囲の添字を使うと `Checker::Add` が定義の誤りとして送出する)。`demand`
 *        と同じ型で、混ぜられない。
 * @return 判定する時刻 t は、区間の始点と、それより前の判定する時刻で掛からなくなっていない区間の終点で、
 *        区間 [s, e) は t で `s ≤ t` (厳密に比べる) かつ `t < e` (double は近い終点を含まない) のとき掛かる。
 *        判定する時刻で同時に掛かる区間は、どの 2 つも `NoOverlap` の意味で重なり、`NoOverlap` で重なる需要が 0
 *        でない 2 つは遅い方の始点で同時に掛かる。double の区間は近い終点の手前の判定する時刻 (別の区間の端) で
 *        掛からなくなり、その終点は判定する時刻にならないので、他の区間の時間帯を分けない。判定する時刻の間は判定しない
 *        (負の需要があると、その間だけの超過は違反にならない)。端が接する区間 [a, b) と [b, c) は、時刻 b で
 *        同時には掛からない。違反は、続く判定する時刻で掛かる区間の集合が変わらない最大の時間帯 [a, b) (a と b
 *        は判定する時刻で、和は a で掛かる区間の需要の和) ごとに 1 件で、時刻の昇順。区間が 1 つも掛からない
 *        時間帯は判定しない。
 *        違反の文は、時間帯・掛かった需要・和・容量・超過を示し、途中の値に掛かった区間と需要を束縛の順に並べる。
 *        double の和は、掛かった需要だけで決まる (足し引きの履歴に依らない)。`bindings` は外側の束縛。容量が評価
 *        できなければ、外側の束縛で「評価できない」違反 1 件 (検査件数にも 1) で、区間は判定しない。端が逆か非有限の
 *        区間、評価できない需要は、その束縛までの束縛で「評価できない」違反 1 件と数えて判定から外し、残りを判定する。
 *        ある端の時刻で掛かる需要の和が int64 に収まらない (桁あふれ) か double で非有限になると (途中の足し引きの
 *        順に依らず、その時刻の和で決まる)、その外側の束縛の判定をそこで止め、それまでの違反に続けて「評価できない」違反
 *        1 件を足す。検査件数は、評価できた区間 (長さ 0 も数える) と評価できない束縛の数の和。
 * @complexity 区間の数 N、違反の時間帯に掛かった区間の数の和 K に対し O(N log N + K)。
 */
template <class B, IntervalEndpoint V, class D, class C>
    requires detail::BinderOperand<B> && detail::NumberOperand<D> && detail::NumberOperand<C>
Rule Cumulative(const B& binder, const Expr<util::Interval<V>>& span, const D& demand, const C& capacity) {
    static_assert(!detail::MixesIntAndReal<D, C>,
                  "Cumulative の需要と容量が整数と実数で異なります。整数の式は ToReal(x) で実数にし、実数の定数は "
                  "100.0 と書いてください。");
    return detail::MakeBuiltinRule(detail::RuleKind::Cumulative, detail::SpecOfBinder(binder),
                                   detail::NodeList{detail::ExprAccess::NodeOf(span), detail::NodeOfOperand(demand),
                                                    detail::NodeOfOperand(capacity)});
}

}  // namespace raden::audit

#endif  // RADEN_AUDIT_RULE_H
