#ifndef RADEN_CBLS_MOVE_SPEC_H
#define RADEN_CBLS_MOVE_SPEC_H

#include <cmath>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>

#include "raden/util/exception.h"

namespace raden::cbls {

/** @brief 決定変数へ張る操作記述子をまとめる Spec。 */
template <class... M>
struct MoveSpec {
    std::tuple<M...> tuple_;
};

namespace detail {

template <class T>
inline constexpr bool kIsMoveSpec = false;

template <class... M>
inline constexpr bool kIsMoveSpec<MoveSpec<M...>> = true;

template <class M, class KindTag, class = void>
inline constexpr bool kIsMoveOf = false;

template <class M, class KindTag>
inline constexpr bool kIsMoveOf<M, KindTag, std::void_t<typename M::Kind>> = std::is_same_v<typename M::Kind, KindTag>;

template <class M>
struct MoveRegistrar;

inline void CheckMoveSelectionWeight(const double weight) {
    if (!(std::isfinite(weight) && 0.0 <= weight)) [[unlikely]] {
        throw raden::util::Exception("選出重みが不正です(負・NaN・±Inf のいずれか)。selection_weight=" +
                                         std::to_string(weight));
    }
}

inline bool ShouldRegisterMove(const double weight) {
    CheckMoveSelectionWeight(weight);
    return weight > 0.0;
}

template <class... M>
void CheckMoveSpecWeights(const MoveSpec<M...>& moves) {
    std::apply([](const M&... move) { (CheckMoveSelectionWeight(move.weight), ...); }, moves.tuple_);
}

}  // namespace detail

template <class T>
concept MoveSpecType = detail::kIsMoveSpec<std::decay_t<T>>;

/**
 * @brief MoveSpec を作る。
 *
 * 操作は引数を並べた順に登録される。同じ操作を 2 度並べると別の 2 ノードになる。
 * @param m 空なら操作を張らない。
 */
template <class... M>
MoveSpec<std::decay_t<M>...> Moves(M&&... m) {
    return {std::tuple<std::decay_t<M>...>(std::forward<M>(m)...)};
}

}  // namespace raden::cbls

#endif  // RADEN_CBLS_MOVE_SPEC_H
