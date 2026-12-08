#ifndef RADEN_CBLS_PERMUTATION_MOVE_H
#define RADEN_CBLS_PERMUTATION_MOVE_H

#include "raden/cbls/model.h"
#include "raden/cbls/move_spec.h"
#include "raden/cbls/order_relations.h"
#include "raden/cbls/ordered_move.h"
#include "raden/cbls/permutation.h"
#include "raden/cbls/permutation_move_rules.h"
#include "raden/cbls/var.h"

namespace raden::cbls {

/**
 * @brief 宣言済みの順列変数へ操作を張る。
 * @param moves 空の Moves() は操作を張らず値を固定する。
 * @post moves の指定に従い操作ノードが登録される。各操作ノードは書き込み後に前後関係を修復する。
 *   可動要素が 2 つ未満の場合、または前後関係が並びを一意に確定させる場合は操作ノードを登録しない。
 * @throws raden::util::Exception var が派生変数の場合、T のキー空間が空の場合、前後関係が model 以外の
 *   モデルのキー空間から構築されている場合、変数のキー空間のサイズが関係のキー空間のサイズと一致しない場合、固定接頭辞長が要素数を
 *   超える場合、可動要素から固定接頭辞の要素への前後関係がある場合、固定接頭辞の並びが前後関係と両立しない場合、
 *   または初期値が前後関係に違反する場合。
 * @complexity O(N log N + E) (N は要素数、E は前後関係の辺数)。推移閉包は関係の構築時に済んでいる。
 * @note 前後関係との照合は moves が空でも行う。
 * @note 同じ変数へは 1 度だけ呼ぶ (複数回の呼び出しは非推奨)。
 */
template <class T, MoveSpecType MovesT = StandardOrderedMoveSpec, class TStorage>
void AddPermutationMoves(Model& model, const Var<Permutation<T, TStorage>> var,
                         const PermutationMoveRules<T>& rules = {}, const MovesT& moves = StandardOrderedMoves()) {
    static_cast<void>(detail::MoveOutputAccess::InitialValue(model, var));
    detail::AddOrderedMoves(model, var, detail::RelationsOrEmpty(model, rules.relations), rules.fixed_prefix_len,
                            moves);
}

}  // namespace raden::cbls

#endif  // RADEN_CBLS_PERMUTATION_MOVE_H
