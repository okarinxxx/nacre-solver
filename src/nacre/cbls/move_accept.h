#ifndef NACRE_CBLS_MOVE_ACCEPT_H
#define NACRE_CBLS_MOVE_ACCEPT_H

#include <cstddef>
#include <tuple>
#include <type_traits>
#include <utility>

#include "nacre/cbls/tuning.h"
#include "nacre/cbls/var_adapter.h"

namespace nacre::cbls {

namespace detail {

struct AcceptAll {};

template <class... A, class... B>
PeekSpec<A..., B...> ConcatPeek(const PeekSpec<A...>& a, const PeekSpec<B...>& b) {
    return {std::tuple_cat(a.tuple_, b.tuple_)};
}

template <std::size_t Drop, class Tuple>
auto DropFront(const Tuple& t) {
    return [&]<std::size_t... I>(std::index_sequence<I...>) {
        return std::tie(std::get<Drop + I>(t)...);
    }(std::make_index_sequence<std::tuple_size_v<Tuple> - Drop>{});
}

}  // namespace detail

/**
 * @brief 選出の採用可否述語と、述語が読む覗き見入力をまとめる Spec。
 *
 * 述語が他の決定変数へ依存する場合は peek に対象変数を宣言する。
 */
template <class Pred, class... H>
struct AcceptSpec {
    using PredType = Pred;
    PeekSpec<H...> peek;
    Pred pred;
};

/** @brief フィルタなしの AcceptSpec を作る。 */
inline AcceptSpec<detail::AcceptAll> Accept() { return {}; }

/**
 * @brief AcceptSpec を作る。
 *
 * 述語はその選出を採用してよければ true を返す。false を返すと操作ヘルパーが上限回数まで選出を引き直す。
 * 述語は `VarAccessor` と乱数生成器をこの順で先に受け、覗き見入力と選出内容がそれに続く。選出内容は操作
 * ヘルパーごとに異なる。
 * @param peek 述語は VarAccessor 経由でこれらの値を読める。
 * @pre 述語は引数 (乱数生成器を含む) と不変なキャプチャのみに依存し、それ以外の可変状態を読み書きしないこと。
 *      操作計画の再現モードでは述語を呼ばずに記録済み操作を再適用するため、述語の副作用は再現されない。
 * @note 覗き見入力の値は直前の伝播完了時点の確定状態であり、同一トランザクション内の変更は
 *       反映されない。
 */
template <class... H, class Pred>
AcceptSpec<std::decay_t<Pred>, H...> Accept(const PeekSpec<H...>& peek, Pred&& pred) {
    return {peek, std::forward<Pred>(pred)};
}

namespace detail {

template <class AcceptT>
inline constexpr bool IsAcceptAllV = std::is_same_v<typename std::decay_t<AcceptT>::PredType, AcceptAll>;

template <class AcceptT>
constexpr std::size_t AttemptsFor(const bool redraws = false) noexcept {
    return (!IsAcceptAllV<AcceptT> || redraws) ? kAcceptRetryLimit : std::size_t{1};
}

}  // namespace detail

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_MOVE_ACCEPT_H
