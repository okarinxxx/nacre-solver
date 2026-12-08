#ifndef NACRE_CBLS_PARTITION_SET_MOVE_H
#define NACRE_CBLS_PARTITION_SET_MOVE_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/cbls/decision_spec.h"
#include "nacre/cbls/definition.h"
#include "nacre/cbls/detail/initial_value_violation.h"
#include "nacre/cbls/detail/partition_array.h"
#include "nacre/cbls/detail/partition_blocks.h"
#include "nacre/cbls/element.h"
#include "nacre/cbls/key_space.h"
#include "nacre/cbls/model.h"
#include "nacre/cbls/move_accept.h"
#include "nacre/cbls/move_spec.h"
#include "nacre/cbls/partition_set.h"
#include "nacre/cbls/partition_set_move_rules.h"
#include "nacre/cbls/predicate.h"
#include "nacre/cbls/set.h"
#include "nacre/cbls/tuning.h"
#include "nacre/cbls/var.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/cbls/var_impl.h"
#include "nacre/cbls/var_ref.h"
#include "nacre/util/exception.h"
#include "nacre/util/func.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/random.h"

namespace nacre::cbls {

namespace detail {

template <class Ref>
void TransferAllElements(VarAccessor& var_accessor, const Ref& from_ref, const Ref& to_ref) {
    const auto& from = var_accessor.GetValue(from_ref);
    using T = typename std::remove_cvref_t<decltype(from)>::value_type;
    if constexpr (std::contiguous_iterator<decltype(from.begin())>) {
        TransferElements(var_accessor, from_ref, to_ref, std::span<const T>(from.begin(), from.end()));
    } else {
        const std::vector<T> all(from.begin(), from.end());
        TransferElements(var_accessor, from_ref, to_ref, std::span<const T>(all));
    }
}

template <nacre::util::StrongIdType Key, IndexedExpr Cond>
Var<Set<Key>> MovableKeysWhere(Model& model, const Cond& cond, const std::shared_ptr<const Set<Key>>& movable_keys) {
    if (movable_keys) {
        return Filter(
            model,
            ConstKeys<Key>(std::vector<Key>(movable_keys->begin(), movable_keys->end()), detail::Issuer::Internal()),
            cond);
    }
    return FilterIndexedExpr(model, cond);
}

template <class Key, class T, class S>
Var<Set<Key>> MovableNonEmptyKeys(Model& model, const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
                                  const std::shared_ptr<const Set<Key>>& movable_keys) {
    const VarArray<Key, std::int64_t> sizes = ContainerSizes(model, set_vars);
    return MovableKeysWhere(model, sizes[model.Each<Key>()] > std::int64_t{0}, movable_keys);
}

template <class Key, class T, class S>
Var<Set<Key>> MovableSplittableKeys(Model& model,
                                    const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
                                    const std::shared_ptr<const Set<Key>>& movable_keys) {
    const VarArray<Key, std::int64_t> sizes = ContainerSizes(model, set_vars);
    return MovableKeysWhere(model, sizes[model.Each<Key>()] >= std::int64_t{2}, movable_keys);
}

template <class Key, class T, class S>
Var<Set<Key>> MovableEmptyKeys(Model& model, const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
                               const std::shared_ptr<const Set<Key>>& movable_keys) {
    const VarArray<Key, std::int64_t> sizes = ContainerSizes(model, set_vars);
    return MovableKeysWhere(model, sizes[model.Each<Key>()] == std::int64_t{0}, movable_keys);
}

}  // namespace detail

struct PartitionSetMoveKind {};

template <class Accept>
struct PartitionSetInsertMoveSpec {
    using Kind = PartitionSetMoveKind;
    double weight;
    double empty_target_prob;
    Accept accept;
};

template <class Accept>
struct PartitionSetSwapMoveSpec {
    using Kind = PartitionSetMoveKind;
    double weight;
    Accept accept;
};

template <class Accept>
struct PartitionSetMergeMoveSpec {
    using Kind = PartitionSetMoveKind;
    double weight;
    Accept accept;
};

template <class Accept>
struct PartitionSetSplitMoveSpec {
    using Kind = PartitionSetMoveKind;
    double weight;
    Accept accept;
};

template <class Accept>
struct PartitionSetRekeyMoveSpec {
    using Kind = PartitionSetMoveKind;
    double weight;
    double empty_target_draw_prob;
    Accept accept;
};

template <class Accept>
struct PartitionSetDissolveMoveSpec {
    using Kind = PartitionSetMoveKind;
    double weight;
    Accept accept;
};

/**
 * @brief ブロック間の要素移動 (Insert) 操作を記述する。
 *
 * 非空ブロックを一様に選び、その中から要素を一様に選んで、移動元以外のブロックから一様に選んだ移動先へ移す。
 * 要素の少ないブロックの要素ほど選ばれやすい。移動先が空ブロックなら `empty_target_prob` の確率で受け入れ、
 * 受け入れないときは移動元以外の非空ブロックから選び直す。固定ブロックは移動元にも移動先にもならない。候補
 * ブロックの制限がある要素は、移動先 (選び直しを含む) を実効候補から引く。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param empty_target_prob 移動先が空ブロックだった場合に移動を受け入れる確率。0.0 なら空ブロックへは移動せず、
 *   ブロック数は単調非増加になる。
 * @param accept 述語は
 *   `bool(const VarAccessor&, nacre::util::RandomEngine& rng, const auto& peek_refs, T elem, Key from,
 *   Key to)` を満たすこと。
 * @post 可動ブロックに居る要素のどれにも行き先が 2 つ以上無い場合は操作を張らない。
 * @post 移動元以外に非空ブロックが存在せず、かつ空ブロックへの移動を受け入れなかった場合、または
 *   規定回数内に選出が成立しなかった場合に操作をスキップする (false 返却)。選出が成立しないのは、述語が
 *   棄却した場合と、候補ブロックの制限がある構成で行き先の無い要素を引いた場合だけである。
 * @throws nacre::util::Exception empty_target_prob が [0, 1] の有限値でない場合。
 * @complexity 張られた操作の 1 反復あたり O(n) (n は関与ブロックの最大要素数。TransferElement に O(n))。
 *             キー選出に、固定ブロックがあれば O(log K)、候補ブロックの制限があれば O(log c) が加わる
 *             (K は可動ブロックの数、c は要素の候補ブロックの数)。空ブロックを受け入れず選び直すと、制限が
 *             無ければ O(log K)、あれば O(c log K) が加わる。
 *             想定規模はブロックの要素数 n = 1〜10⁵ (典型 10〜10²)、可動ブロックの数 K = 1〜10³ (典型 10〜10²)、
 *             候補ブロックの数 c = 1〜K (典型 K)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
PartitionSetInsertMoveSpec<Accept> PartitionSetInsertMove(
    const double weight, const double empty_target_prob = kPartitionSetInsertDefaultEmptyTargetProb,
    Accept accept = Accept{}) {
    if (!(empty_target_prob >= 0.0 && empty_target_prob <= 1.0)) [[unlikely]] {
        throw nacre::util::Exception("empty_target_probは[0, 1]の有限値である必要があります。value = " +
                                         std::to_string(empty_target_prob));
    }
    return {weight, empty_target_prob, std::move(accept)};
}

/**
 * @brief ブロック間の要素交換 (Swap) 操作を記述する。
 *
 * 非空ブロックを 2 つランダムに選び、それぞれから要素を 1 つずつ選んで交換する。固定ブロックは選出の
 * 対象にならない。候補ブロックの制限がある構成では、両方の要素が互いのブロックを実効候補に持つ組だけを
 * 交換する。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 述語は
 *   `bool(const VarAccessor&, nacre::util::RandomEngine& rng, const auto& peek_refs, T elem_a, Key key_a, T elem_b,
 *   Key key_b)` を満たすこと。elem_a が key_a から key_b へ、elem_b が key_b から
 *   key_a へ移る。
 * @post 可動ブロックに居る要素のどれにも行き先が 2 つ以上無い場合は操作を張らない。
 * @post 可動かつ非空なブロックが 2 つ未満の場合、または規定回数内に選出が成立しなかった場合に操作を
 *   スキップする (false 返却)。選出が成立しないのは、述語が棄却した場合と、候補ブロックの制限がある構成で
 *   相手側の候補に合わない組を引いた場合だけである。
 * @complexity 張られた操作の 1 反復あたり O(n) (n は関与ブロックの最大要素数。SwapElements に O(n))。
 *             キー選出に O(log K)、候補ブロックの制限があれば O(log c) が加わる (K は可動ブロックの数、c は
 *             要素の候補ブロックの数)。
 *             想定規模はブロックの要素数 n = 1〜10⁵ (典型 10〜10²)、可動ブロックの数 K = 1〜10³ (典型 10〜10²)、
 *             候補ブロックの数 c = 1〜K (典型 K)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
PartitionSetSwapMoveSpec<Accept> PartitionSetSwapMove(const double weight, Accept accept = Accept{}) {
    return {weight, std::move(accept)};
}

/**
 * @brief ブロック間の全要素移動 (Merge) 操作を記述する。
 *
 * 非空ブロックの全要素を別のブロック (統合先) へ移動し、移動元を空にする。固定ブロックは移動元にも移動先にも
 * ならない。統合先と逃がす先は空でないブロックを優先して引き、移動元のほかに空でない行き先が無いときだけ空ブロック
 * へ移す。候補ブロックの制限がある構成では、統合先は移動元で実効候補が最も少ない要素の候補から引き、統合先を
 * 実効候補に含まない要素を実効候補の別のブロックへ逃がす。移動元のほかに候補を持たない要素は移動元に残る。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 述語は
 *   `bool(const VarAccessor&, nacre::util::RandomEngine& rng, const auto& peek_refs,
 *   std::span<const std::pair<T, Key>> moves, Key from)` を満たすこと。moves は移る要素と行き先の組で、移動元での
 *   並び順。移動元に残る要素は含まない。候補ブロックの制限が無い構成では、全要素の行き先が統合先になる。
 * @post 可動ブロックに居る要素のどれにも行き先が 2 つ以上無い場合は操作を張らない。
 * @post 可動かつ非空なブロックが存在しない場合、または規定回数内に選出が成立しなかった場合に操作をスキップする
 *   (false 返却)。選出が成立しないのは、述語が棄却した場合と、移動元のどの要素も移動元のほかに候補を持たない
 *   場合だけである。
 * @complexity 張られた操作の 1 反復あたり O(m log m + n)
 *             (m は移動元の要素数、n は移動先の要素数。統合先の選出に O(log K)。述語があれば組の列の構築に
 *             O(m))。候補ブロックの制限があれば、行き先の決定に O(m log c + (e + 1) × c log K) が、転送に
 *             O(d × m + 行き先の要素数の和) が加わる (転送は行き先ごとに区間操作 1 組)。K は可動ブロックの数、
 *             c は要素の候補ブロックの数、e は統合先を候補に含まず逃がす要素数、d は行き先の数。
 *             想定規模は移動元の要素数 m = 1〜10⁵ (典型 10〜10²)、移動先の要素数 n = 1〜10⁵ (典型 10〜10²)、
 *             可動ブロックの数 K = 1〜10³ (典型 10〜10²)、候補ブロックの数 c = 1〜K (典型 K)、
 *             e = 0〜m (典型 0〜数件)、d = 1〜min(m, K) (典型 数件)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
PartitionSetMergeMoveSpec<Accept> PartitionSetMergeMove(const double weight, Accept accept = Accept{}) {
    return {weight, std::move(accept)};
}

/**
 * @brief ブロックの分割 (Split) 操作を記述する。
 *
 * 要素数 2 以上のブロックからランダム個数の要素を空ブロックへ移動する。固定ブロックは分割元にも分割先にも
 * ならない。候補ブロックの制限がある構成では、先頭に移す要素を先に引き、分割先をその要素の実効候補に含まれる
 * 空ブロックから引く。選んだ要素のうち、分割先を実効候補に含まない要素は移動元に残る。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 述語は
 *   `bool(const VarAccessor&, nacre::util::RandomEngine& rng, const auto& peek_refs,
 *   std::span<const T> moved_elems, Key from, Key to)` を満たすこと。moved_elems は移す要素群。
 * @post 可動ブロックに居る要素のどれにも行き先が 2 つ以上無い場合は操作を張らない。
 * @post 規定回数内に選出が成立しなかった場合は操作をスキップする (false 返却)。選出が成立しないのは、述語が
 *   棄却した場合と、候補ブロックの制限がある構成で先に引いた要素の実効候補に空ブロックが無い場合だけである。
 * @complexity 張られた操作の 1 反復あたり O(m + s log s)
 *             (m は移動元の要素数、s は移す要素数。キー選出は O(1)。転送は区間操作 1 組)。候補ブロックの制限が
 *             あれば、分割先の選出に O(c log K)、移す要素の絞り込みに O(s log c) が加わる (K は可動ブロックの
 *             数、c は要素の候補ブロックの数)。
 *             想定規模は移動元の要素数 m = 2〜10⁵ (典型 10〜10²)、s = 1〜m − 1 (一様に引くので典型 m / 2 で 5〜50)、
 *             可動ブロックの数 K = 1〜10³ (典型 10〜10²)、候補ブロックの数 c = 1〜K (典型 K)。
 * @note 可動かつ要素数 2 以上のブロックと、可動かつ空のブロックのどちらか一方でも存在しない場合は操作をスキップする。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
PartitionSetSplitMoveSpec<Accept> PartitionSetSplitMove(const double weight, Accept accept = Accept{}) {
    return {weight, std::move(accept)};
}

/**
 * @brief ブロックの要素の付け替え・交換 (Rekey) 操作を記述する。
 *
 * 非空ブロック A と A 以外のブロック B を選び、B が空なら A の全要素を B へ移し (付け替え)、B に要素があれば A と
 * B の要素集合を入れ替える (交換)。B は `empty_target_draw_prob` の確率で空ブロックから、それ以外は A 以外の
 * 非空ブロックから一様に引き、引いた側に行き先が無ければもう一方から引く。固定ブロックは A にも B にもならない。
 * 候補ブロックの制限がある構成では、B は A で実効候補が最も少ない要素の候補から引き、相手のブロックを実効候補に
 * 含まない要素を実効候補の別のブロックへ逃がす。移動元のほかに候補を持たない要素は移動元に残る。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param empty_target_draw_prob 行き先を空ブロックから引く確率。1.0 なら付け替えだけを、0.0 なら交換だけを
 *   試みる (引いた側に行き先が無い場合を除く)。
 * @param accept 述語は
 *   `bool(const VarAccessor&, nacre::util::RandomEngine& rng, const auto& peek_refs,
 *   std::span<const std::pair<T, Key>> moves, Key key_a, Key key_b)` を満たすこと。moves は移る要素と行き先の組で、
 *   key_a から移る要素、続いて key_b から移る要素を、それぞれのブロックでの並び順に並べる。移動元に残る要素は
 *   含まない。候補ブロックの制限が無い構成では、key_a の全要素の行き先が key_b、key_b の全要素の行き先が key_a
 *   になる。
 * @post 可動ブロックに居る要素のどれにも行き先が 2 つ以上無い場合は操作を張らない。
 * @post 可動かつ非空なブロックが存在しない場合、または規定回数内に選出が成立しなかった場合に操作をスキップする
 *   (false 返却)。選出が成立しないのは、述語が棄却した場合、行き先を引けなかった場合、候補ブロックの制限が
 *   ある構成で移る要素が 1 つも無い場合だけである。
 * @throws nacre::util::Exception empty_target_draw_prob が [0, 1] の有限値でない場合。
 * @complexity 張られた操作の 1 反復あたり O(m + n) (m, n は A と B の要素数。転送は区間操作 1〜2 組)。行き先の
 *             選出に O(log K) (K は可動ブロックの数)。候補ブロックの制限があれば、選出に O(c log K)、行き先の
 *             決定に O((m + n) log c + e × c log K) が、転送に O((m + n) log (m + n) + d × (m + n)) が加わる
 *             (c は要素の候補ブロックの数、e は逃がす要素数、d は行き先の数)。
 *             想定規模は要素数 m, n = 0〜10⁵ (典型 10〜10²)、可動ブロックの数 K = 1〜10³ (典型 10〜10²)、
 *             候補ブロックの数 c = 1〜K (典型 K)、e = 0〜m + n (典型 0〜数件)、d = 1〜min(m + n, K) (典型 数件)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
PartitionSetRekeyMoveSpec<Accept> PartitionSetRekeyMove(
    const double weight, const double empty_target_draw_prob = kPartitionRekeyDefaultEmptyTargetDrawProb,
    Accept accept = Accept{}) {
    if (!(empty_target_draw_prob >= 0.0 && empty_target_draw_prob <= 1.0)) [[unlikely]] {
        throw nacre::util::Exception("empty_target_draw_probは[0, 1]の有限値である必要があります。value = " +
                                         std::to_string(empty_target_draw_prob));
    }
    return {weight, empty_target_draw_prob, std::move(accept)};
}

/**
 * @brief ブロックの解体 (Dissolve) 操作を記述する。
 *
 * 非空ブロックを 1 つ選び、その要素を 1 つずつ、移動元以外の非空ブロックへ一様に配って移動元を空にする。
 * 固定ブロックは移動元にも行き先にもならない。候補ブロックの制限がある構成では、要素ごとに実効候補から移動元を
 * 除いて行き先を引き、非空ブロックを優先して、実効候補に非空ブロックが無いときだけ空ブロックへ移す。移動元の
 * ほかに候補を持たない要素は移動元に残る。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 述語は
 *   `bool(const VarAccessor&, nacre::util::RandomEngine& rng, const auto& peek_refs,
 *   std::span<const std::pair<T, Key>> moves, Key from)` を満たすこと。moves は移る要素と行き先の組で、移動元での
 *   並び順。移動元に残る要素は含まない。
 * @post 可動ブロックに居る要素のどれにも行き先が 2 つ以上無い場合は操作を張らない。
 * @post 可動かつ非空なブロックが 2 つ未満の場合、または規定回数内に選出が成立しなかった場合に操作をスキップする
 *   (false 返却)。選出が成立しないのは、述語が棄却した場合と、移動元のどの要素も移動元のほかに候補を持たない
 *   場合だけである。
 * @complexity 張られた操作の 1 反復あたり O(m log K + m log m + d × m + 行き先の要素数の和) (m は移動元の要素数、
 *             K は可動ブロックの数、d は行き先の数。行き先の抽選に要素ごとに O(log K)、転送は行き先ごとに区間操作
 *             1 組で、そのたびに移動元を 1 回走査する)。候補ブロックの制限があれば、行き先の抽選は要素ごとに
 *             O(c log K) になる (c は要素の候補ブロックの数)。
 *             想定規模は移動元の要素数 m = 1〜10⁵ (典型 10〜10²)、K = 1〜10³ (典型 10〜10²)、c = 1〜K (典型 K)、
 *             d = 1〜min(m, K − 1) (典型 min(m, K − 1) の桁で 10〜10²。行き先は移動元以外の非空ブロック K' 個から
 *             要素ごとに独立に一様に引くので、期待値は K' × (1 − (1 − 1/K')^m))。典型の点では d × m と行き先の
 *             要素数の和 (≈ d × 行き先の要素数) がそれぞれ 10²〜10⁴ になり、m log K を上回る支配項である。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
PartitionSetDissolveMoveSpec<Accept> PartitionSetDissolveMove(const double weight, Accept accept = Accept{}) {
    return {weight, std::move(accept)};
}

using StandardPartitionSetMoveSpec = MoveSpec<
    PartitionSetInsertMoveSpec<AcceptSpec<detail::AcceptAll>>, PartitionSetSwapMoveSpec<AcceptSpec<detail::AcceptAll>>,
    PartitionSetMergeMoveSpec<AcceptSpec<detail::AcceptAll>>, PartitionSetSplitMoveSpec<AcceptSpec<detail::AcceptAll>>,
    PartitionSetDissolveMoveSpec<AcceptSpec<detail::AcceptAll>>>;

/**
 * @brief 標準ミックス (Insert / Swap / Merge / Split / Dissolve) を指定した合計重みで記述する。
 *
 * 配分は Insert 0.43 / Swap 0.43 / Merge 0.10 / Split 0.02 / Dissolve 0.02。固有パラメータは既定値、採用可否述語は
 * なし。配分・パラメータ・述語を変えるときは Moves() に記述子を並べる。
 * @param weight 標準配分にこの値を乗じた重みが各操作へ渡る。
 */
inline StandardPartitionSetMoveSpec StandardPartitionSetMoves(const double weight = 1.0) {
    return Moves(PartitionSetInsertMove(weight * kPartitionSetStandardInsertWeight),
                 PartitionSetSwapMove(weight * kPartitionSetStandardSwapWeight),
                 PartitionSetMergeMove(weight * kPartitionSetStandardMergeWeight),
                 PartitionSetSplitMove(weight * kPartitionSetStandardSplitWeight),
                 PartitionSetDissolveMove(weight * kPartitionSetStandardDissolveWeight));
}

namespace detail {

template <bool kRestricted, nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class Accept, class S>
void AddPartitionSetInsertMoveNode(Model& model,
                                   const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
                                   const ResolvedPartitionRules<Key, T>& resolved, const double weight,
                                   const double empty_target_prob, Accept accept) {
    const Var<Set<Key>> non_empty_var = MovableNonEmptyKeys(model, set_vars, resolved.movable_keys);

    model.AddMove(
        detail::LibraryLabel("partition_set_insert_move"), weight, Track(),
        ConcatPeek(Peek(non_empty_var), accept.peek), Out(set_vars), Work(),

        [empty_target_prob, movable_key_count = resolved.movable_key_count, movable_keys = resolved.movable_keys,
         candidate_blocks_of = resolved.candidate_blocks_of,
         pred = std::move(accept.pred)](VarAccessor& var_accessor, nacre::util::RandomEngine& rng,
                                        const auto& input_var_refs, const auto& output_var_refs, const auto&) -> bool {
            const auto& non_empty_ref = std::get<0>(input_var_refs);
            const auto& [set_refs] = output_var_refs;

            const Set<Key>& non_empty_keys = var_accessor.GetValue(non_empty_ref);

            if (non_empty_keys.empty()) {
                return false;
            }

            Key key_a{};
            Key key_b{};
            T elem{};
            bool found = false;
            constexpr std::size_t kAttempts = AttemptsFor<Accept>(kRestricted);
            for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
                const std::size_t idx_a = rng.DrawInt<std::size_t>(0, non_empty_keys.size() - 1);
                key_a = non_empty_keys[idx_a];
                const PartitionSet<T, S>& source = var_accessor.GetValue(set_refs[key_a]);

                const Set<Key>* candidates = nullptr;
                if constexpr (kRestricted) {
                    elem = source[rng.DrawInt<std::size_t>(0, source.size() - 1)];
                    candidates = CandidateBlocksOf(*candidate_blocks_of, elem);
                    const std::optional<Key> drawn =
                        DrawCandidateBlockExcept(rng, candidates, movable_keys.get(), movable_key_count, key_a);
                    if (!drawn.has_value()) continue;
                    key_b = *drawn;
                } else {
                    key_b = DrawKeyExcept(rng, movable_keys.get(), movable_key_count, key_a);
                }

                if (empty_target_prob < 1.0 && !non_empty_keys.contains(key_b)) {
                    if (rng.DrawReal(0.0, 1.0) >= empty_target_prob) {
                        const std::optional<Key> redrawn =
                            DrawCandidateBlockAmong(rng, non_empty_keys, candidates, key_a);
                        if (!redrawn.has_value()) {
                            if constexpr (!kRestricted) return false;
                            continue;
                        }
                        key_b = *redrawn;
                    }
                }

                if constexpr (!kRestricted) {
                    elem = source[rng.DrawInt<std::size_t>(0, source.size() - 1)];
                }

                if constexpr (!IsAcceptAllV<Accept>) {
                    if (!pred(var_accessor, rng, DropFront<1>(input_var_refs), elem, key_a, key_b)) {
                        continue;
                    }
                }
                found = true;
                break;
            }
            if (!found) return false;

            TransferElement(var_accessor, set_refs[key_a], set_refs[key_b], elem);
            return true;
        });
}

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class Accept, class S>
void RegisterPartitionSetInsertMove(Model& model,
                                    const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
                                    const ResolvedPartitionRules<Key, T>& resolved, const double weight,
                                    const double empty_target_prob, Accept accept) {
    if (!detail::ShouldRegisterMove(weight) || resolved.max_candidate_count < 2) return;
    if (resolved.candidate_blocks_of) {
        AddPartitionSetInsertMoveNode<true>(model, set_vars, resolved, weight, empty_target_prob, std::move(accept));
    } else {
        AddPartitionSetInsertMoveNode<false>(model, set_vars, resolved, weight, empty_target_prob, std::move(accept));
    }
}

template <bool kRestricted, nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class Accept, class S>
void AddPartitionSetSwapMoveNode(Model& model, const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
                                 const ResolvedPartitionRules<Key, T>& resolved, const double weight, Accept accept) {
    const Var<Set<Key>> non_empty_var = MovableNonEmptyKeys(model, set_vars, resolved.movable_keys);

    model.AddMove(
        detail::LibraryLabel("partition_set_swap_move"), weight, Track(), ConcatPeek(Peek(non_empty_var), accept.peek),
        Out(set_vars), Work(),

        [candidate_blocks_of = resolved.candidate_blocks_of, pred = std::move(accept.pred)](
            VarAccessor& var_accessor, nacre::util::RandomEngine& rng, const auto& input_var_refs,
            const auto& output_var_refs, const auto&) -> bool {
            const auto& non_empty_ref = std::get<0>(input_var_refs);
            const auto& [set_refs] = output_var_refs;

            const Set<Key>& non_empty_keys = var_accessor.GetValue(non_empty_ref);

            if (non_empty_keys.size() < 2) {
                return false;
            }

            Key key_a{};
            Key key_b{};
            T elem_a{};
            T elem_b{};
            bool found = false;
            constexpr std::size_t kAttempts = AttemptsFor<Accept>(kRestricted);
            for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
                const std::size_t idx_a = rng.DrawInt<std::size_t>(0, non_empty_keys.size() - 1);
                key_a = non_empty_keys[idx_a];

                if constexpr (kRestricted) {
                    const PartitionSet<T, S>& set_a = var_accessor.GetValue(set_refs[key_a]);
                    elem_a = set_a[rng.DrawInt<std::size_t>(0, set_a.size() - 1)];
                    const Set<Key>* const candidates_a = CandidateBlocksOf(*candidate_blocks_of, elem_a);
                    if (candidates_a == nullptr) {
                        key_b = DrawKeyExcept(rng, &non_empty_keys, non_empty_keys.size(), key_a);
                    } else {
                        if (candidates_a->size() < 2) continue;
                        key_b = DrawKeyExcept(rng, candidates_a, candidates_a->size(), key_a);
                        if (!non_empty_keys.contains(key_b)) continue;
                    }
                    const PartitionSet<T, S>& set_b = var_accessor.GetValue(set_refs[key_b]);
                    elem_b = set_b[rng.DrawInt<std::size_t>(0, set_b.size() - 1)];
                    const Set<Key>* const candidates_b = CandidateBlocksOf(*candidate_blocks_of, elem_b);
                    if (candidates_b != nullptr && !candidates_b->contains(key_a)) continue;
                } else {
                    key_b = DrawKeyExcept(rng, &non_empty_keys, non_empty_keys.size(), key_a);
                    const PartitionSet<T, S>& set_a = var_accessor.GetValue(set_refs[key_a]);
                    const PartitionSet<T, S>& set_b = var_accessor.GetValue(set_refs[key_b]);
                    elem_a = set_a[rng.DrawInt<std::size_t>(0, set_a.size() - 1)];
                    elem_b = set_b[rng.DrawInt<std::size_t>(0, set_b.size() - 1)];
                }

                if constexpr (!IsAcceptAllV<Accept>) {
                    if (!pred(var_accessor, rng, DropFront<1>(input_var_refs), elem_a, key_a, elem_b, key_b)) {
                        continue;
                    }
                }
                found = true;
                break;
            }
            if (!found) return false;

            SwapElements(var_accessor, set_refs[key_a], elem_a, set_refs[key_b], elem_b);
            return true;
        });
}

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class Accept, class S>
void RegisterPartitionSetSwapMove(Model& model, const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
                                  const ResolvedPartitionRules<Key, T>& resolved, const double weight, Accept accept) {
    if (!detail::ShouldRegisterMove(weight) || resolved.max_candidate_count < 2) return;
    if (resolved.candidate_blocks_of) {
        AddPartitionSetSwapMoveNode<true>(model, set_vars, resolved, weight, std::move(accept));
    } else {
        AddPartitionSetSwapMoveNode<false>(model, set_vars, resolved, weight, std::move(accept));
    }
}

template <class Refs, nacre::util::StrongIdType T, nacre::util::StrongIdType Key>
void TransferToDestinations(VarAccessor& var_accessor, const Refs& set_refs, const Key from,
                            const std::span<std::pair<T, Key>> moves, std::vector<T>& elems) {
    std::sort(moves.begin(), moves.end(), [](const auto& lhs, const auto& rhs) { return lhs.second < rhs.second; });
    elems.clear();
    for (const auto& [elem, to] : moves) elems.push_back(elem);
    for (std::size_t begin = 0; begin < moves.size();) {
        std::size_t end = begin + 1;
        while (end < moves.size() && moves[end].second == moves[begin].second) ++end;
        TransferElements(var_accessor, set_refs[from], set_refs[moves[begin].second],
                         std::span<const T>(elems.data() + begin, end - begin));
        begin = end;
    }
}

template <bool kRestricted, nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class Accept, class S>
void AddPartitionSetMergeMoveNode(Model& model, const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
                                  const ResolvedPartitionRules<Key, T>& resolved, const double weight, Accept accept) {
    constexpr bool kUsesScratch = kRestricted || !IsAcceptAllV<Accept>;
    const Var<Set<Key>> non_empty_var = MovableNonEmptyKeys(model, set_vars, resolved.movable_keys);
    const auto work = [&] {
        if constexpr (kUsesScratch) {
            return Work(model.AddWork<PartitionTransferScratch<T, Key>>());
        } else {
            return Work();
        }
    }();

    model.AddMove(detail::LibraryLabel("partition_set_merge_move"), weight, Track(),
                  ConcatPeek(Peek(non_empty_var), accept.peek), Out(set_vars), work,

                  [movable_key_count = resolved.movable_key_count, movable_keys = resolved.movable_keys,
                   candidate_blocks_of = resolved.candidate_blocks_of, pred = std::move(accept.pred)](
                      VarAccessor& var_accessor, nacre::util::RandomEngine& rng, const auto& input_var_refs,
                      const auto& output_var_refs, const auto& work_refs) -> bool {
                      const auto& non_empty_ref = std::get<0>(input_var_refs);
                      const auto& [set_refs] = output_var_refs;

                      const Set<Key>& non_empty_keys = var_accessor.GetValue(non_empty_ref);

                      if (non_empty_keys.empty()) {
                          return false;
                      }

                      [[maybe_unused]] PartitionTransferScratch<T, Key>* scratch = nullptr;
                      if constexpr (kUsesScratch) scratch = &var_accessor.MutateValue(std::get<0>(work_refs));
                      Key key_a{};
                      Key key_b{};
                      bool found = false;
                      constexpr std::size_t kAttempts = AttemptsFor<Accept>(kRestricted);
                      for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
                          const std::size_t idx_a = rng.DrawInt<std::size_t>(0, non_empty_keys.size() - 1);
                          key_a = non_empty_keys[idx_a];
                          const PartitionSet<T, S>& elems = var_accessor.GetValue(set_refs[key_a]);

                          const Set<Key>* pivot = nullptr;
                          if constexpr (kRestricted) pivot = SmallestCandidateBlocks(elems, *candidate_blocks_of);
                          const std::optional<Key> drawn = DrawNonEmptyFirstBlockExcept(
                              rng, non_empty_keys, pivot, movable_keys.get(), movable_key_count, key_a);
                          if (!drawn.has_value()) continue;
                          key_b = *drawn;
                          if constexpr (kRestricted) {
                              scratch->moves.clear();
                              PlanBlockDestinations(rng, elems, candidate_blocks_of.get(), non_empty_keys,
                                                    movable_keys.get(), movable_key_count, key_a, key_b,
                                                    scratch->moves);
                              if (scratch->moves.empty()) continue;
                          } else if constexpr (kUsesScratch) {
                              scratch->moves.clear();
                              for (const T elem : elems) scratch->moves.emplace_back(elem, key_b);
                          }

                          if constexpr (!IsAcceptAllV<Accept>) {
                              if (!pred(var_accessor, rng, DropFront<1>(input_var_refs),
                                        std::span<const std::pair<T, Key>>(scratch->moves), key_a)) {
                                  continue;
                              }
                          }
                          found = true;
                          break;
                      }
                      if (!found) return false;

                      if constexpr (kRestricted) {
                          TransferToDestinations(var_accessor, set_refs, key_a,
                                                 std::span<std::pair<T, Key>>(scratch->moves), scratch->elems);
                      } else {
                          TransferAllElements(var_accessor, set_refs[key_a], set_refs[key_b]);
                      }
                      return true;
                  });
}

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class Accept, class S>
void RegisterPartitionSetMergeMove(Model& model,
                                   const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
                                   const ResolvedPartitionRules<Key, T>& resolved, const double weight, Accept accept) {
    if (!detail::ShouldRegisterMove(weight) || resolved.max_candidate_count < 2) return;
    if (resolved.candidate_blocks_of) {
        AddPartitionSetMergeMoveNode<true>(model, set_vars, resolved, weight, std::move(accept));
    } else {
        AddPartitionSetMergeMoveNode<false>(model, set_vars, resolved, weight, std::move(accept));
    }
}

template <bool kRestricted, nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class Accept, class S>
void AddPartitionSetSplitMoveNode(Model& model, const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
                                  const ResolvedPartitionRules<Key, T>& resolved, const double weight, Accept accept) {
    const Var<Set<Key>> splittable_var = MovableSplittableKeys(model, set_vars, resolved.movable_keys);
    const Var<Set<Key>> empty_var = MovableEmptyKeys(model, set_vars, resolved.movable_keys);
    auto work_elems = model.AddWork<std::vector<T>>();

    model.AddMove(detail::LibraryLabel("partition_set_split_move"), weight, Track(),
                  ConcatPeek(Peek(splittable_var, empty_var), accept.peek), Out(set_vars), Work(work_elems),

                  [candidate_blocks_of = resolved.candidate_blocks_of, pred = std::move(accept.pred)](
                      VarAccessor& var_accessor, nacre::util::RandomEngine& rng, const auto& input_var_refs,
                      const auto& output_var_refs, const auto& work_var_refs) -> bool {
                      const auto& splittable_ref = std::get<0>(input_var_refs);
                      const auto& empty_ref = std::get<1>(input_var_refs);
                      const auto& [set_refs] = output_var_refs;
                      const auto& [work_elems_ref] = work_var_refs;

                      const Set<Key>& source_keys = var_accessor.GetValue(splittable_ref);
                      const Set<Key>& empty_keys = var_accessor.GetValue(empty_ref);

                      if (source_keys.empty() || empty_keys.empty()) {
                          return false;
                      }

                      auto& elems = var_accessor.MutateValue(work_elems_ref);
                      Key key_a{};
                      Key key_b{};
                      std::size_t move_count = 0;
                      bool found = false;
                      constexpr std::size_t kAttempts = AttemptsFor<Accept>(kRestricted);
                      for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
                          const std::size_t idx_a = rng.DrawInt<std::size_t>(0, source_keys.size() - 1);
                          key_a = source_keys[idx_a];
                          const PartitionSet<T, S>& source = var_accessor.GetValue(set_refs[key_a]);
                          elems.assign(source.begin(), source.end());
                          std::size_t preselected_count = 0;
                          if constexpr (kRestricted) {
                              const std::size_t head = rng.DrawInt<std::size_t>(0, source.size() - 1);
                              const std::optional<Key> drawn = DrawCandidateBlockAmong(
                                  rng, empty_keys, CandidateBlocksOf(*candidate_blocks_of, source[head]), std::nullopt);
                              if (!drawn.has_value()) continue;
                              key_b = *drawn;
                              std::swap(elems[0], elems[head]);
                              preselected_count = 1;
                          } else {
                              key_b = empty_keys[rng.DrawInt<std::size_t>(0, empty_keys.size() - 1)];
                          }
                          move_count = rng.DrawInt<std::size_t>(1, source.size() - 1);

                          for (std::size_t i = preselected_count; i < move_count; ++i) {
                              const std::size_t j = rng.DrawInt<std::size_t>(i, elems.size() - 1);
                              if (i != j) {
                                  std::swap(elems[i], elems[j]);
                              }
                          }
                          if constexpr (kRestricted) {
                              std::size_t accepted = 0;
                              for (std::size_t i = 0; i < move_count; ++i) {
                                  const Set<Key>* const candidates = CandidateBlocksOf(*candidate_blocks_of, elems[i]);
                                  if (candidates == nullptr || candidates->contains(key_b))
                                      elems[accepted++] = elems[i];
                              }
                              move_count = accepted;
                          }

                          if constexpr (!IsAcceptAllV<Accept>) {
                              if (!pred(var_accessor, rng, DropFront<2>(input_var_refs),
                                        std::span<const T>(elems.data(), move_count), key_a, key_b)) {
                                  continue;
                              }
                          }
                          found = true;
                          break;
                      }
                      if (!found) return false;

                      TransferElements(var_accessor, set_refs[key_a], set_refs[key_b],
                                       std::span<const T>(elems.data(), move_count));
                      return true;
                  });
}

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class Accept, class S>
void RegisterPartitionSetSplitMove(Model& model,
                                   const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
                                   const ResolvedPartitionRules<Key, T>& resolved, const double weight, Accept accept) {
    if (!detail::ShouldRegisterMove(weight) || resolved.max_candidate_count < 2) return;
    if (resolved.candidate_blocks_of) {
        AddPartitionSetSplitMoveNode<true>(model, set_vars, resolved, weight, std::move(accept));
    } else {
        AddPartitionSetSplitMoveNode<false>(model, set_vars, resolved, weight, std::move(accept));
    }
}

template <bool kRestricted, nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class Accept, class S>
void AddPartitionSetRekeyMoveNode(Model& model, const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
                                  const ResolvedPartitionRules<Key, T>& resolved, const double weight,
                                  const double empty_target_draw_prob, Accept accept) {
    constexpr bool kListsMoves = kRestricted || !IsAcceptAllV<Accept>;
    const Var<Set<Key>> non_empty_var = MovableNonEmptyKeys(model, set_vars, resolved.movable_keys);
    const Var<Set<Key>> empty_var = MovableEmptyKeys(model, set_vars, resolved.movable_keys);

    model.AddMove(
        detail::LibraryLabel("partition_set_rekey_move"), weight, Track(),
        ConcatPeek(Peek(non_empty_var, empty_var), accept.peek), Out(set_vars),
        Work(model.AddWork<PartitionTransferScratch<T, Key>>()),

        [movable_key_count = resolved.movable_key_count, movable_keys = resolved.movable_keys,
         candidate_blocks_of = resolved.candidate_blocks_of, empty_target_draw_prob, pred = std::move(accept.pred)](
            VarAccessor& var_accessor, nacre::util::RandomEngine& rng, const auto& input_var_refs,
            const auto& output_var_refs, const auto& work_refs) -> bool {
            const auto& [set_refs] = output_var_refs;

            const Set<Key>& non_empty_keys = var_accessor.GetValue(std::get<0>(input_var_refs));
            const Set<Key>& empty_keys = var_accessor.GetValue(std::get<1>(input_var_refs));
            if (non_empty_keys.empty()) return false;

            PartitionTransferScratch<T, Key>& scratch = var_accessor.MutateValue(std::get<0>(work_refs));
            Key key_a{};
            Key key_b{};
            std::size_t split = 0;
            bool found = false;
            constexpr std::size_t kAttempts = AttemptsFor<Accept>(kRestricted);
            for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
                key_a = non_empty_keys[rng.DrawInt<std::size_t>(0, non_empty_keys.size() - 1)];
                const PartitionSet<T, S>& elems_a = var_accessor.GetValue(set_refs[key_a]);

                const Set<Key>* pivot = nullptr;
                if constexpr (kRestricted) pivot = SmallestCandidateBlocks(elems_a, *candidate_blocks_of);
                const std::optional<Key> drawn =
                    DrawRekeyTarget(rng, non_empty_keys, empty_keys, pivot, key_a, empty_target_draw_prob);
                if (!drawn.has_value()) continue;
                key_b = *drawn;

                if constexpr (kListsMoves) {
                    const PartitionSet<T, S>& set_b = var_accessor.GetValue(set_refs[key_b]);
                    scratch.moves.clear();
                    PlanBlockDestinations(rng, elems_a, candidate_blocks_of.get(), non_empty_keys, movable_keys.get(),
                                          movable_key_count, key_a, key_b, scratch.moves);
                    split = scratch.moves.size();
                    PlanBlockDestinations(rng, set_b, candidate_blocks_of.get(), non_empty_keys, movable_keys.get(),
                                          movable_key_count, key_b, key_a, scratch.moves);
                    if (scratch.moves.empty()) continue;
                }

                if constexpr (!IsAcceptAllV<Accept>) {
                    if (!pred(var_accessor, rng, DropFront<2>(input_var_refs),
                              std::span<const std::pair<T, Key>>(scratch.moves), key_a, key_b)) {
                        continue;
                    }
                }
                found = true;
                break;
            }
            if (!found) return false;

            if constexpr (kRestricted) {
                const std::span<std::pair<T, Key>> moves(scratch.moves);
                TransferToDestinations(var_accessor, set_refs, key_a, moves.first(split), scratch.elems);
                TransferToDestinations(var_accessor, set_refs, key_b, moves.subspan(split), scratch.elems);
            } else {
                const PartitionSet<T, S>& set_b = var_accessor.GetValue(set_refs[key_b]);
                scratch.elems.assign(set_b.begin(), set_b.end());
                TransferAllElements(var_accessor, set_refs[key_a], set_refs[key_b]);
                if (!scratch.elems.empty()) {
                    TransferElements(var_accessor, set_refs[key_b], set_refs[key_a], std::span<const T>(scratch.elems));
                }
            }
            return true;
        });
}

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class Accept, class S>
void RegisterPartitionSetRekeyMove(Model& model,
                                   const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
                                   const ResolvedPartitionRules<Key, T>& resolved, const double weight,
                                   const double empty_target_draw_prob, Accept accept) {
    if (!detail::ShouldRegisterMove(weight) || resolved.max_candidate_count < 2) return;
    if (resolved.candidate_blocks_of) {
        AddPartitionSetRekeyMoveNode<true>(model, set_vars, resolved, weight, empty_target_draw_prob,
                                           std::move(accept));
    } else {
        AddPartitionSetRekeyMoveNode<false>(model, set_vars, resolved, weight, empty_target_draw_prob,
                                            std::move(accept));
    }
}

template <bool kRestricted, nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class Accept, class S>
void AddPartitionSetDissolveMoveNode(Model& model,
                                     const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
                                     const ResolvedPartitionRules<Key, T>& resolved, const double weight,
                                     Accept accept) {
    const Var<Set<Key>> non_empty_var = MovableNonEmptyKeys(model, set_vars, resolved.movable_keys);

    model.AddMove(detail::LibraryLabel("partition_set_dissolve_move"), weight, Track(),
                  ConcatPeek(Peek(non_empty_var), accept.peek), Out(set_vars),
                  Work(model.AddWork<PartitionTransferScratch<T, Key>>()),

                  [movable_key_count = resolved.movable_key_count, movable_keys = resolved.movable_keys,
                   candidate_blocks_of = resolved.candidate_blocks_of, pred = std::move(accept.pred)](
                      VarAccessor& var_accessor, nacre::util::RandomEngine& rng, const auto& input_var_refs,
                      const auto& output_var_refs, const auto& work_refs) -> bool {
                      const auto& [set_refs] = output_var_refs;

                      const Set<Key>& non_empty_keys = var_accessor.GetValue(std::get<0>(input_var_refs));
                      if (non_empty_keys.size() < 2) return false;

                      PartitionTransferScratch<T, Key>& scratch = var_accessor.MutateValue(std::get<0>(work_refs));
                      Key key_a{};
                      bool found = false;
                      constexpr std::size_t kAttempts = AttemptsFor<Accept>(kRestricted);
                      for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
                          key_a = non_empty_keys[rng.DrawInt<std::size_t>(0, non_empty_keys.size() - 1)];
                          const PartitionSet<T, S>& from = var_accessor.GetValue(set_refs[key_a]);
                          scratch.moves.clear();
                          PlanBlockDestinations(rng, from, candidate_blocks_of.get(), non_empty_keys,
                                                movable_keys.get(), movable_key_count, key_a, std::nullopt,
                                                scratch.moves);
                          if (scratch.moves.empty()) continue;

                          if constexpr (!IsAcceptAllV<Accept>) {
                              if (!pred(var_accessor, rng, DropFront<1>(input_var_refs),
                                        std::span<const std::pair<T, Key>>(scratch.moves), key_a)) {
                                  continue;
                              }
                          }
                          found = true;
                          break;
                      }
                      if (!found) return false;

                      TransferToDestinations(var_accessor, set_refs, key_a, std::span<std::pair<T, Key>>(scratch.moves),
                                             scratch.elems);
                      return true;
                  });
}

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class Accept, class S>
void RegisterPartitionSetDissolveMove(Model& model,
                                      const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
                                      const ResolvedPartitionRules<Key, T>& resolved, const double weight,
                                      Accept accept) {
    if (!detail::ShouldRegisterMove(weight) || resolved.max_candidate_count < 2) return;
    if (resolved.candidate_blocks_of) {
        AddPartitionSetDissolveMoveNode<true>(model, set_vars, resolved, weight, std::move(accept));
    } else {
        AddPartitionSetDissolveMoveNode<false>(model, set_vars, resolved, weight, std::move(accept));
    }
}

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class M, class S>
void ApplyPartitionSetMove(Model& model, const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
                           const ResolvedPartitionRules<Key, T>& resolved, const M& move) {
    static_assert(kIsMoveOf<M, PartitionSetMoveKind>,
                  "分割ブロック群の変数には分割ブロック群の操作記述子のみ指定できます。");
    MoveRegistrar<M>::Register(model, set_vars, resolved, move);
}

template <class Accept>
struct MoveRegistrar<PartitionSetInsertMoveSpec<Accept>> {
    template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class S>
    static void Register(Model& model, const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
                         const ResolvedPartitionRules<Key, T>& resolved,
                         const PartitionSetInsertMoveSpec<Accept>& move) {
        RegisterPartitionSetInsertMove(model, set_vars, resolved, move.weight, move.empty_target_prob, move.accept);
    }
};

template <class Accept>
struct MoveRegistrar<PartitionSetSwapMoveSpec<Accept>> {
    template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class S>
    static void Register(Model& model, const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
                         const ResolvedPartitionRules<Key, T>& resolved, const PartitionSetSwapMoveSpec<Accept>& move) {
        RegisterPartitionSetSwapMove(model, set_vars, resolved, move.weight, move.accept);
    }
};

template <class Accept>
struct MoveRegistrar<PartitionSetMergeMoveSpec<Accept>> {
    template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class S>
    static void Register(Model& model, const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
                         const ResolvedPartitionRules<Key, T>& resolved,
                         const PartitionSetMergeMoveSpec<Accept>& move) {
        RegisterPartitionSetMergeMove(model, set_vars, resolved, move.weight, move.accept);
    }
};

template <class Accept>
struct MoveRegistrar<PartitionSetSplitMoveSpec<Accept>> {
    template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class S>
    static void Register(Model& model, const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
                         const ResolvedPartitionRules<Key, T>& resolved,
                         const PartitionSetSplitMoveSpec<Accept>& move) {
        RegisterPartitionSetSplitMove(model, set_vars, resolved, move.weight, move.accept);
    }
};

template <class Accept>
struct MoveRegistrar<PartitionSetRekeyMoveSpec<Accept>> {
    template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class S>
    static void Register(Model& model, const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
                         const ResolvedPartitionRules<Key, T>& resolved,
                         const PartitionSetRekeyMoveSpec<Accept>& move) {
        RegisterPartitionSetRekeyMove(model, set_vars, resolved, move.weight, move.empty_target_draw_prob, move.accept);
    }
};

template <class Accept>
struct MoveRegistrar<PartitionSetDissolveMoveSpec<Accept>> {
    template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class S>
    static void Register(Model& model, const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
                         const ResolvedPartitionRules<Key, T>& resolved,
                         const PartitionSetDissolveMoveSpec<Accept>& move) {
        RegisterPartitionSetDissolveMove(model, set_vars, resolved, move.weight, move.accept);
    }
};

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class... M, class S>
void ApplyPartitionSetMoves(Model& model, const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
                            const ResolvedPartitionRules<Key, T>& resolved, const MoveSpec<M...>& moves) {
    std::apply([&](const M&... move) { (ApplyPartitionSetMove(model, set_vars, resolved, move), ...); }, moves.tuple_);
}

struct NoPinnedElems {
    template <class T, class Key>
    bool operator()(T, Key) const noexcept {
        return false;
    }
};

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class S>
ResolvedPartitionRules<Key, T> ResolvePartitionSetRules(
    Model& model, const nacre::util::IdVector<Key, Var<PartitionSet<T, S>>>& set_vars,
    const PartitionSetMoveRules<Key, T>& rules) {
    return ResolvePartitionRules(model, set_vars, rules.fixed_keys, rules.candidate_blocks, NoPinnedElems{});
}

}  // namespace detail

/**
 * @brief 宣言済みの分割ブロック変数群へ操作を張る。
 *
 * 候補ブロックを指定すると、各要素は実効候補 (候補のうち可動なブロック) の間でだけ動く。
 * @tparam S ブロックの記憶域の型 (`PartitionSet` か `BitmapPartitionSet` か。引数から推論する)。
 * @post moves の指定に従い操作ノードが登録される。可動ブロックに居る要素のどれにも行き先が 2 つ以上無い
 *   場合は何も登録しない。
 * @post 固定ブロックの内容は探索を通じて初期値のまま変わらない。
 * @throws nacre::util::Exception moves の記述子の weight が負・NaN・±Inf の場合 (登録時、常時検査)。
 * @throws nacre::util::Exception rules の定数の欄 (fixed_keys・candidate_blocks) が未発行か、model
 *         以外のモデルで発行された場合 (登録時)。
 * @throws nacre::util::Exception vars の発行元が model と違う場合 (未発行の配列を含む)。
 * @throws nacre::util::Exception vars が空、rules.fixed_keys がブロックの範囲外のキーを含む場合、
 *         rules.candidate_blocks の表の大きさが要素のキー空間と一致しないか、範囲外のキーを含むか、
 *         可動ブロックに居る要素の実効候補が空の場合、または初期値で実効候補の外に居る要素がある場合。
 * @throws nacre::util::Exception (Debug 限定) Move の手の後で、固定キーのブロックの内容が初期値と異なるか、要素が
 *         実効候補の外のブロックに居る場合。Move の契約 "partition_set_moves" (`Model::AddMoveContract`) が、
 *         手を打った Move を名指して送出する。
 * @complexity O(固定ブロックの総要素数 + ブロック数 + 総要素数 + 候補の総数 × log 候補数)。
 * @note 同じ変数へは 1 度だけ呼ぶ。
 * @note 候補ブロックの制限が無い構成は、抽選の手順も乱数の消費も候補ブロックを指定しないときと変わらない。
 */
template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T,
          MoveSpecType MovesT = StandardPartitionSetMoveSpec, class S = detail::SetStorage<T>>
void AddPartitionSetMoves(Model& model, const VarArray<Key, PartitionSet<T, S>>& vars,
                          const PartitionSetMoveRules<Key, T>& rules = {},
                          const MovesT& moves = StandardPartitionSetMoves()) {
    model.CheckHandleModelId(vars);
    const detail::ResolvedPartitionRules<Key, T> resolved =
        detail::ResolvePartitionSetRules<Key, T>(model, detail::VarsOf(vars), rules);
    detail::ThrowIfOutsideCandidateBlocks(model, detail::VarsOf(vars), resolved);
    model.AddMoveContract(
        detail::LibraryLabel("partition_set_moves"), In(vars),
        [contract = detail::MakePartitionContract(model, detail::VarsOf(vars), resolved, rules.fixed_keys)](
            const VarAccessor& va, const auto& inputs) {
            const auto& [set_refs] = inputs;
            return detail::DescribePartitionViolation(va, set_refs, contract);
        });
    detail::ApplyPartitionSetMoves(model, detail::VarsOf(vars), resolved, moves);
}

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_PARTITION_SET_MOVE_H
