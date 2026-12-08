#ifndef NACRE_CBLS_PARTITION_SEQUENCE_MOVE_H
#define NACRE_CBLS_PARTITION_SEQUENCE_MOVE_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/cbls/decision_spec.h"
#include "nacre/cbls/detail/initial_value_violation.h"
#include "nacre/cbls/detail/ordered_array_move.h"
#include "nacre/cbls/detail/partition_array.h"
#include "nacre/cbls/detail/partition_blocks.h"
#include "nacre/cbls/mapping.h"
#include "nacre/cbls/model.h"
#include "nacre/cbls/move_accept.h"
#include "nacre/cbls/move_spec.h"
#include "nacre/cbls/order_relations.h"
#include "nacre/cbls/ordered_move.h"
#include "nacre/cbls/partition_sequence.h"
#include "nacre/cbls/partition_sequence_move_rules.h"
#include "nacre/cbls/route_move.h"
#include "nacre/cbls/set.h"
#include "nacre/cbls/tuning.h"
#include "nacre/cbls/var.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/random.h"

namespace nacre::cbls {

struct PartitionSequenceMoveKind {};

template <class Source, class Accept>
struct PartitionSequenceInsertMoveSpec {
    using Kind = PartitionSequenceMoveKind;
    double weight;
    double empty_target_prob;
    Source source;
    Accept accept;
};

template <class Accept>
struct PartitionSequenceSwapMoveSpec {
    using Kind = PartitionSequenceMoveKind;
    double weight;
    Accept accept;
};

template <class Accept>
struct PartitionSequenceMergeMoveSpec {
    using Kind = PartitionSequenceMoveKind;
    double weight;
    Accept accept;
};

template <class Accept>
struct PartitionSequenceSplitMoveSpec {
    using Kind = PartitionSequenceMoveKind;
    double weight;
    Accept accept;
};

template <class Accept>
struct PartitionSequenceRekeyMoveSpec {
    using Kind = PartitionSequenceMoveKind;
    double weight;
    double empty_target_draw_prob;
    Accept accept;
};

template <class Accept>
struct PartitionSequenceDissolveMoveSpec {
    using Kind = PartitionSequenceMoveKind;
    double weight;
    Accept accept;
};

/**
 * @brief 列の間の要素移動 (Insert) 操作を記述する。置く位置は前後関係が許す範囲から一様に引く。
 *
 * 移動元の列と、その可動部分の要素を引き、要素の候補の列から移動先を引いて、移動先の前後関係が許す位置へ移す。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param empty_target_prob 移動先が空の列だった場合に移動を受け入れる確率。受け入れない場合は空でない列から移動先を
 *        引き直す。
 * @param accept 述語は
 *        `bool(const VarAccessor&, nacre::util::RandomEngine&, const auto& peek_refs, T elem, Key from, Key to,
 *        std::size_t index)` を満たすこと (index は移動先で要素が占める位置)。
 * @post 張られた操作は、述語が棄却した場合と、候補ブロックの制限がある構成で引いた要素の移動先を引けなかった
 *       場合に規定回数まで引き直し、採用できる選出を引けなければ操作をスキップする
 *       (false 返却)。制限も述語も無ければ引き直さない。
 * @throws nacre::util::Exception empty_target_prob が [0, 1] の外、または NaN の場合。
 * @complexity 張られた操作の 1 反復あたり O(n) (n は移動元と移動先の列の長さ。要素の移し替えに O(n))。
 *   候補ブロックの制限があれば移動先の抽選に O(log c) (c は要素の候補ブロックの数) が加わる。
 *   空の列を受け入れず引き直せば、制限が無ければ O(log K)、あれば O(c log K) (K は列の数) が加わる。
 *   前後関係があれば、置ける位置の探索に辿った依存の数が加わる。
 *   想定規模は列の長さ n = 1〜10³ (典型 10〜10²)、塊の列の記憶域では n = 10³〜10⁶ (典型 10⁴)、列の数 K = 1〜10³ (典型
 * 10〜10²)、 候補ブロックの数 c = 1〜K (典型 K)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
    requires(!OrderedCandidateSource<Accept>)
PartitionSequenceInsertMoveSpec<UniformPairSource, Accept> PartitionSequenceInsertMove(
    const double weight, const double empty_target_prob = kPartitionSequenceInsertDefaultEmptyTargetProb,
    Accept accept = Accept{}) {
    if (!(empty_target_prob >= 0.0 && empty_target_prob <= 1.0)) [[unlikely]] {
        throw nacre::util::Exception("empty_target_probは[0, 1]の有限値である必要があります。value = " +
                                         std::to_string(empty_target_prob));
    }
    return {weight, empty_target_prob, UniformPairSource{}, std::move(accept)};
}

/**
 * @brief 列の間の要素移動 (Insert) 操作を記述する。要素を、別の列に居る距離近傍の要素の隣へ移す。
 *
 * 移動元の列と、その可動部分の要素 A を引き、A の近傍表の行から別の可動な列に居る相手 B を引いて、B の直前か
 * 直後のうち前後関係が許す位置へ移す。移動先は B の列で決まり、空の列へは移さない。一様版と同じ配列へ併せて
 * 並べられる。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param source Nearest で作る。
 * @param accept 述語の形は一様版と同じ。
 * @post 張られた操作は、A の近傍に使える相手が居ない場合、相手の直前にも直後にも前後関係が置くことを許さない
 *       場合、述語が棄却した場合に規定回数まで引き直し、採用できる選出を引けなければ
 *       操作をスキップする (false 返却)。述語が無くても引き直す。
 * @complexity 張られた操作の 1 反復あたり O(n) (n は移動元と移動先の列の長さ。要素の移し替えに O(n))。
 *   引いた相手が使えなければ、近傍表の行の走査に O(k log c) (k は行の長さ、c は要素の候補ブロックの数。
 *   制限が無ければ O(k)) が加わる。前後関係があれば、置ける位置の探索に辿った依存の数が加わる。
 *   想定規模は列の長さ n = 1〜10³ (典型 10〜10²)、塊の列の記憶域では n = 10³〜10⁶ (典型 10⁴)、近傍表の行長 k = 1〜10²
 * (典型 10)、 候補ブロックの数 c = 1〜10³ (典型 10〜10²)。
 */
template <nacre::util::StrongIdType T, class Accept = AcceptSpec<detail::AcceptAll>>
PartitionSequenceInsertMoveSpec<NearestNeighborSource<T>, Accept> PartitionSequenceInsertMove(
    const double weight, NearestNeighborSource<T> source, Accept accept = Accept{}) {
    return {weight, kPartitionSequenceInsertDefaultEmptyTargetProb, std::move(source), std::move(accept)};
}

/**
 * @brief 列の間の要素交換 (Swap) 操作を記述する。
 *
 * 異なる 2 つの列 A, B を一様に引き、A の可動部分のうち B へ置ける要素 a と、B の可動部分のうち A へ置ける要素
 * b を一様に引く。置けるとは、要素の候補ブロックに相手の列が入ることである。A から a を抜いて b を置き、B から
 * b を抜いて a を置く。置く位置は、抜いた要素の位置が前後関係を満たすならその位置 (同じ位置での差し替え) で、
 * 満たさなければ前後関係を満たす範囲から一様に引く。各列の長さを変えない。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 述語は
 *        `bool(const VarAccessor&, nacre::util::RandomEngine&, const auto& peek_refs, T elem_a, Key key_a,
 *        T elem_b, Key key_b, std::size_t index_a, std::size_t index_b)` を満たすこと。key_a の列から elem_a が
 *        抜けて elem_b が位置 index_b に入り、key_b の列から elem_b が抜けて elem_a が位置 index_a に入る (位置は
 *        交換後の列でのもの)。
 * @post 張られた操作は、どちらかに相手へ置ける要素が無い列の対しか規定回数内に引けな
 *       かった場合、または述語が回数内に選出を採用しなかった場合にスキップする (false 返却)。両者は引き直しの
 *       回数を共有する。制限も述語も無ければ引き直さない。
 * @complexity 張られた操作の 1 反復あたり O(n) (n は関与する列の長さ。同じ位置での差し替えなら O(1))。
 *   候補ブロックの制限があれば、置ける要素の数え上げに O(n log c) (c は候補ブロックの数) が加わる。
 *   前後関係があれば、置く位置の探索に辿った依存の数が加わる。
 *   想定規模は列の長さ n = 1〜10³ (典型 10〜10²)、塊の列の記憶域では n = 10³〜10⁶ (典型 10⁴)、候補ブロックの数 c =
 * 1〜10³ (典型 10〜10²)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
PartitionSequenceSwapMoveSpec<Accept> PartitionSequenceSwapMove(const double weight, Accept accept = Accept{}) {
    return {weight, std::move(accept)};
}

/**
 * @brief 列の可動部分の併合 (Merge) 操作を記述する。
 *
 * 列の可動部分 (固定接頭辞より後の全要素) を並びを保った塊として、別の列 (統合先) の前後関係が許す位置へ
 * つなぐ。塊のどの要素にとっても許される位置が無い組は引き直す。統合先と逃がす先は空でない列を優先して引き、
 * 移動元のほかに空でない行き先が無いときだけ空の列へ移す。候補ブロックの制限がある構成では、統合先は可動部分で実効候補が最も少ない要素の候補から引く。統合先を
 * 実効候補に含まない要素は、実効候補の別の列の、前後関係が許す位置へ移る。移動元のほかに候補を持たない要素は
 * 移動元に残る。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 述語は
 *        `bool(const VarAccessor&, nacre::util::RandomEngine&, const auto& peek_refs,
 *        std::span<const std::pair<T, Key>> moves, Key from)` を満たすこと。moves は移る要素と行き先の組で、
 *        移動元での並び順。移動元に残る要素は含まない。候補ブロックの制限が無い構成では、全要素の行き先が統合先に
 *        なる。
 * @post 張られた操作は、候補ブロックの制限がある構成で統合先か移せる要素を引けなかった場合、前後関係が塊を
 *       つなぐ位置を許さない場合、述語が棄却した場合に規定回数まで引き直し、採用できる
 *       選出を引けなければ操作をスキップする (false 返却)。制限も前後関係も述語も無ければ引き直さない。
 * @complexity 張られた操作の 1 反復あたり O(n) (n は移動元と移動先の列の長さ。塊の移し替えに O(n))。
 *   前後関係があれば、塊の各要素の置ける位置の探索に辿った依存の数が加わる。
 *   候補ブロックの制限があれば O(n × (r + log c) + e × (c log K + n)) になる (r は移る要素の連続する塊の
 *   数、e は逃がす要素数、c は候補ブロックの数、K は列の数)。
 *   想定規模は列の長さ n = 1〜10³ (典型 10〜10²)、塊の列の記憶域では n = 10³〜10⁶ (典型 10⁴)、列の数 K = 1〜10³ (典型
 * 10〜10²)、 候補ブロックの数 c = 1〜K (典型 K)、塊の数 r = 1〜n (典型 数件)、逃がす要素数 e = 0〜n (典型 0〜数件)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
PartitionSequenceMergeMoveSpec<Accept> PartitionSequenceMergeMove(const double weight, Accept accept = Accept{}) {
    return {weight, std::move(accept)};
}

/**
 * @brief 列の可動な区間の分割 (Split) 操作を記述する。
 *
 * 列の可動部分から連続区間を引き、並びを保って空の列へ移す。移動元には 1 要素以上を残す。候補ブロックの制限が
 * ある構成では、開始位置を先に引き、分割先を開始位置の要素の実効候補に含まれる空の列から引く。区間のうち分割先を実効候補に含まない要素は移動元に残る。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 述語は
 *        `bool(const VarAccessor&, nacre::util::RandomEngine&, const auto& peek_refs, std::span<const T> moved,
 *        Key from, Key to)` を満たすこと。
 * @post 張られた操作は、候補ブロックの制限がある構成で開始位置の要素の実効候補に空の列が無い場合と、述語が
 *       棄却した場合に規定回数まで引き直し、採用できる選出を引けなければ操作をスキップ
 *       する (false 返却)。制限も述語も無ければ引き直さない。
 * @complexity 張られた操作の 1 反復あたり O(n) (n は移動元の列の長さ。区間の移し替えに O(n))。
 *   候補ブロックの制限があれば O(n × (r + log c) + c log K) になる (r は移る要素の連続する塊の数、c は
 *   候補ブロックの数、K は列の数)。
 *   想定規模は列の長さ n = 1〜10³ (典型 10〜10²)、塊の列の記憶域では n = 10³〜10⁶ (典型 10⁴)、列の数 K = 1〜10³ (典型
 * 10〜10²)、 候補ブロックの数 c = 1〜K (典型 K)、塊の数 r = 1〜n (典型 数件)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
PartitionSequenceSplitMoveSpec<Accept> PartitionSequenceSplitMove(const double weight, Accept accept = Accept{}) {
    return {weight, std::move(accept)};
}

/**
 * @brief 列の可動部分の付け替え・交換 (Rekey) 操作を記述する。
 *
 * 可動部分 (固定接頭辞より後の全要素) が空でない列 A と、A 以外の可動な列 B を引く。B の可動部分が空なら A の
 * 可動部分を B へ移し (付け替え)、空でなければ A と B の可動部分を入れ替える (交換)。可動部分は並びを保った塊の
 * まま、行き先の固定接頭辞の直後へ置く。B は `empty_target_draw_prob` の確率で可動部分が空の列から、それ以外は
 * A 以外の可動部分が空でない列から一様に引き、引いた側に行き先が無ければもう一方から引く。
 *
 * 候補ブロックの制限がある構成では、B は A の可動部分で実効候補が最も少ない要素の候補から引き、相手の列を
 * 実効候補に含まない要素を、実効候補の別の列の、前後関係が許す位置へ逃がす。移動元のほかに候補を
 * 持たない要素は移動元に残る。残る要素がある列では、入る塊を接頭辞と残る要素から成る手の後の列の、前後関係が
 * 許す位置から一様に引いて置き、そのような位置が無い組は引き直す。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param empty_target_draw_prob 1.0 なら付け替えだけを、0.0 なら交換だけを試みる (引いた側に行き先が無い場合を
 *        除く)。
 * @param accept 述語は
 *        `bool(const VarAccessor&, nacre::util::RandomEngine&, const auto& peek_refs,
 *        std::span<const std::pair<T, Key>> moves, Key key_a, Key key_b)` を満たすこと。moves は移る要素と行き先の
 *        組で、key_a から移る要素、続いて key_b から移る要素を、それぞれの列での並び順に並べる。移動元に残る要素は
 *        含まない。候補ブロックの制限が無い構成では、key_a の可動部分の行き先が key_b、key_b の可動部分の行き先が
 *        key_a になる。
 * @post 張られた操作は、行き先を引けなかった場合、候補ブロックの制限がある構成で移る要素が 1 つも無いか入る塊を
 *       置ける位置が無い場合、述語が棄却した場合に規定回数まで引き直し、採用できる選出を
 *       引けなければ操作をスキップする (false 返却)。制限も述語も無ければ引き直さない。
 * @throws nacre::util::Exception empty_target_draw_prob が [0, 1] の外、または NaN の場合。
 * @complexity 張られた操作の 1 反復あたり O(n) (n は A と B の列の長さ。塊の移し替えに O(n))。行き先の選出に
 *   O(log K) (K は列の数)。候補ブロックの制限があれば O(n × (r + log c) + e × (c log K + n)) が加わる (r は移る
 *   要素の連続する塊の数、e は逃がす要素数、c は候補ブロックの数)。残る要素と前後関係の両方があれば、入る塊の
 *   各要素の置ける位置の探索に辿った依存の数 × log n が加わる。
 *   想定規模は列の長さ n = 1〜10³ (典型 10〜10²)、塊の列の記憶域では n = 10³〜10⁶ (典型 10⁴)、列の数 K = 1〜10³ (典型
 * 10〜10²)、 候補ブロックの数 c = 1〜K (典型 K)、塊の数 r = 1〜n (典型 数件)、逃がす要素数 e = 0〜n (典型 0〜数件)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
PartitionSequenceRekeyMoveSpec<Accept> PartitionSequenceRekeyMove(
    const double weight, const double empty_target_draw_prob = kPartitionRekeyDefaultEmptyTargetDrawProb,
    Accept accept = Accept{}) {
    if (!(empty_target_draw_prob >= 0.0 && empty_target_draw_prob <= 1.0)) [[unlikely]] {
        throw nacre::util::Exception("empty_target_draw_probは[0, 1]の有限値である必要があります。value = " +
                                         std::to_string(empty_target_draw_prob));
    }
    return {weight, empty_target_draw_prob, std::move(accept)};
}

/**
 * @brief 列の可動部分の解体 (Dissolve) 操作を記述する。
 *
 * 可動部分が空でない列を 1 つ引き、その可動部分の要素を 1 つずつ、移動元以外の空でない列の、前後関係が許す位置へ
 * 一様に配って可動部分を空にする。候補ブロックの制限がある構成では、要素ごとに実効候補から移動元を除いて行き先を
 * 引き、空でない列を優先して、実効候補に空でない列が無いときだけ空の列へ移す。移動元のほかに候補を持たない要素は
 * 移動元に残る。前後関係では引き直さない。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 述語は
 *        `bool(const VarAccessor&, nacre::util::RandomEngine&, const auto& peek_refs,
 *        std::span<const std::pair<T, Key>> moves, Key from)` を満たすこと。moves は移る要素と行き先の組で、移動元
 *        での並び順。移動元に残る要素は含まない。
 * @post 張られた操作は、移動元のほかに空でない可動な列が無ければスキップする (false 返却)。候補ブロックの制限が
 *       ある構成で移せる要素が無い場合と、述語が棄却した場合に規定回数まで引き直し、採用
 *       できる選出を引けなければ操作をスキップする。制限も述語も無ければ引き直さない。
 * @complexity 張られた操作の 1 反復あたり O(m × (log K + n)) (m は移動元の可動部分の長さ、K は列の数、n は関与する
 *   列の長さ。要素ごとに行き先の抽選と移し替え)。前後関係があれば、要素ごとに置ける位置の探索に辿った依存の数が
 *   加わる。候補ブロックの制限があれば、行き先の抽選は要素ごとに O(c log K) になる (c は候補ブロックの数)。
 *   想定規模は列の長さ n = 1〜10³ (典型 10〜10²)、塊の列の記憶域では n = 10³〜10⁶ (典型 10⁴)、m = 1〜n (典型
 * 10〜10²)、列の数 K = 1〜10³ (典型 10〜10²)、 候補ブロックの数 c = 1〜K (典型 K)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
PartitionSequenceDissolveMoveSpec<Accept> PartitionSequenceDissolveMove(const double weight, Accept accept = Accept{}) {
    return {weight, std::move(accept)};
}

using StandardPartitionSequenceMoveSpec =
    MoveSpec<OrderedRelocateMoveSpec<UniformPairSource, AcceptSpec<detail::AcceptAll>>,
             OrderedSwapMoveSpec<UniformPairSource, AcceptSpec<detail::AcceptAll>>,
             OrderedTwoOptMoveSpec<UniformPairSource, AcceptSpec<detail::AcceptAll>>,
             OrderedOrOptMoveSpec<UniformPairSource, AcceptSpec<detail::AcceptAll>>,
             PartitionSequenceInsertMoveSpec<UniformPairSource, AcceptSpec<detail::AcceptAll>>,
             PartitionSequenceSwapMoveSpec<AcceptSpec<detail::AcceptAll>>,
             PartitionSequenceMergeMoveSpec<AcceptSpec<detail::AcceptAll>>,
             PartitionSequenceSplitMoveSpec<AcceptSpec<detail::AcceptAll>>,
             PartitionSequenceDissolveMoveSpec<AcceptSpec<detail::AcceptAll>>>;

/**
 * @brief 標準ミックスを指定した合計重みで記述する。
 * @param weight 標準配分にこの値を乗じた重みが各操作へ渡る。
 */
inline StandardPartitionSequenceMoveSpec StandardPartitionSequenceMoves(const double weight = 1.0) {
    return Moves(OrderedRelocateMove(weight * kPartitionSequenceStandardRelocateWeight),
                 OrderedSwapMove(weight * kPartitionSequenceStandardSwapWeight),
                 OrderedTwoOptMove(weight * kPartitionSequenceStandardTwoOptWeight),
                 OrderedOrOptMove(weight * kPartitionSequenceStandardOrOptWeight),
                 PartitionSequenceInsertMove(weight * kPartitionSequenceStandardInsertWeight),
                 PartitionSequenceSwapMove(weight * kPartitionSequenceStandardExchangeWeight),
                 PartitionSequenceMergeMove(weight * kPartitionSequenceStandardMergeWeight),
                 PartitionSequenceSplitMove(weight * kPartitionSequenceStandardSplitWeight),
                 PartitionSequenceDissolveMove(weight * kPartitionSequenceStandardDissolveWeight));
}

namespace detail {

template <nacre::util::StrongIdType T>
struct PartitionSequenceMemberEntry {
    OrderedMoveContext<T> ctx;
};

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class TStorage>
struct PartitionSequenceArrayContext {
    using key_type = Key;
    using container_type = PartitionSequence<T, TStorage>;

    nacre::util::IdVector<Key, Var<PartitionSequence<T, TStorage>>> vars;
    std::shared_ptr<const nacre::util::IdVector<Key, PartitionSequenceMemberEntry<T>>> entries;
    nacre::util::IdVector<Key, bool> is_movable;
    WorkHandle<OrderRepairScratch<T>> scratch;
    std::shared_ptr<const OrderRelationsState<T>> relations;
    ResolvedPartitionRules<Key, T> resolved;
};

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T>
struct PartitionSequenceDriveContext {
    std::shared_ptr<const nacre::util::IdVector<Key, PartitionSequenceMemberEntry<T>>> entries;
    std::shared_ptr<const OrderRelationsState<T>> relations;
    ResolvedPartitionRules<Key, T> resolved;
    std::size_t attempts = 1;

    std::size_t PrefixOf(const Key key) const noexcept { return (*entries)[key].ctx.fixed_prefix_len; }

    bool IsMovable(const Key key) const noexcept {
        return resolved.movable_keys == nullptr || resolved.movable_keys->contains(key);
    }

    const Set<Key>* CandidatesOf(const T elem) const noexcept {
        return resolved.candidate_blocks_of == nullptr ? nullptr
                                                       : CandidateBlocksOf(*resolved.candidate_blocks_of, elem);
    }

    bool Accepts(const T elem, const Key key) const noexcept {
        const Set<Key>* const candidates = CandidatesOf(elem);
        return candidates == nullptr || candidates->contains(key);
    }
};

template <bool kRestricted, class Accept, nacre::util::StrongIdType Key, nacre::util::StrongIdType T,
          class TStorage>
PartitionSequenceDriveContext<Key, T> MakeDriveContext(const PartitionSequenceArrayContext<Key, T, TStorage>& array,
                                                       const bool redraws = false) {
    return {array.entries, array.relations, array.resolved, AttemptsFor<Accept>(kRestricted || redraws)};
}

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class BoundOf, class TStorage>
std::optional<Var<Set<Key>>> PartitionSequencePopulation(Model& model,
                                                         const PartitionSequenceArrayContext<Key, T, TStorage>& array,
                                                         const BoundOf& bound_of, const bool above) {
    return DrawableMemberKeys(
        model, array,
        [&bound_of](const PartitionSequenceMemberEntry<T>& entry) { return bound_of(entry.ctx.fixed_prefix_len); },
        above);
}

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class TStorage>
std::optional<Var<Set<Key>>> SourceMembers(Model& model, const PartitionSequenceArrayContext<Key, T, TStorage>& array) {
    return PartitionSequencePopulation(
        model, array, [](const std::size_t prefix) -> std::optional<std::size_t> { return prefix; }, true);
}

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class TStorage>
std::optional<Var<Set<Key>>> NonEmptyMembers(Model& model,
                                             const PartitionSequenceArrayContext<Key, T, TStorage>& array) {
    return PartitionSequencePopulation(
        model, array, [](std::size_t) -> std::optional<std::size_t> { return std::size_t{0}; }, true);
}

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class TStorage>
std::optional<Var<Set<Key>>> SplittableMembers(Model& model,
                                               const PartitionSequenceArrayContext<Key, T, TStorage>& array) {
    return PartitionSequencePopulation(
        model, array,
        [](const std::size_t prefix) -> std::optional<std::size_t> { return std::max<std::size_t>(prefix, 1); }, true);
}

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class TStorage>
std::optional<Var<Set<Key>>> EmptyMembers(Model& model, const PartitionSequenceArrayContext<Key, T, TStorage>& array) {
    return PartitionSequencePopulation(
        model, array,
        [](const std::size_t prefix) -> std::optional<std::size_t> {
            if (prefix > 0) return std::nullopt;
            return std::size_t{1};
        },
        false);
}

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class TStorage>
std::optional<Var<Set<Key>>> VacantMembers(Model& model, const PartitionSequenceArrayContext<Key, T, TStorage>& array) {
    return PartitionSequencePopulation(
        model, array, [](const std::size_t prefix) -> std::optional<std::size_t> { return prefix + 1; }, false);
}

template <bool kRestricted, class Accept, class Key, class T, class PeekRefs, class SeqRefs, class Pred>
bool DrivePartitionSequenceInsert(VarAccessor& var_accessor, nacre::util::RandomEngine& rng,
                                  const PeekRefs& peek_refs, const Set<Key>& source_keys,
                                  const Set<Key>& non_empty_keys, const SeqRefs& seq_refs, OrderedRepairScratch<T>& sc,
                                  const PartitionSequenceDriveContext<Key, T>& drive, const double empty_target_prob,
                                  const Pred& pred) {
    if (source_keys.empty()) return false;

    Key key_a{};
    Key key_b{};
    T elem{};
    std::size_t index = 0;
    bool found = false;
    for (std::size_t attempt = 0; attempt < drive.attempts; ++attempt) {
        key_a = source_keys[rng.DrawInt<std::size_t>(0, source_keys.size() - 1)];
        const auto& from = var_accessor.GetValue(seq_refs[key_a]);
        elem = from[rng.DrawInt<std::size_t>(drive.PrefixOf(key_a), from.size() - 1)];

        const Set<Key>* const candidates = kRestricted ? drive.CandidatesOf(elem) : nullptr;
        const std::optional<Key> drawn = DrawCandidateBlockExcept(rng, candidates, drive.resolved.movable_keys.get(),
                                                                  drive.resolved.movable_key_count, key_a);
        if (!drawn.has_value()) continue;
        key_b = *drawn;

        if (empty_target_prob < 1.0 && !non_empty_keys.contains(key_b) && rng.DrawReal(0.0, 1.0) >= empty_target_prob) {
            const std::optional<Key> redrawn = DrawCandidateBlockAmong(rng, non_empty_keys, candidates, key_a);
            if (!redrawn.has_value()) {
                if constexpr (!kRestricted) return false;
                continue;
            }
            key_b = *redrawn;
        }

        const auto& to = var_accessor.GetValue(seq_refs[key_b]);
        const auto [lo, hi] = FeasiblePositionRange(to, *drive.relations, sc, elem, drive.PrefixOf(key_b));
        index = rng.DrawInt<std::size_t>(lo, hi);

        if constexpr (!IsAcceptAllV<Accept>) {
            if (!pred(var_accessor, rng, peek_refs, elem, key_a, key_b, index)) continue;
        }
        found = true;
        break;
    }
    if (!found) return false;

    TransferElement(var_accessor, seq_refs[key_a], seq_refs[key_b], elem, index);
    return true;
}

template <class Key, class T, class SeqRefs, class RouteOfRefs>
std::optional<Key> NearestInsertPartnerRoute(const VarAccessor& var_accessor, const SeqRefs& seq_refs,
                                             const RouteOfRefs& route_of_refs,
                                             const PartitionSequenceDriveContext<Key, T>& drive,
                                             const Set<Key>* const candidates, const Key key_a, const T partner) {
    const Key key_b = var_accessor.GetValue(route_of_refs[partner]);
    if (key_b == key_a || !drive.IsMovable(key_b)) return std::nullopt;
    if (candidates != nullptr && !candidates->contains(key_b)) return std::nullopt;
    const std::size_t pos = var_accessor.GetValue(seq_refs[key_b]).GetPosition(partner);
    if (pos + 1 < drive.PrefixOf(key_b)) return std::nullopt;
    return key_b;
}

template <bool kRestricted, class Accept, class Key, class T, class PeekRefs, class SeqRefs, class RouteOfRefs,
          class Pred>
bool DrivePartitionSequenceNearestInsert(VarAccessor& var_accessor, nacre::util::RandomEngine& rng,
                                         const PeekRefs& peek_refs, const Set<Key>& source_keys,
                                         const RouteOfRefs& route_of_refs, const SeqRefs& seq_refs,
                                         OrderedRepairScratch<T>& sc,
                                         const PartitionSequenceDriveContext<Key, T>& drive,
                                         const NearestNeighborTable<T>& neighbors, const Pred& pred) {
    if (source_keys.empty()) return false;

    Key key_a{};
    Key key_b{};
    T elem{};
    std::size_t index = 0;
    bool found = false;
    for (std::size_t attempt = 0; attempt < drive.attempts; ++attempt) {
        key_a = source_keys[rng.DrawInt<std::size_t>(0, source_keys.size() - 1)];
        const auto& from = var_accessor.GetValue(seq_refs[key_a]);
        elem = from[rng.DrawInt<std::size_t>(drive.PrefixOf(key_a), from.size() - 1)];
        const Set<Key>* const candidates = kRestricted ? drive.CandidatesOf(elem) : nullptr;

        const std::vector<T>& row = neighbors[elem];
        T partner = row[rng.DrawInt<std::size_t>(0, row.size() - 1)];
        std::optional<Key> route =
            NearestInsertPartnerRoute(var_accessor, seq_refs, route_of_refs, drive, candidates, key_a, partner);
        if (!route.has_value()) {
            std::size_t usable = 0;
            for (const T other : row) {
                if (NearestInsertPartnerRoute(var_accessor, seq_refs, route_of_refs, drive, candidates, key_a, other)) {
                    ++usable;
                }
            }
            if (usable == 0) continue;
            std::size_t rank = rng.DrawInt<std::size_t>(0, usable - 1);
            for (const T other : row) {
                route =
                    NearestInsertPartnerRoute(var_accessor, seq_refs, route_of_refs, drive, candidates, key_a, other);
                if (route.has_value() && rank-- == 0) {
                    partner = other;
                    break;
                }
            }
        }
        key_b = *route;

        const auto& to = var_accessor.GetValue(seq_refs[key_b]);
        const std::size_t partner_pos = to.GetPosition(partner);
        const auto [lo, hi] = FeasiblePositionRange(to, *drive.relations, sc, elem, drive.PrefixOf(key_b));
        const bool before = partner_pos >= lo && partner_pos <= hi;
        const bool after = partner_pos + 1 >= lo && partner_pos + 1 <= hi;
        if (!before && !after) continue;
        const bool pick_after = after && (!before || rng.DrawInt<int>(0, 1) == 1);
        index = pick_after ? partner_pos + 1 : partner_pos;

        if constexpr (!IsAcceptAllV<Accept>) {
            if (!pred(var_accessor, rng, peek_refs, elem, key_a, key_b, index)) continue;
        }
        found = true;
        break;
    }
    if (!found) return false;

    TransferElement(var_accessor, seq_refs[key_a], seq_refs[key_b], elem, index);
    return true;
}

template <bool kRestricted, class Key, class T, class TStorage>
std::size_t CountTransferable(const PartitionSequence<T, TStorage>& from, const std::size_t prefix, const Key to,
                              const PartitionSequenceDriveContext<Key, T>& drive) {
    if constexpr (!kRestricted) return from.size() - prefix;
    std::size_t count = 0;
    for (std::size_t pos = prefix; pos < from.size(); ++pos) {
        if (drive.Accepts(from[pos], to)) ++count;
    }
    return count;
}

template <bool kRestricted, class Key, class T, class TStorage>
std::size_t NthTransferable(const PartitionSequence<T, TStorage>& from, const std::size_t prefix, const Key to,
                            const PartitionSequenceDriveContext<Key, T>& drive,
                            std::size_t index) noexcept(!nacre::kIsDebug) {
    if constexpr (!kRestricted) return prefix + index;
    for (std::size_t pos = prefix; pos < from.size(); ++pos) {
        if (!drive.Accepts(from[pos], to)) continue;
        if (index == 0) return pos;
        --index;
    }
    if constexpr (nacre::kIsDebug) {
        throw nacre::util::Exception("置ける要素の順位が選出可能数を超えています。");
    }
    return prefix;
}

template <bool kRestricted, class Accept, class Key, class T, class PeekRefs, class SeqRefs, class Pred>
bool DrivePartitionSequenceSwap(VarAccessor& var_accessor, nacre::util::RandomEngine& rng,
                                const PeekRefs& peek_refs, const Set<Key>& source_keys, const SeqRefs& seq_refs,
                                OrderedRepairScratch<T>& sc, const PartitionSequenceDriveContext<Key, T>& drive,
                                const Pred& pred) {
    if (source_keys.size() < 2) return false;

    for (std::size_t attempt = 0; attempt < drive.attempts; ++attempt) {
        const auto [i, j] = rng.DrawTwoDistinctInts<std::size_t>(0, source_keys.size() - 1);
        const Key key_a = source_keys[i];
        const Key key_b = source_keys[j];
        const auto& seq_a = var_accessor.GetValue(seq_refs[key_a]);
        const auto& seq_b = var_accessor.GetValue(seq_refs[key_b]);
        const std::size_t prefix_a = drive.PrefixOf(key_a);
        const std::size_t prefix_b = drive.PrefixOf(key_b);

        const std::size_t count_a = CountTransferable<kRestricted>(seq_a, prefix_a, key_b, drive);
        if (count_a == 0) continue;
        const std::size_t count_b = CountTransferable<kRestricted>(seq_b, prefix_b, key_a, drive);
        if (count_b == 0) continue;
        const std::size_t pos_a =
            NthTransferable<kRestricted>(seq_a, prefix_a, key_b, drive, rng.DrawInt<std::size_t>(0, count_a - 1));
        const std::size_t pos_b =
            NthTransferable<kRestricted>(seq_b, prefix_b, key_a, drive, rng.DrawInt<std::size_t>(0, count_b - 1));
        const T elem_a = seq_a[pos_a];
        const T elem_b = seq_b[pos_b];
        const std::size_t index_b = SwapPlacement(rng, seq_a, *drive.relations, sc, elem_b, prefix_a, pos_a, elem_a);
        const std::size_t index_a = SwapPlacement(rng, seq_b, *drive.relations, sc, elem_a, prefix_b, pos_b, elem_b);
        if constexpr (!IsAcceptAllV<Accept>) {
            if (!pred(var_accessor, rng, peek_refs, elem_a, key_a, elem_b, key_b, index_a, index_b)) continue;
        }

        SwapElements(var_accessor, seq_refs[key_a], elem_a, index_a, seq_refs[key_b], elem_b, index_b);
        return true;
    }
    return false;
}

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class TStorage>
void TransferAcceptedRuns(VarAccessor& var_accessor, const VarWriteRef<PartitionSequence<T, TStorage>>& from_ref,
                          const std::size_t begin, std::size_t end,
                          const VarWriteRef<PartitionSequence<T, TStorage>>& to_ref, std::size_t index,
                          const PartitionSequenceDriveContext<Key, T>& drive, const Key to) {
    const PartitionSequence<T, TStorage>& from = var_accessor.GetValue(from_ref);
    for (std::size_t i = begin; i < end;) {
        if (!drive.Accepts(from[i], to)) {
            ++i;
            continue;
        }
        std::size_t length = 1;
        while (i + length < end && drive.Accepts(from[i + length], to)) ++length;
        TransferSegment(var_accessor, from_ref, i, length, to_ref, index);
        index += length;
        end -= length;
    }
}

template <class Key, class T, class SeqRefs>
void TransferToFeasiblePositions(VarAccessor& var_accessor, nacre::util::RandomEngine& rng, const SeqRefs& seq_refs,
                                 const Key from, const std::span<const std::pair<T, Key>> moves,
                                 const std::type_identity_t<std::optional<Key>> skipped, OrderedRepairScratch<T>& sc,
                                 const PartitionSequenceDriveContext<Key, T>& drive) {
    for (const auto& [elem, dest] : moves) {
        if (dest == skipped) continue;
        const auto& to = var_accessor.GetValue(seq_refs[dest]);
        const auto [lo, hi] = FeasiblePositionRange(to, *drive.relations, sc, elem, drive.PrefixOf(dest));
        TransferElement(var_accessor, seq_refs[from], seq_refs[dest], elem, rng.DrawInt<std::size_t>(lo, hi));
    }
}

template <bool kRestricted, class Accept, class Key, class T, class PeekRefs, class SeqRefs, class Pred>
bool DrivePartitionSequenceMerge(VarAccessor& var_accessor, nacre::util::RandomEngine& rng,
                                 const PeekRefs& peek_refs, const Set<Key>& source_keys, const Set<Key>& non_empty_keys,
                                 const SeqRefs& seq_refs, OrderedRepairScratch<T>& sc,
                                 [[maybe_unused]] PartitionTransferScratch<T, Key>* const transfer,
                                 const PartitionSequenceDriveContext<Key, T>& drive, const Pred& pred) {
    if (source_keys.empty()) return false;

    Key key_a{};
    Key key_b{};
    std::size_t index = 0;
    bool found = false;
    for (std::size_t attempt = 0; attempt < drive.attempts; ++attempt) {
        key_a = source_keys[rng.DrawInt<std::size_t>(0, source_keys.size() - 1)];
        const auto& from = var_accessor.GetValue(seq_refs[key_a]);
        const std::ranges::subrange movable(from.IteratorAt(drive.PrefixOf(key_a)), from.end());

        const Set<Key>* pivot = nullptr;
        if constexpr (kRestricted) pivot = SmallestCandidateBlocks(movable, *drive.resolved.candidate_blocks_of);
        const std::optional<Key> drawn = DrawNonEmptyFirstBlockExcept(
            rng, non_empty_keys, pivot, drive.resolved.movable_keys.get(), drive.resolved.movable_key_count, key_a);
        if (!drawn.has_value()) continue;
        key_b = *drawn;
        if constexpr (kRestricted) {
            transfer->moves.clear();
            PlanBlockDestinations(rng, movable, drive.resolved.candidate_blocks_of.get(), non_empty_keys,
                                  drive.resolved.movable_keys.get(), drive.resolved.movable_key_count, key_a, key_b,
                                  transfer->moves);
            if (transfer->moves.empty()) continue;
        } else if constexpr (!IsAcceptAllV<Accept>) {
            transfer->moves.clear();
            for (const T elem : movable) transfer->moves.emplace_back(elem, key_b);
        }

        const auto& to = var_accessor.GetValue(seq_refs[key_b]);
        std::size_t lo = drive.PrefixOf(key_b);
        std::size_t hi = to.size();
        if (drive.relations->is_dependency) {
            for (const T elem : movable) {
                if (lo > hi) break;
                if (kRestricted && !drive.Accepts(elem, key_b)) continue;
                const auto [elem_lo, elem_hi] = FeasiblePositionRange(to, *drive.relations, sc, elem, lo);
                lo = std::max(lo, elem_lo);
                hi = std::min(hi, elem_hi);
            }
            if (lo > hi) continue;
        }
        index = rng.DrawInt<std::size_t>(lo, hi);

        if constexpr (!IsAcceptAllV<Accept>) {
            if (!pred(var_accessor, rng, peek_refs, std::span<const std::pair<T, Key>>(transfer->moves), key_a)) {
                continue;
            }
        }
        found = true;
        break;
    }
    if (!found) return false;

    const std::size_t prefix_a = drive.PrefixOf(key_a);
    if constexpr (kRestricted) {
        const std::size_t size_a = var_accessor.GetValue(seq_refs[key_a]).size();
        TransferAcceptedRuns(var_accessor, seq_refs[key_a], prefix_a, size_a, seq_refs[key_b], index, drive, key_b);
        TransferToFeasiblePositions(var_accessor, rng, seq_refs, key_a,
                                    std::span<const std::pair<T, Key>>(transfer->moves), key_b, sc, drive);
    } else {
        const std::size_t length = var_accessor.GetValue(seq_refs[key_a]).size() - prefix_a;
        TransferSegment(var_accessor, seq_refs[key_a], prefix_a, length, seq_refs[key_b], index);
    }
    return true;
}

template <class S>
inline constexpr bool kContiguousOrderedV =
    std::contiguous_iterator<std::remove_cvref_t<decltype(std::declval<const S&>().IteratorAt(0))>>;

template <bool kRestricted, class Accept, class Key, class T, class PeekRefs, class SeqRefs, class Pred>
bool DrivePartitionSequenceSplit(VarAccessor& var_accessor, nacre::util::RandomEngine& rng,
                                 const PeekRefs& peek_refs, const Set<Key>& splittable_keys, const Set<Key>& empty_keys,
                                 const SeqRefs& seq_refs, [[maybe_unused]] std::vector<T>* const moved,
                                 const PartitionSequenceDriveContext<Key, T>& drive, const Pred& pred) {
    if (splittable_keys.empty() || empty_keys.empty()) return false;

    Key key_a{};
    Key key_b{};
    std::size_t start = 0;
    std::size_t length = 0;
    bool found = false;
    for (std::size_t attempt = 0; attempt < drive.attempts; ++attempt) {
        key_a = splittable_keys[rng.DrawInt<std::size_t>(0, splittable_keys.size() - 1)];
        const auto& from = var_accessor.GetValue(seq_refs[key_a]);
        if constexpr (kRestricted) {
            start = rng.DrawInt<std::size_t>(drive.PrefixOf(key_a), from.size() - 1);
            const std::optional<Key> drawn =
                DrawCandidateBlockAmong(rng, empty_keys, drive.CandidatesOf(from[start]), std::nullopt);
            if (!drawn.has_value()) continue;
            key_b = *drawn;
        } else {
            key_b = empty_keys[rng.DrawInt<std::size_t>(0, empty_keys.size() - 1)];
            start = rng.DrawInt<std::size_t>(drive.PrefixOf(key_a), from.size() - 1);
        }
        length = rng.DrawInt<std::size_t>(1, std::min(from.size() - start, from.size() - 1));

        if constexpr (!IsAcceptAllV<Accept>) {
            const auto first = from.IteratorAt(start);
            if constexpr (!kRestricted && kContiguousOrderedV<std::remove_cvref_t<decltype(from)>>) {
                if (!pred(var_accessor, rng, peek_refs, std::span<const T>(std::to_address(first), length), key_a,
                          key_b)) {
                    continue;
                }
            } else {
                moved->clear();
                for (const T elem : std::views::counted(first, static_cast<std::ptrdiff_t>(length))) {
                    if (!kRestricted || drive.Accepts(elem, key_b)) moved->push_back(elem);
                }
                if (!pred(var_accessor, rng, peek_refs, std::span<const T>(*moved), key_a, key_b)) continue;
            }
        }
        found = true;
        break;
    }
    if (!found) return false;

    if constexpr (kRestricted) {
        TransferAcceptedRuns(var_accessor, seq_refs[key_a], start, start + length, seq_refs[key_b], 0, drive, key_b);
    } else {
        TransferSegment(var_accessor, seq_refs[key_a], start, length, seq_refs[key_b], 0);
    }
    return true;
}

template <nacre::util::StrongIdType T, nacre::util::StrongIdType Key>
struct PartitionRekeyScratch {
    std::vector<std::pair<T, Key>> moves;
    std::vector<std::size_t> kept;
};

template <nacre::util::StrongIdType T, class TStorage>
struct RetainedSequenceView {
    const PartitionSequence<T, TStorage>* seq = nullptr;
    std::size_t prefix_len = 0;
    std::span<const std::size_t> kept;

    std::size_t size() const noexcept { return prefix_len + kept.size(); }

    bool contains(const T elem) const {
        if (!seq->contains(elem)) return false;
        const std::size_t pos = seq->GetPosition(elem);
        return pos < prefix_len || std::binary_search(kept.begin(), kept.end(), pos);
    }

    std::size_t GetPosition(const T elem) const {
        const std::size_t pos = seq->GetPosition(elem);
        if (pos < prefix_len) return pos;
        return prefix_len + static_cast<std::size_t>(std::lower_bound(kept.begin(), kept.end(), pos) - kept.begin());
    }
};

template <class Key, class T, class TStorage>
std::optional<std::size_t> DrawRekeyPlacement(nacre::util::RandomEngine& rng,
                                              const PartitionSequence<T, TStorage>& seq, const Key key,
                                              const std::span<const std::pair<T, Key>> outgoing,
                                              const std::span<const std::pair<T, Key>> incoming,
                                              std::vector<std::size_t>& kept, OrderedRepairScratch<T>& sc,
                                              const PartitionSequenceDriveContext<Key, T>& drive) {
    const std::size_t prefix_len = drive.PrefixOf(key);
    kept.clear();
    std::size_t next = 0;
    for (std::size_t pos = prefix_len; pos < seq.size(); ++pos) {
        if (next < outgoing.size() && outgoing[next].first == seq[pos]) {
            ++next;
        } else {
            kept.push_back(pos);
        }
    }
    if (kept.empty()) return prefix_len;

    std::size_t lo = prefix_len;
    std::size_t hi = prefix_len + kept.size();
    if (drive.relations->is_dependency) {
        const RetainedSequenceView<T, TStorage> view{&seq, prefix_len, kept};
        for (const auto& [elem, dest] : incoming) {
            if (dest != key) continue;
            const auto [elem_lo, elem_hi] = FeasiblePositionRange(view, *drive.relations, sc, elem, prefix_len);
            lo = std::max(lo, elem_lo);
            hi = std::min(hi, elem_hi);
            if (lo > hi) return std::nullopt;
        }
    }
    return rng.DrawInt<std::size_t>(lo, hi);
}

template <bool kRestricted, class Accept, class Key, class T, class PeekRefs, class SeqRefs, class Pred>
bool DrivePartitionSequenceRekey(VarAccessor& var_accessor, nacre::util::RandomEngine& rng,
                                 const PeekRefs& peek_refs, const Set<Key>& source_keys, const Set<Key>& vacant_keys,
                                 [[maybe_unused]] const Set<Key>* const non_empty_keys, const SeqRefs& seq_refs,
                                 OrderedRepairScratch<T>& sc,
                                 [[maybe_unused]] PartitionRekeyScratch<T, Key>* const rekey,
                                 const PartitionSequenceDriveContext<Key, T>& drive,
                                 const double empty_target_draw_prob, const Pred& pred) {
    if (source_keys.empty()) return false;

    Key key_a{};
    Key key_b{};
    [[maybe_unused]] std::size_t split = 0;
    [[maybe_unused]] std::size_t index_a = 0;
    [[maybe_unused]] std::size_t index_b = 0;
    bool found = false;
    for (std::size_t attempt = 0; attempt < drive.attempts; ++attempt) {
        key_a = source_keys[rng.DrawInt<std::size_t>(0, source_keys.size() - 1)];
        const auto& seq_a = var_accessor.GetValue(seq_refs[key_a]);
        const std::ranges::subrange movable_a(seq_a.IteratorAt(drive.PrefixOf(key_a)), seq_a.end());

        const Set<Key>* pivot = nullptr;
        if constexpr (kRestricted) pivot = SmallestCandidateBlocks(movable_a, *drive.resolved.candidate_blocks_of);
        const std::optional<Key> drawn =
            DrawRekeyTarget(rng, source_keys, vacant_keys, pivot, key_a, empty_target_draw_prob);
        if (!drawn.has_value()) continue;
        key_b = *drawn;

        if constexpr (kRestricted || !IsAcceptAllV<Accept>) {
            const auto& seq_b = var_accessor.GetValue(seq_refs[key_b]);
            const std::ranges::subrange movable_b(seq_b.IteratorAt(drive.PrefixOf(key_b)), seq_b.end());
            const Set<Key>& escape_keys = kRestricted ? *non_empty_keys : source_keys;
            std::vector<std::pair<T, Key>>& moves = rekey->moves;
            moves.clear();
            PlanBlockDestinations(rng, movable_a, drive.resolved.candidate_blocks_of.get(), escape_keys,
                                  drive.resolved.movable_keys.get(), drive.resolved.movable_key_count, key_a, key_b,
                                  moves);
            split = moves.size();
            PlanBlockDestinations(rng, movable_b, drive.resolved.candidate_blocks_of.get(), escape_keys,
                                  drive.resolved.movable_keys.get(), drive.resolved.movable_key_count, key_b, key_a,
                                  moves);
            if (moves.empty()) continue;
            if constexpr (kRestricted) {
                const std::span<const std::pair<T, Key>> moves_a(moves.data(), split);
                const std::span<const std::pair<T, Key>> moves_b(moves.data() + split, moves.size() - split);
                const std::optional<std::size_t> placed_a =
                    DrawRekeyPlacement(rng, seq_a, key_a, moves_a, moves_b, rekey->kept, sc, drive);
                if (!placed_a.has_value()) continue;
                const std::optional<std::size_t> placed_b =
                    DrawRekeyPlacement(rng, seq_b, key_b, moves_b, moves_a, rekey->kept, sc, drive);
                if (!placed_b.has_value()) continue;
                index_a = *placed_a;
                index_b = *placed_b;
            }
        }

        if constexpr (!IsAcceptAllV<Accept>) {
            if (!pred(var_accessor, rng, peek_refs, std::span<const std::pair<T, Key>>(rekey->moves), key_a, key_b)) {
                continue;
            }
        }
        found = true;
        break;
    }
    if (!found) return false;

    const std::size_t prefix_a = drive.PrefixOf(key_a);
    const std::size_t prefix_b = drive.PrefixOf(key_b);
    if constexpr (kRestricted) {
        const std::span<const std::pair<T, Key>> moves(rekey->moves);
        TransferToFeasiblePositions(var_accessor, rng, seq_refs, key_a, moves.first(split), key_b, sc, drive);
        TransferToFeasiblePositions(var_accessor, rng, seq_refs, key_b, moves.subspan(split), key_a, sc, drive);
        const std::size_t size_b = var_accessor.GetValue(seq_refs[key_b]).size();
        TransferAcceptedRuns(var_accessor, seq_refs[key_a], prefix_a, var_accessor.GetValue(seq_refs[key_a]).size(),
                             seq_refs[key_b], size_b, drive, key_b);
        const std::size_t chunk_len = var_accessor.GetValue(seq_refs[key_b]).size() - size_b;
        TransferAcceptedRuns(var_accessor, seq_refs[key_b], prefix_b, size_b, seq_refs[key_a], index_a, drive, key_a);
        const std::size_t chunk_start = var_accessor.GetValue(seq_refs[key_b]).size() - chunk_len;
        if (chunk_len > 0 && chunk_start != index_b) {
            var_accessor.MutateValue(seq_refs[key_b]).MoveRange(chunk_start, chunk_len, index_b);
        }
    } else {
        const std::size_t length_a = var_accessor.GetValue(seq_refs[key_a]).size() - prefix_a;
        const std::size_t size_b = var_accessor.GetValue(seq_refs[key_b]).size();
        TransferSegment(var_accessor, seq_refs[key_a], prefix_a, length_a, seq_refs[key_b], size_b);
        if (size_b > prefix_b) {
            TransferSegment(var_accessor, seq_refs[key_b], prefix_b, size_b - prefix_b, seq_refs[key_a], prefix_a);
        }
    }
    return true;
}

template <bool kRestricted, class Accept, class Key, class T, class PeekRefs, class SeqRefs, class Pred>
bool DrivePartitionSequenceDissolve(VarAccessor& var_accessor, nacre::util::RandomEngine& rng,
                                    const PeekRefs& peek_refs, const Set<Key>& source_keys,
                                    const Set<Key>& non_empty_keys, const SeqRefs& seq_refs,
                                    OrderedRepairScratch<T>& sc, PartitionTransferScratch<T, Key>& transfer,
                                    const PartitionSequenceDriveContext<Key, T>& drive, const Pred& pred) {
    if (source_keys.empty() || non_empty_keys.size() < 2) return false;

    Key key_a{};
    bool found = false;
    for (std::size_t attempt = 0; attempt < drive.attempts; ++attempt) {
        key_a = source_keys[rng.DrawInt<std::size_t>(0, source_keys.size() - 1)];
        const auto& from = var_accessor.GetValue(seq_refs[key_a]);
        transfer.moves.clear();
        PlanBlockDestinations(rng, std::ranges::subrange(from.IteratorAt(drive.PrefixOf(key_a)), from.end()),
                              drive.resolved.candidate_blocks_of.get(), non_empty_keys,
                              drive.resolved.movable_keys.get(), drive.resolved.movable_key_count, key_a, std::nullopt,
                              transfer.moves);
        if (transfer.moves.empty()) continue;

        if constexpr (!IsAcceptAllV<Accept>) {
            if (!pred(var_accessor, rng, peek_refs, std::span<const std::pair<T, Key>>(transfer.moves), key_a)) {
                continue;
            }
        }
        found = true;
        break;
    }
    if (!found) return false;

    TransferToFeasiblePositions(var_accessor, rng, seq_refs, key_a, std::span<const std::pair<T, Key>>(transfer.moves),
                                std::nullopt, sc, drive);
    return true;
}

template <class Key, class T, class SeqRefs>
void AuditPartitionSequenceOnDrive([[maybe_unused]] const VarAccessor& var_accessor,
                                   [[maybe_unused]] const SeqRefs& seq_refs,
                                   [[maybe_unused]] const PartitionSequenceDriveContext<Key, T>& drive,
                                   [[maybe_unused]] const char* node_name) {
    if constexpr (nacre::kIsDebug) {
        for (const auto key : seq_refs.GetKeys()) {
            AuditFeasibleOnDrive(var_accessor.GetValue(seq_refs[key]), (*drive.entries)[key].ctx, node_name);
        }
    }
}

template <bool kRestricted, nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class Accept,
          class TStorage>
void AddPartitionSequenceInsertMoveNode(Model& model, const PartitionSequenceArrayContext<Key, T, TStorage>& array,
                                        const Var<Set<Key>>& source_var, const double weight,
                                        const double empty_target_prob, Accept accept) {
    const std::optional<Var<Set<Key>>> non_empty_var = NonEmptyMembers(model, array);
    model.AddMove(
        detail::LibraryLabel("partition_sequence_insert_move"), weight, Track(),
        ConcatPeek(Peek(source_var, *non_empty_var), accept.peek), Out(array.vars), Work(array.scratch),

        [drive = MakeDriveContext<kRestricted, Accept>(array), empty_target_prob, pred = std::move(accept.pred)](
            VarAccessor& var_accessor, nacre::util::RandomEngine& rng, const auto& input_var_refs,
            const auto& output_var_refs, const auto& work_refs) -> bool {
            const auto& [seq_refs] = output_var_refs;
            AuditPartitionSequenceOnDrive(var_accessor, seq_refs, drive, "partition_sequence_insert_move");
            return DrivePartitionSequenceInsert<kRestricted, Accept>(
                var_accessor, rng, DropFront<2>(input_var_refs), var_accessor.GetValue(std::get<0>(input_var_refs)),
                var_accessor.GetValue(std::get<1>(input_var_refs)), seq_refs,
                detail::OrderRepairScratchAccess::Get(var_accessor.MutateValue(std::get<0>(work_refs))), drive,
                empty_target_prob, pred);
        });
}

template <bool kRestricted, nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class Accept,
          class TStorage>
void AddPartitionSequenceNearestInsertMoveNode(Model& model,
                                               const PartitionSequenceArrayContext<Key, T, TStorage>& array,
                                               const Var<Set<Key>>& source_var, const double weight,
                                               std::shared_ptr<const NearestNeighborTable<T>> table, Accept accept) {
    const VarArray<T, Key> route_of = ReverseMap(
        model, detail::IssueArrayWithoutGroup(model, array.vars, detail::ArrayKeySpace::LeaveOuterUndeclared));
    model.AddMove(detail::LibraryLabel("partition_sequence_nearest_neighbor_insert_move"), weight, Track(),
                  ConcatPeek(Peek(source_var, route_of), accept.peek), Out(array.vars), Work(array.scratch),

                  [drive = MakeDriveContext<kRestricted, Accept>(array, true), table = std::move(table),
                   pred = std::move(accept.pred)](VarAccessor& var_accessor, nacre::util::RandomEngine& rng,
                                                  const auto& input_var_refs, const auto& output_var_refs,
                                                  const auto& work_refs) -> bool {
                      const auto& [seq_refs] = output_var_refs;
                      AuditPartitionSequenceOnDrive(var_accessor, seq_refs, drive,
                                                    "partition_sequence_nearest_neighbor_insert_move");
                      return DrivePartitionSequenceNearestInsert<kRestricted, Accept>(
                          var_accessor, rng, DropFront<2>(input_var_refs),
                          var_accessor.GetValue(std::get<0>(input_var_refs)), std::get<1>(input_var_refs), seq_refs,
                          detail::OrderRepairScratchAccess::Get(var_accessor.MutateValue(std::get<0>(work_refs))),
                          drive, *table, pred);
                  });
}

template <bool kRestricted, nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class Accept,
          class TStorage>
void AddPartitionSequenceSwapMoveNode(Model& model, const PartitionSequenceArrayContext<Key, T, TStorage>& array,
                                      const Var<Set<Key>>& source_var, const double weight, Accept accept) {
    model.AddMove(detail::LibraryLabel("partition_sequence_swap_move"), weight, Track(),
                  ConcatPeek(Peek(source_var), accept.peek), Out(array.vars), Work(array.scratch),

                  [drive = MakeDriveContext<kRestricted, Accept>(array), pred = std::move(accept.pred)](
                      VarAccessor& var_accessor, nacre::util::RandomEngine& rng, const auto& input_var_refs,
                      const auto& output_var_refs, const auto& work_refs) -> bool {
                      const auto& [seq_refs] = output_var_refs;
                      AuditPartitionSequenceOnDrive(var_accessor, seq_refs, drive, "partition_sequence_swap_move");
                      return DrivePartitionSequenceSwap<kRestricted, Accept>(
                          var_accessor, rng, DropFront<1>(input_var_refs),
                          var_accessor.GetValue(std::get<0>(input_var_refs)), seq_refs,
                          detail::OrderRepairScratchAccess::Get(var_accessor.MutateValue(std::get<0>(work_refs))),
                          drive, pred);
                  });
}

template <bool kRestricted, nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class Accept,
          class TStorage>
void AddPartitionSequenceMergeMoveNode(Model& model, const PartitionSequenceArrayContext<Key, T, TStorage>& array,
                                       const Var<Set<Key>>& source_var, const double weight, Accept accept) {
    constexpr bool kUsesTransfer = kRestricted || !IsAcceptAllV<Accept>;
    const auto work = [&] {
        if constexpr (kUsesTransfer) {
            return Work(array.scratch, model.AddWork<PartitionTransferScratch<T, Key>>());
        } else {
            return Work(array.scratch);
        }
    }();

    const std::optional<Var<Set<Key>>> non_empty_var = NonEmptyMembers(model, array);
    model.AddMove(detail::LibraryLabel("partition_sequence_merge_move"), weight, Track(),
                  ConcatPeek(Peek(source_var, *non_empty_var), accept.peek), Out(array.vars), work,

                  [drive = MakeDriveContext<kRestricted, Accept>(array, array.relations->is_dependency),
                   pred = std::move(accept.pred)](VarAccessor& var_accessor, nacre::util::RandomEngine& rng,
                                                  const auto& input_var_refs, const auto& output_var_refs,
                                                  const auto& work_refs) -> bool {
                      const auto& [seq_refs] = output_var_refs;
                      AuditPartitionSequenceOnDrive(var_accessor, seq_refs, drive, "partition_sequence_merge_move");
                      PartitionTransferScratch<T, Key>* transfer = nullptr;
                      if constexpr (kUsesTransfer) transfer = &var_accessor.MutateValue(std::get<1>(work_refs));
                      return DrivePartitionSequenceMerge<kRestricted, Accept>(
                          var_accessor, rng, DropFront<2>(input_var_refs),
                          var_accessor.GetValue(std::get<0>(input_var_refs)),
                          var_accessor.GetValue(std::get<1>(input_var_refs)), seq_refs,
                          detail::OrderRepairScratchAccess::Get(var_accessor.MutateValue(std::get<0>(work_refs))),
                          transfer, drive, pred);
                  });
}

template <bool kRestricted, nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class Accept,
          class TStorage>
void AddPartitionSequenceSplitMoveNode(Model& model, const PartitionSequenceArrayContext<Key, T, TStorage>& array,
                                       const Var<Set<Key>>& splittable_var, const Var<Set<Key>>& empty_var,
                                       const double weight, Accept accept) {
    constexpr bool kUsesMoved = !IsAcceptAllV<Accept> && (kRestricted || !kContiguousOrderedV<TStorage>);
    const auto work = [&] {
        if constexpr (kUsesMoved) {
            return Work(model.AddWork<std::vector<T>>());
        } else {
            return Work();
        }
    }();

    model.AddMove(detail::LibraryLabel("partition_sequence_split_move"), weight, Track(),
                  ConcatPeek(Peek(splittable_var, empty_var), accept.peek), Out(array.vars), work,

                  [drive = MakeDriveContext<kRestricted, Accept>(array), pred = std::move(accept.pred)](
                      VarAccessor& var_accessor, nacre::util::RandomEngine& rng, const auto& input_var_refs,
                      const auto& output_var_refs, const auto& work_refs) -> bool {
                      const auto& [seq_refs] = output_var_refs;
                      AuditPartitionSequenceOnDrive(var_accessor, seq_refs, drive, "partition_sequence_split_move");
                      std::vector<T>* moved = nullptr;
                      if constexpr (kUsesMoved) moved = &var_accessor.MutateValue(std::get<0>(work_refs));
                      return DrivePartitionSequenceSplit<kRestricted, Accept>(
                          var_accessor, rng, DropFront<2>(input_var_refs),
                          var_accessor.GetValue(std::get<0>(input_var_refs)),
                          var_accessor.GetValue(std::get<1>(input_var_refs)), seq_refs, moved, drive, pred);
                  });
}

template <bool kRestricted, nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class Accept,
          class TStorage>
void AddPartitionSequenceRekeyMoveNode(Model& model, const PartitionSequenceArrayContext<Key, T, TStorage>& array,
                                       const Var<Set<Key>>& source_var, const Var<Set<Key>>& vacant_var,
                                       const double weight, const double empty_target_draw_prob, Accept accept) {
    constexpr bool kUsesRekey = kRestricted || !IsAcceptAllV<Accept>;
    constexpr std::size_t kPopulationCount = kRestricted ? 3 : 2;
    const auto populations = [&] {
        if constexpr (kRestricted) {
            return Peek(source_var, vacant_var, *NonEmptyMembers(model, array));
        } else {
            return Peek(source_var, vacant_var);
        }
    }();
    const auto work = [&] {
        if constexpr (kUsesRekey) {
            return Work(array.scratch, model.AddWork<PartitionRekeyScratch<T, Key>>());
        } else {
            return Work(array.scratch);
        }
    }();

    model.AddMove(
        detail::LibraryLabel("partition_sequence_rekey_move"), weight, Track(), ConcatPeek(populations, accept.peek),
        Out(array.vars), work,

        [drive = MakeDriveContext<kRestricted, Accept>(array), empty_target_draw_prob, pred = std::move(accept.pred)](
            VarAccessor& var_accessor, nacre::util::RandomEngine& rng, const auto& input_var_refs,
            const auto& output_var_refs, const auto& work_refs) -> bool {
            const auto& [seq_refs] = output_var_refs;
            AuditPartitionSequenceOnDrive(var_accessor, seq_refs, drive, "partition_sequence_rekey_move");
            PartitionRekeyScratch<T, Key>* rekey = nullptr;
            if constexpr (kUsesRekey) rekey = &var_accessor.MutateValue(std::get<1>(work_refs));
            const Set<Key>* non_empty_keys = nullptr;
            if constexpr (kRestricted) non_empty_keys = &var_accessor.GetValue(std::get<2>(input_var_refs));
            return DrivePartitionSequenceRekey<kRestricted, Accept>(
                var_accessor, rng, DropFront<kPopulationCount>(input_var_refs),
                var_accessor.GetValue(std::get<0>(input_var_refs)), var_accessor.GetValue(std::get<1>(input_var_refs)),
                non_empty_keys, seq_refs,
                detail::OrderRepairScratchAccess::Get(var_accessor.MutateValue(std::get<0>(work_refs))), rekey, drive,
                empty_target_draw_prob, pred);
        });
}

template <bool kRestricted, nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class Accept,
          class TStorage>
void AddPartitionSequenceDissolveMoveNode(Model& model, const PartitionSequenceArrayContext<Key, T, TStorage>& array,
                                          const Var<Set<Key>>& source_var, const double weight, Accept accept) {
    const std::optional<Var<Set<Key>>> non_empty_var = NonEmptyMembers(model, array);
    model.AddMove(detail::LibraryLabel("partition_sequence_dissolve_move"), weight, Track(),
                  ConcatPeek(Peek(source_var, *non_empty_var), accept.peek), Out(array.vars),
                  Work(array.scratch, model.AddWork<PartitionTransferScratch<T, Key>>()),

                  [drive = MakeDriveContext<kRestricted, Accept>(array), pred = std::move(accept.pred)](
                      VarAccessor& var_accessor, nacre::util::RandomEngine& rng, const auto& input_var_refs,
                      const auto& output_var_refs, const auto& work_refs) -> bool {
                      const auto& [seq_refs] = output_var_refs;
                      AuditPartitionSequenceOnDrive(var_accessor, seq_refs, drive, "partition_sequence_dissolve_move");
                      return DrivePartitionSequenceDissolve<kRestricted, Accept>(
                          var_accessor, rng, DropFront<2>(input_var_refs),
                          var_accessor.GetValue(std::get<0>(input_var_refs)),
                          var_accessor.GetValue(std::get<1>(input_var_refs)), seq_refs,
                          detail::OrderRepairScratchAccess::Get(var_accessor.MutateValue(std::get<0>(work_refs))),
                          var_accessor.MutateValue(std::get<1>(work_refs)), drive, pred);
                  });
}

template <class M>
inline constexpr bool kIsPartitionSequenceSplitSpec = false;

template <class Accept>
inline constexpr bool kIsPartitionSequenceSplitSpec<PartitionSequenceSplitMoveSpec<Accept>> = true;

template <class M, nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class PrefixLenOf>
bool RegistersTransferMove(const ResolvedPartitionRules<Key, T>& resolved,
                           const nacre::util::IdVector<Key, bool>& is_movable, const PrefixLenOf& prefix_len_of,
                           const M& move) {
    if (!detail::ShouldRegisterMove(move.weight) || resolved.max_candidate_count < 2) return false;
    if constexpr (kIsPartitionSequenceSplitSpec<M>) {
        for (const auto key : is_movable.GetKeys()) {
            if (is_movable[key] && prefix_len_of(key) == 0) return true;
        }
        return false;
    } else {
        return true;
    }
}

template <class M, nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class TStorage>
bool ShouldRegisterTransfer(const PartitionSequenceArrayContext<Key, T, TStorage>& array, const M& move) {
    return RegistersTransferMove(
        array.resolved, array.is_movable,
        [&array](const Key key) { return (*array.entries)[key].ctx.fixed_prefix_len; }, move);
}

template <class Source, class Accept>
struct MoveRegistrar<PartitionSequenceInsertMoveSpec<Source, Accept>> {
    template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class TStorage>
    static void Register(Model& model, const PartitionSequenceArrayContext<Key, T, TStorage>& array,
                         const PartitionSequenceInsertMoveSpec<Source, Accept>& move) {
        if (!ShouldRegisterTransfer(array, move)) return;
        if constexpr (!std::is_same_v<Source, UniformPairSource>) {
            static_assert(std::is_same_v<Source, NearestNeighborSource<T>>,
                          "経路間 Insert の置き方は一様か距離近傍 (Nearest) のみ指定できます。");
            const std::size_t elem_count = model.GetKeySpace<T>().size();
            ValidateNeighborTable(*move.source.table, elem_count);
            if (elem_count < 2) return;
        }
        const std::optional<Var<Set<Key>>> source_var = SourceMembers(model, array);
        if (!source_var.has_value()) return;
        const bool restricted = array.resolved.candidate_blocks_of != nullptr;
        if constexpr (std::is_same_v<Source, UniformPairSource>) {
            if (restricted) {
                AddPartitionSequenceInsertMoveNode<true>(model, array, *source_var, move.weight, move.empty_target_prob,
                                                         move.accept);
            } else {
                AddPartitionSequenceInsertMoveNode<false>(model, array, *source_var, move.weight,
                                                          move.empty_target_prob, move.accept);
            }
        } else {
            if (restricted) {
                AddPartitionSequenceNearestInsertMoveNode<true>(model, array, *source_var, move.weight,
                                                                move.source.table, move.accept);
            } else {
                AddPartitionSequenceNearestInsertMoveNode<false>(model, array, *source_var, move.weight,
                                                                 move.source.table, move.accept);
            }
        }
    }
};

template <class Accept>
struct MoveRegistrar<PartitionSequenceSwapMoveSpec<Accept>> {
    template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class TStorage>
    static void Register(Model& model, const PartitionSequenceArrayContext<Key, T, TStorage>& array,
                         const PartitionSequenceSwapMoveSpec<Accept>& move) {
        if (!ShouldRegisterTransfer(array, move)) return;
        const std::optional<Var<Set<Key>>> source_var = SourceMembers(model, array);
        if (!source_var.has_value()) return;
        if (array.resolved.candidate_blocks_of != nullptr) {
            AddPartitionSequenceSwapMoveNode<true>(model, array, *source_var, move.weight, move.accept);
        } else {
            AddPartitionSequenceSwapMoveNode<false>(model, array, *source_var, move.weight, move.accept);
        }
    }
};

template <class Accept>
struct MoveRegistrar<PartitionSequenceMergeMoveSpec<Accept>> {
    template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class TStorage>
    static void Register(Model& model, const PartitionSequenceArrayContext<Key, T, TStorage>& array,
                         const PartitionSequenceMergeMoveSpec<Accept>& move) {
        if (!ShouldRegisterTransfer(array, move)) return;
        const std::optional<Var<Set<Key>>> source_var = SourceMembers(model, array);
        if (!source_var.has_value()) return;
        if (array.resolved.candidate_blocks_of != nullptr) {
            AddPartitionSequenceMergeMoveNode<true>(model, array, *source_var, move.weight, move.accept);
        } else {
            AddPartitionSequenceMergeMoveNode<false>(model, array, *source_var, move.weight, move.accept);
        }
    }
};

template <class Accept>
struct MoveRegistrar<PartitionSequenceSplitMoveSpec<Accept>> {
    template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class TStorage>
    static void Register(Model& model, const PartitionSequenceArrayContext<Key, T, TStorage>& array,
                         const PartitionSequenceSplitMoveSpec<Accept>& move) {
        if (!ShouldRegisterTransfer(array, move)) return;
        const std::optional<Var<Set<Key>>> splittable_var = SplittableMembers(model, array);
        const std::optional<Var<Set<Key>>> empty_var = EmptyMembers(model, array);
        if (!splittable_var.has_value() || !empty_var.has_value()) return;
        if (array.resolved.candidate_blocks_of != nullptr) {
            AddPartitionSequenceSplitMoveNode<true>(model, array, *splittable_var, *empty_var, move.weight,
                                                    move.accept);
        } else {
            AddPartitionSequenceSplitMoveNode<false>(model, array, *splittable_var, *empty_var, move.weight,
                                                     move.accept);
        }
    }
};

template <class Accept>
struct MoveRegistrar<PartitionSequenceRekeyMoveSpec<Accept>> {
    template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class TStorage>
    static void Register(Model& model, const PartitionSequenceArrayContext<Key, T, TStorage>& array,
                         const PartitionSequenceRekeyMoveSpec<Accept>& move) {
        if (!ShouldRegisterTransfer(array, move)) return;
        const std::optional<Var<Set<Key>>> source_var = SourceMembers(model, array);
        const std::optional<Var<Set<Key>>> vacant_var = VacantMembers(model, array);
        if (!source_var.has_value() || !vacant_var.has_value()) return;
        if (array.resolved.candidate_blocks_of != nullptr) {
            AddPartitionSequenceRekeyMoveNode<true>(model, array, *source_var, *vacant_var, move.weight,
                                                    move.empty_target_draw_prob, move.accept);
        } else {
            AddPartitionSequenceRekeyMoveNode<false>(model, array, *source_var, *vacant_var, move.weight,
                                                     move.empty_target_draw_prob, move.accept);
        }
    }
};

template <class Accept>
struct MoveRegistrar<PartitionSequenceDissolveMoveSpec<Accept>> {
    template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class TStorage>
    static void Register(Model& model, const PartitionSequenceArrayContext<Key, T, TStorage>& array,
                         const PartitionSequenceDissolveMoveSpec<Accept>& move) {
        if (!ShouldRegisterTransfer(array, move)) return;
        const std::optional<Var<Set<Key>>> source_var = SourceMembers(model, array);
        if (!source_var.has_value()) return;
        if (array.resolved.candidate_blocks_of != nullptr) {
            AddPartitionSequenceDissolveMoveNode<true>(model, array, *source_var, move.weight, move.accept);
        } else {
            AddPartitionSequenceDissolveMoveNode<false>(model, array, *source_var, move.weight, move.accept);
        }
    }
};

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class M, class TStorage>
void ApplyPartitionSequenceMove(Model& model, const PartitionSequenceArrayContext<Key, T, TStorage>& array,
                                const M& move) {
    if constexpr (kIsMoveOf<M, OrderedMoveKind>) {
        RegisterOrderedGroupReorder(model, array, move);
    } else {
        static_assert(kIsMoveOf<M, PartitionSequenceMoveKind>,
                      "分割を成す列の配列には、順序コンテナ共通の操作記述子か、分割を成す列の配列の操作記述子のみ"
                      "指定できます。");
        MoveRegistrar<M>::Register(model, array, move);
    }
}

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class... M>
bool HasRegisteredTransferMove(const MoveSpec<M...>& moves, const ResolvedPartitionRules<Key, T>& resolved,
                               const nacre::util::IdVector<Key, bool>& is_movable,
                               const nacre::util::IdVector<Key, std::size_t>& prefix_lens) {
    const auto prefix_len_of = [&prefix_lens](const Key key) { return prefix_lens[key]; };
    return std::apply(
        [&](const M&... move) {
            const auto registers = [&](const auto& one) {
                if constexpr (kIsMoveOf<std::remove_cvref_t<decltype(one)>, PartitionSequenceMoveKind>) {
                    return RegistersTransferMove(resolved, is_movable, prefix_len_of, one);
                } else {
                    return false;
                }
            };
            return (registers(move) || ...);
        },
        moves.tuple_);
}

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class TStorage>
struct PinnedByPrefix {
    const Model& model;
    const nacre::util::IdVector<Key, Var<PartitionSequence<T, TStorage>>>& vars;
    const nacre::util::IdVector<Key, std::size_t>& prefix_lens;

    bool operator()(const T elem, const Key block) const {
        return detail::MoveOutputAccess::InitialValue(model, vars[block]).GetPosition(elem) < prefix_lens[block];
    }
};

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class TStorage>
struct MayEnterMember {
    const nacre::util::IdVector<T, Key>& block_of;
    const PinnedByPrefix<Key, T, TStorage>& pinned;
    const nacre::util::IdVector<Key, bool>& is_movable;
    const ElemCandidateBlocks<T, Key>* candidate_blocks_of;
    Key key;
    bool transfers;

    bool operator()(const T elem) const {
        const Key block = block_of[elem];
        if (pinned(elem, block)) return false;
        if (block == key) return true;
        if (!(transfers && is_movable[key] && is_movable[block])) return false;
        const Set<Key>* const candidates =
            candidate_blocks_of != nullptr ? CandidateBlocksOf(*candidate_blocks_of, elem) : nullptr;
        return candidates == nullptr || candidates->contains(key);
    }
};

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class MovesT, class TStorage>
PartitionSequenceArrayContext<Key, T, TStorage> PreparePartitionSequenceArray(
    Model& model, const nacre::util::IdVector<Key, Var<PartitionSequence<T, TStorage>>>& vars,
    const PartitionSequenceMoveRules<Key, T>& rules, const MovesT& moves) {
    if (vars.empty()) [[unlikely]] {
        throw nacre::util::Exception("分割を成す列の配列の要素が 1 つも指定されていません。");
    }
    if (rules.fixed_prefix_lens.has_value()) {
        CheckIssuer(Issuer::Of(rules.fixed_prefix_lens->GetModelId()), model.GetModelId(), "固定接頭辞の長さの表",
                    detail::IssuedKind::Array);
    }
    const nacre::util::IdVector<Key, std::size_t> prefix_lens =
        rules.fixed_prefix_lens.has_value() ? rules.fixed_prefix_lens->Values()
                                            : nacre::util::IdVector<Key, std::size_t>(vars.size(), 0);
    if (prefix_lens.size() != vars.size()) [[unlikely]] {
        throw nacre::util::Exception("固定接頭辞の長さの数が列の数と一致しません。fixed_prefix_lens = " +
                                         std::to_string(prefix_lens.size()) + " 列の数=" + std::to_string(vars.size()));
    }
    for (const auto key : vars.GetKeys()) {
        const std::size_t initial_len = detail::MoveOutputAccess::InitialValue(model, vars[key]).size();
        if (!(prefix_lens[key] <= initial_len)) [[unlikely]] {
            throw nacre::util::Exception(
                "固定接頭辞長が初期値の並びの長さを超えています。var = " + model.GetName(vars[key]) +
                " fixed_prefix_len=" + std::to_string(prefix_lens[key]) + " 並びの長さ=" + std::to_string(initial_len));
        }
    }

    PartitionSequenceArrayContext<Key, T, TStorage> array;
    array.vars = vars;
    array.is_movable =
        MakeMovableFlags(model.GetModelId(), rules.fixed_keys, vars.size(), model.GetName(vars[Key::FromIndex(0)]));
    array.resolved = ResolvePartitionRules(model, vars, rules.fixed_keys, rules.candidate_blocks,
                                           PinnedByPrefix<Key, T, TStorage>{model, vars, prefix_lens});
    ThrowIfOutsideCandidateBlocks(model, vars, array.resolved);

    const OrderRelations<T> relations = RelationsOrEmpty(model, rules.relations);
    const bool transfers = HasRegisteredTransferMove(moves, array.resolved, array.is_movable, prefix_lens);
    const nacre::util::IdVector<T, Key> block_of = MakeBlockOf(model, vars);
    const PinnedByPrefix<Key, T, TStorage> pinned{model, vars, prefix_lens};
    nacre::util::IdVector<Key, PartitionSequenceMemberEntry<T>> entries;
    entries.reserve(vars.size());
    for (const auto key : vars.GetKeys()) {
        PartitionSequenceMemberEntry<T> entry;
        entry.ctx = BuildOrderedMoveContext(
            model, vars[key], relations, prefix_lens[key], array.is_movable[key],
            MayEnterMember<Key, T, TStorage>{block_of, pinned, array.is_movable,
                                             array.resolved.candidate_blocks_of.get(), key, transfers});
        if (transfers && array.is_movable[key]) {
            entry.ctx.size_bound = model.GetKeySpace<T>().size();
            entry.ctx.order_unique = false;
        }
        entries.push_back(std::move(entry));
    }
    array.relations = entries[Key::FromIndex(0)].ctx.relations;
    array.scratch = model.AddWork<OrderRepairScratch<T>>(
        detail::OrderRepairScratchAccess::Wrap(detail::BuildInitScratch(*array.relations)));
    for (PartitionSequenceMemberEntry<T>& entry : entries) entry.ctx.scratch = array.scratch;
    array.entries =
        std::make_shared<const nacre::util::IdVector<Key, PartitionSequenceMemberEntry<T>>>(std::move(entries));

    model.AddMoveContract(detail::LibraryLabel("partition_sequence_moves"), In(vars),
                          [contract = MakePartitionContract(model, vars, array.resolved, rules.fixed_keys)](
                              const VarAccessor& va, const auto& inputs) {
                              const auto& [seq_refs] = inputs;
                              return DescribePartitionViolation(va, seq_refs, contract);
                          });
    return array;
}

}  // namespace detail

/**
 * @brief 宣言済みの分割を成す列の配列へ、経路内と経路間の操作を張る。
 *
 * 経路内の操作 (順序コンテナ共通の記述子) は、駆動時にメンバーを一様に引いてから、そのメンバーの中で並べ替える。
 *
 * 列 K の可動部分に並びうる要素とは、K の固定接頭辞の外に居る K の要素と、経路間の操作ノードが張られ K が可動なら、
 * 可動な列の固定接頭辞の外に居て候補ブロックの表で K を候補に含む要素 (表に行の無い要素は全ての列を候補に含む)
 * である。他の列の固定接頭辞の要素、固定キーの列の要素、K を候補に含まない他の列の要素は K の可動部分に並びえず、
 * これらから固定接頭辞へ入る前後関係では送出しない。
 * @param rules 省略 (`{}`) は全メンバー可動・制限なし・固定接頭辞なし・前後関係なし。
 * @post ある操作の抽選対象が空なら、その操作ノードだけ登録しない。
 * @throws nacre::util::Exception moves の記述子の weight が負・NaN・±Inf の場合 (登録時、常時検査)。
 * @throws nacre::util::Exception 張る操作の距離近傍の近傍表の行数が要素のキー空間サイズと一致しない、行が
 *   キー空間外か自分自身を指す、またはキー空間サイズが 2 以上で空行がある場合 (登録時、常時検査)。
 * @throws nacre::util::Exception vars が model で発行されていない (別モデルで発行されたか既定構築した未発行の
 *   配列)、固定キー・固定接頭辞の長さ・候補ブロックの表が未発行か model 以外の
 *   モデルで発行された、固定接頭辞の長さの数が列の数と一致しない、候補ブロックの表の大きさが要素のキー空間と一致しない、
 *   固定キー・候補ブロックが範囲外、動く要素の実効候補が空、
 *   固定接頭辞が初期値の列の長さを超える、前後関係が model 以外のモデルのキー空間から構築
 *   されている、列の可動部分に並びうる要素から固定接頭辞の要素への前後関係がある (他の列で動かない要素を経由する
 *   ものを含む)、固定接頭辞の並びが前後関係と両立しない、初期値で候補の外の列に居る要素がある、または初期値の列が
 *   前後関係に違反する場合。
 * @throws nacre::util::Exception (Debug 限定) Move の手の後で、固定キーの列の並びが初期値と異なるか、要素が
 *   候補の外の列に居る場合。Move の契約 "partition_sequence_moves" (`Model::AddMoveContract`) が、手を打った Move を
 *   名指して送出する。
 * @complexity O(メンバー数 × (N log N + E) + 候補の総数 × log 候補数) (N は要素のキー空間のサイズ、E は前後関係の
 *   辺数)。
 * @note 同じ変数へは 1 度だけ呼ぶ。
 */
template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T,
          MoveSpecType MovesT = StandardPartitionSequenceMoveSpec, class TStorage>
void AddPartitionSequenceMoves(Model& model, const VarArray<Key, PartitionSequence<T, TStorage>>& vars,
                               const PartitionSequenceMoveRules<Key, T>& rules = {},
                               const MovesT& moves = StandardPartitionSequenceMoves()) {
    model.CheckHandleModelId(vars);
    const detail::PartitionSequenceArrayContext<Key, T, TStorage> array =
        detail::PreparePartitionSequenceArray(model, detail::VarsOf(vars), rules, moves);
    std::apply([&](const auto&... move) { (detail::ApplyPartitionSequenceMove(model, array, move), ...); },
               moves.tuple_);
}

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_PARTITION_SEQUENCE_MOVE_H
