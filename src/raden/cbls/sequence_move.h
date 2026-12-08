#ifndef RADEN_CBLS_SEQUENCE_MOVE_H
#define RADEN_CBLS_SEQUENCE_MOVE_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "raden/cbls/decision_spec.h"
#include "raden/cbls/detail/initial_value_violation.h"
#include "raden/cbls/detail/ordered_array_move.h"
#include "raden/cbls/element.h"
#include "raden/cbls/key_space.h"
#include "raden/cbls/model.h"
#include "raden/cbls/move_accept.h"
#include "raden/cbls/move_spec.h"
#include "raden/cbls/order_relations.h"
#include "raden/cbls/ordered_move.h"
#include "raden/cbls/predicate.h"
#include "raden/cbls/sequence.h"
#include "raden/cbls/sequence_move_rules.h"
#include "raden/cbls/set.h"
#include "raden/cbls/tuning.h"
#include "raden/cbls/var.h"
#include "raden/cbls/var_accessor.h"
#include "raden/cbls/var_ref.h"
#include "raden/cbls/work_handle.h"
#include "raden/cbls/work_ref.h"
#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/id_vector.h"
#include "raden/util/random.h"
#include "raden/util/variant_visitor.h"

namespace raden::cbls {

/** @brief 列のメンバーを変える操作の種別。 */
struct SequenceMoveKind {};

template <class Accept>
struct SequenceInsertMoveSpec {
    using Kind = SequenceMoveKind;
    double weight;
    Accept accept;
};

template <class Accept>
struct SequenceEraseMoveSpec {
    using Kind = SequenceMoveKind;
    double weight;
    Accept accept;
};

template <class Accept>
struct SequenceReplaceMoveSpec {
    using Kind = SequenceMoveKind;
    double weight;
    Accept accept;
};

/** @brief 列の配列の 2 メンバーをまたぐ操作の種別。配列版の登録にだけ指定できる。 */
struct SequenceArrayMoveKind {};

template <class Accept>
struct SequenceSwapMoveSpec {
    using Kind = SequenceArrayMoveKind;
    double weight;
    Accept accept;
};

/**
 * @brief 列への要素挿入 (Insert) 操作を記述する。
 * @note 候補のうち列に居ない要素を一様に引き、前後関係を満たす位置の範囲から位置を一様に引いて挿入する。範囲は
 *   位置 [fixed_prefix_len, size] を、最寄りの在籍前任の直後から最寄りの在籍後任までに狭めたもので、空にならない。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 述語は
 *        `bool(const VarAccessor&, raden::util::RandomEngine& rng, const auto& peek_refs, const Sequence<T>& seq,
 *        T inserted, std::size_t index)` を満たすこと。seq は操作適用前の状態で、index は挿入後に inserted が
 *        占める位置である。
 * @post 長さの上限が固定接頭辞の長さ以下の場合、長さの範囲が 1 点に固定されている場合、または静的な候補に
 *       接頭辞の外へ置ける要素が無い場合は操作を張らない。
 * @post 張られた操作は、列が長さの上限に達しているか挿入できる候補が無ければ引かずにスキップする (false
 *       返却)。述語で棄却すれば `detail::kAcceptRetryLimit` 回まで引き直す。
 * @complexity 張られた操作の 1 反復あたり O(n + m / c) (n は列の長さ、m は候補数、c は列に居ない候補の数)。
 *   候補が全体でなければ O(p log m) (p は固定接頭辞の長さ)、前後関係があれば置ける位置の探索に辿った
 *   依存の数が加わる。
 *   想定規模は列の長さ n = 1〜10⁴ (典型 10²〜10³)、塊の列の記憶域では n = 10³〜10⁶ (典型 10⁴)、候補数 m = 1〜10⁵ (典型
 * 10〜10²)、 列に居ない候補の数 c = 1〜m (典型 m)、固定接頭辞の長さ p = 0〜n (典型 0)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
SequenceInsertMoveSpec<Accept> SequenceInsertMove(const double weight, Accept accept = Accept{}) {
    return {weight, std::move(accept)};
}

/**
 * @brief 列からの要素削除 (Erase) 操作を記述する。
 * @note 固定接頭辞の外にある要素を一様に引いて取り除く。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 述語は
 *        `bool(const VarAccessor&, raden::util::RandomEngine& rng, const auto& peek_refs, const Sequence<T>& seq,
 *        T erased)` を満たすこと。seq は操作適用前の状態。
 * @post 長さの上限が固定接頭辞の長さ以下の場合、長さの範囲が 1 点に固定されている場合、または静的な候補が
 *       長さの下限で使い切られる (候補が常に全員並ぶ。接頭辞の外に置ける候補が無い場合を含む) 場合は操作を
 *       張らない。
 * @post 張られた操作は、列が長さの下限に達しているか接頭辞の外に要素が無ければスキップする (false 返却)。
 *       述語で棄却すれば `detail::kAcceptRetryLimit` 回まで引き直す。
 * @complexity 張られた操作の 1 反復あたり O(n) (n は列の長さ。選出は O(1)、Erase に O(n))。
 *   想定規模は列の長さ n = 1〜10⁴ (典型 10²〜10³)、塊の列の記憶域では n = 10³〜10⁶ (典型 10⁴)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
SequenceEraseMoveSpec<Accept> SequenceEraseMove(const double weight, Accept accept = Accept{}) {
    return {weight, std::move(accept)};
}

/**
 * @brief 列の要素差し替え (Replace) 操作を記述する。
 * @note 固定接頭辞の外にある要素 1 つを候補のうち列に居ない要素 1 つと同じ位置で差し替える。長さは変わらない。
 *   前後関係が無ければ、位置と非メンバーをそれぞれ一様に引く。前後関係があれば、入れる非メンバー x を一様に引き、
 *   x を置ける位置 (x の在籍する最も近い先行の位置から最も近い後続の位置までを固定接頭辞の外に切り詰めた範囲。
 *   両端は、その先行・後続を抜いて x を置く差し替え) から一様に引く。範囲は空にならない。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 述語は
 *        `bool(const VarAccessor&, raden::util::RandomEngine& rng, const auto& peek_refs, const Sequence<T>& seq,
 *        T erased, T inserted)` を満たすこと。seq は操作適用前の状態で、inserted は erased の位置を占める。
 * @post 長さの上限が固定接頭辞の長さ以下の場合、または静的な候補について差し替える相手が常に居ない場合
 *       (接頭辞の外へ置ける候補が 1 つ以下、または候補が常に全員並ぶ) は操作を張らない。
 * @post 張られた操作は、述語が棄却すれば `detail::kAcceptRetryLimit` 回まで引き直し、採用できる組を引けなければ
 *       スキップする (false 返却)。述語が無ければ、前後関係の有無に依らず引き直さない。
 * @complexity 張られた操作の 1 反復あたり O(m / c) (m は候補数、c は列に居ない候補の数。同じ位置での
 *   差し替えは O(1))。候補が全体でなければ O(p log m) (p は固定接頭辞の長さ)、前後関係があれば位置の
 *   判定に辿った依存の数が加わる。
 *   想定規模は候補数 m = 1〜10⁵ (典型 10〜10²)、列に居ない候補の数 c = 1〜m (典型 m)、
 *   固定接頭辞の長さ p = 0〜10⁵ (典型 0)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
SequenceReplaceMoveSpec<Accept> SequenceReplaceMove(const double weight, Accept accept = Accept{}) {
    return {weight, std::move(accept)};
}

/**
 * @brief 列の配列の 2 メンバー間で要素を交換する (Swap) 操作を記述する。
 * @note 相異なる 2 メンバー k1, k2 を一様に引き、k1 の固定接頭辞の外にある要素のうち k2 へ移せる a と、k2 の同様の
 *   要素のうち k1 へ移せる b を一様に引く。移せる要素とは、受け取る側に並ばず、受け取る側の候補に入るものである。
 *   k1 から a を抜いて b を置き、k2 から b を抜いて a を置く。置く位置は、抜いた要素の位置が前後関係を満たすなら
 *   その位置で、満たさなければ前後関係を満たす範囲から一様に引く。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 述語は
 *        `bool(const VarAccessor&, raden::util::RandomEngine& rng, const auto& peek_refs, Key key1,
 *        const Sequence<T>& seq1, T elem1, std::size_t placed1, Key key2, const Sequence<T>& seq2, T elem2,
 *        std::size_t placed2)` を満たすこと。key1 の列から elem1 が抜けて elem2 が位置 placed1 に入り、key2 の列から
 *        elem2 が抜けて elem1 が位置 placed2 に入る (位置は交換後の列でのもの)。seq1 / seq2 は操作適用前の状態。
 * @post 差し替えが成り立ちうるメンバー (SequenceReplaceMove と同じ) が 2 つ未満の場合は操作を張らない。
 * @post 張られた操作は、固定接頭辞の外に要素がある可動メンバーが駆動時に 2 つ未満ならスキップする。
 *       移せる要素のあるメンバーの対が `detail::kAcceptRetryLimit` 回内に引けなかった場合、または述語が回数内に
 *       選出を採用しなかった場合にスキップする (false 返却)。両者は引き直しの回数を共有する。
 * @post 操作が成功した場合、各列は前後関係を満たす。
 * @post 操作が成功した場合、各メンバーの長さと各要素の所属メンバー数は変化しない。
 * @complexity 張られた操作の 1 反復あたり O(n log m) (n は関与する列の長さ、m は候補数。候補が全体
 *   なら O(n))。前後関係があれば置く位置の探索に辿った依存の数が加わる。
 *   想定規模は列の長さ n = 1〜10³ (典型 10〜10²、配列の要素 1 つ分)、塊の列の記憶域では n = 10³〜10⁶ (典型 10⁴)、候補数
 * m = 1〜10⁵ (典型 10〜10²)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
SequenceSwapMoveSpec<Accept> SequenceSwapMove(const double weight, Accept accept = Accept{}) {
    return {weight, std::move(accept)};
}

namespace detail {

template <raden::util::StrongIdType T, class TStorage>
std::size_t CountNonMemberCandidates(const Sequence<T, TStorage>& seq, const Set<T>* candidates,
                                     const std::size_t elem_space_size, const std::size_t fixed_prefix_len) {
    if (candidates == nullptr) return elem_space_size - seq.size();
    std::size_t prefix_outside = 0;
    for (std::size_t i = 0; i < fixed_prefix_len; ++i) {
        if (!candidates->contains(seq[i])) ++prefix_outside;
    }
    return candidates->size() - (seq.size() - prefix_outside);
}

template <raden::util::StrongIdType T, class TStorage>
T DrawNonMemberCandidate(raden::util::RandomEngine& rng, const Sequence<T, TStorage>& seq, const Set<T>* candidates,
                         const std::size_t elem_space_size, const std::size_t count) {
    const std::size_t pool = candidates != nullptr ? candidates->size() : elem_space_size;
    const auto at = [candidates](const std::size_t i) {
        return candidates != nullptr ? (*candidates)[i] : T::FromIndex(i);
    };
    if (count >= kNonMemberRejectionMinCount) {
        for (;;) {
            const T elem = at(rng.DrawInt<std::size_t>(0, pool - 1));
            if (!seq.contains(elem)) return elem;
        }
    }
    std::size_t rank = rng.DrawInt<std::size_t>(0, count - 1);
    for (std::size_t i = 0;; ++i) {
        const T elem = at(i);
        if (seq.contains(elem)) continue;
        if (rank == 0) return elem;
        --rank;
    }
}

template <raden::util::StrongIdType T>
bool CanInsertIntoSequence(const ResolvedSequenceRules<T>& rules) noexcept {
    if (rules.max_size <= rules.fixed_prefix_len || rules.min_size >= rules.max_size) return false;
    return rules.candidates_var.has_value() || rules.movable_candidate_count > 0;
}

template <raden::util::StrongIdType T>
bool CanEraseFromSequence(const ResolvedSequenceRules<T>& rules) noexcept {
    if (rules.max_size <= rules.fixed_prefix_len || rules.min_size >= rules.max_size) return false;
    return rules.candidates_var.has_value() ||
           std::max(rules.min_size, rules.fixed_prefix_len) < rules.fixed_prefix_len + rules.movable_candidate_count;
}

template <raden::util::StrongIdType T>
bool CanReplaceInSequence(const ResolvedSequenceRules<T>& rules) noexcept {
    if (rules.max_size <= rules.fixed_prefix_len) return false;
    return rules.candidates_var.has_value() ||
           (rules.movable_candidate_count > 1 &&
            rules.min_size < rules.fixed_prefix_len + rules.movable_candidate_count);
}

template <class Accept, raden::util::StrongIdType T, class Pred, class PeekRefs, class TStorage>
bool DriveSequenceInsert(VarAccessor& var_accessor, raden::util::RandomEngine& rng, const PeekRefs& peek_refs,
                         const Set<T>* const candidates, const VarWriteRef<Sequence<T, TStorage>>& seq_ref,
                         const WorkRef<OrderRepairScratch<T>>& scratch_ref, const OrderedMoveContext<T>& ctx,
                         const ResolvedSequenceRules<T>& rules, const Pred& pred) {
    constexpr std::size_t kAttempts = AttemptsFor<Accept>();
    const Sequence<T, TStorage>& seq = var_accessor.GetValue(seq_ref);
    AuditFeasibleOnDrive(seq, ctx, "sequence_insert_move");

    if (seq.size() >= rules.max_size) return false;
    const std::size_t count = CountNonMemberCandidates(seq, candidates, rules.elem_space_size, rules.fixed_prefix_len);
    if (count == 0) return false;

    OrderedRepairScratch<T>& sc = detail::OrderRepairScratchAccess::Get(var_accessor.MutateValue(scratch_ref));
    T elem{};
    std::size_t index = 0;
    bool found = false;
    for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
        elem = DrawNonMemberCandidate(rng, seq, candidates, rules.elem_space_size, count);
        const auto [lo, hi] = FeasiblePositionRange(seq, *ctx.relations, sc, elem, rules.fixed_prefix_len);
        index = rng.DrawInt<std::size_t>(lo, hi);
        if constexpr (!IsAcceptAllV<Accept>) {
            if (!pred(var_accessor, rng, peek_refs, seq, elem, index)) continue;
        }
        found = true;
        break;
    }
    if (!found) return false;

    var_accessor.MutateValue(seq_ref).Insert(index, elem);
    return true;
}

template <raden::util::StrongIdType T, class Accept, class TStorage>
void RegisterSequenceInsertMove(Model& model, const Var<Sequence<T, TStorage>> var, const OrderedMoveContext<T>& ctx,
                                const ResolvedSequenceRules<T>& rules, const double weight, Accept accept) {
    if (!detail::ShouldRegisterMove(weight) || !CanInsertIntoSequence(rules)) return;

    std::vector<Var<Set<T>>> dynamic_vars;
    if (rules.candidates_var.has_value()) dynamic_vars.push_back(*rules.candidates_var);

    const auto move_fn = [ctx, rules, pred = std::move(accept.pred)](
                             VarAccessor& var_accessor, raden::util::RandomEngine& rng, const auto& input_var_refs,
                             const auto& output_var_refs, const auto& work_refs) -> bool {
        const auto& dynamic_refs = std::get<0>(input_var_refs);
        const auto& [seq_ref] = output_var_refs;
        const Set<T>* const candidates =
            dynamic_refs.empty() ? rules.candidates.get() : &var_accessor.GetValue(dynamic_refs[0]);
        return DriveSequenceInsert<Accept>(var_accessor, rng, DropFront<1>(input_var_refs), candidates, seq_ref,
                                           std::get<0>(work_refs), ctx, rules, pred);
    };
    model.AddMove(detail::LibraryLabel("sequence_insert_move"), weight, Track(std::move(dynamic_vars)), accept.peek,
                  Out(var), Work(ctx.scratch), move_fn);
}

template <class Accept, raden::util::StrongIdType T, class Pred, class PeekRefs, class TStorage>
bool DriveSequenceErase(VarAccessor& var_accessor, raden::util::RandomEngine& rng, const PeekRefs& peek_refs,
                        const VarWriteRef<Sequence<T, TStorage>>& seq_ref, const OrderedMoveContext<T>& ctx,
                        const ResolvedSequenceRules<T>& rules, const Pred& pred) {
    constexpr std::size_t kAttempts = AttemptsFor<Accept>();
    const Sequence<T, TStorage>& seq = var_accessor.GetValue(seq_ref);
    AuditFeasibleOnDrive(seq, ctx, "sequence_erase_move");

    if (seq.size() <= rules.min_size || seq.size() <= rules.fixed_prefix_len) return false;

    T elem{};
    bool found = false;
    for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
        elem = seq[rng.DrawInt<std::size_t>(rules.fixed_prefix_len, seq.size() - 1)];
        if constexpr (!IsAcceptAllV<Accept>) {
            if (!pred(var_accessor, rng, peek_refs, seq, elem)) continue;
        }
        found = true;
        break;
    }
    if (!found) return false;

    var_accessor.MutateValue(seq_ref).Erase(elem);
    return true;
}

template <raden::util::StrongIdType T, class Accept, class TStorage>
void RegisterSequenceEraseMove(Model& model, const Var<Sequence<T, TStorage>> var, const OrderedMoveContext<T>& ctx,
                               const ResolvedSequenceRules<T>& rules, const double weight, Accept accept) {
    if (!detail::ShouldRegisterMove(weight) || !CanEraseFromSequence(rules)) return;

    const auto move_fn = [ctx, rules, pred = std::move(accept.pred)](
                             VarAccessor& var_accessor, raden::util::RandomEngine& rng, const auto& input_var_refs,
                             const auto& output_var_refs, const auto&) -> bool {
        const auto& [seq_ref] = output_var_refs;
        return DriveSequenceErase<Accept>(var_accessor, rng, input_var_refs, seq_ref, ctx, rules, pred);
    };
    model.AddMove(detail::LibraryLabel("sequence_erase_move"), weight, Track(), accept.peek, Out(var), Work(), move_fn);
}

template <class Accept, raden::util::StrongIdType T, class Pred, class PeekRefs, class TStorage>
bool DriveSequenceReplace(VarAccessor& var_accessor, raden::util::RandomEngine& rng, const PeekRefs& peek_refs,
                          const Set<T>* const candidates, const VarWriteRef<Sequence<T, TStorage>>& seq_ref,
                          const WorkRef<OrderRepairScratch<T>>& scratch_ref, const OrderedMoveContext<T>& ctx,
                          const ResolvedSequenceRules<T>& rules, const Pred& pred) {
    constexpr std::size_t kAttempts = AttemptsFor<Accept>();
    const Sequence<T, TStorage>& seq = var_accessor.GetValue(seq_ref);
    AuditFeasibleOnDrive(seq, ctx, "sequence_replace_move");

    if (seq.size() <= rules.fixed_prefix_len) return false;
    const std::size_t count = CountNonMemberCandidates(seq, candidates, rules.elem_space_size, rules.fixed_prefix_len);
    if (count == 0) return false;

    OrderedRepairScratch<T>& sc = detail::OrderRepairScratchAccess::Get(var_accessor.MutateValue(scratch_ref));
    std::size_t pos = 0;
    T erased{};
    T inserted{};
    bool found = false;
    for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
        if (!ctx.relations->is_dependency) {
            pos = rng.DrawInt<std::size_t>(rules.fixed_prefix_len, seq.size() - 1);
            inserted = DrawNonMemberCandidate(rng, seq, candidates, rules.elem_space_size, count);
        } else {
            inserted = DrawNonMemberCandidate(rng, seq, candidates, rules.elem_space_size, count);
            const auto [lo, hi] = FeasiblePositionRange(seq, *ctx.relations, sc, inserted, rules.fixed_prefix_len);
            const std::size_t first = lo > rules.fixed_prefix_len ? lo - 1 : lo;
            const std::size_t last = hi < seq.size() ? hi : seq.size() - 1;
            pos = rng.DrawInt<std::size_t>(first, last);
        }
        erased = seq[pos];
        if constexpr (!IsAcceptAllV<Accept>) {
            if (!pred(var_accessor, rng, peek_refs, seq, erased, inserted)) continue;
        }
        found = true;
        break;
    }
    if (!found) return false;

    const std::pair<std::size_t, T> erased_at[] = {{pos, erased}};
    const std::pair<std::size_t, T> inserted_at[] = {{pos, inserted}};
    var_accessor.MutateValue(seq_ref).EraseInsert(erased_at, inserted_at);
    return true;
}

template <raden::util::StrongIdType T, class Accept, class TStorage>
void RegisterSequenceReplaceMove(Model& model, const Var<Sequence<T, TStorage>> var, const OrderedMoveContext<T>& ctx,
                                 const ResolvedSequenceRules<T>& rules, const double weight, Accept accept) {
    if (!detail::ShouldRegisterMove(weight) || !CanReplaceInSequence(rules)) return;

    std::vector<Var<Set<T>>> dynamic_vars;
    if (rules.candidates_var.has_value()) dynamic_vars.push_back(*rules.candidates_var);

    const auto move_fn = [ctx, rules, pred = std::move(accept.pred)](
                             VarAccessor& var_accessor, raden::util::RandomEngine& rng, const auto& input_var_refs,
                             const auto& output_var_refs, const auto& work_refs) -> bool {
        const auto& dynamic_refs = std::get<0>(input_var_refs);
        const auto& [seq_ref] = output_var_refs;
        const Set<T>* const candidates =
            dynamic_refs.empty() ? rules.candidates.get() : &var_accessor.GetValue(dynamic_refs[0]);
        return DriveSequenceReplace<Accept>(var_accessor, rng, DropFront<1>(input_var_refs), candidates, seq_ref,
                                            std::get<0>(work_refs), ctx, rules, pred);
    };
    model.AddMove(detail::LibraryLabel("sequence_replace_move"), weight, Track(std::move(dynamic_vars)), accept.peek,
                  Out(var), Work(ctx.scratch), move_fn);
}

template <class Accept>
struct MoveRegistrar<SequenceInsertMoveSpec<Accept>> {
    template <raden::util::StrongIdType T, class TStorage>
    static void Register(Model& model, const Var<Sequence<T, TStorage>> var, const OrderedMoveContext<T>& ctx,
                         const ResolvedSequenceRules<T>& rules, const SequenceInsertMoveSpec<Accept>& move) {
        RegisterSequenceInsertMove(model, var, ctx, rules, move.weight, move.accept);
    }
};

template <class Accept>
struct MoveRegistrar<SequenceEraseMoveSpec<Accept>> {
    template <raden::util::StrongIdType T, class TStorage>
    static void Register(Model& model, const Var<Sequence<T, TStorage>> var, const OrderedMoveContext<T>& ctx,
                         const ResolvedSequenceRules<T>& rules, const SequenceEraseMoveSpec<Accept>& move) {
        RegisterSequenceEraseMove(model, var, ctx, rules, move.weight, move.accept);
    }
};

template <class Accept>
struct MoveRegistrar<SequenceReplaceMoveSpec<Accept>> {
    template <raden::util::StrongIdType T, class TStorage>
    static void Register(Model& model, const Var<Sequence<T, TStorage>> var, const OrderedMoveContext<T>& ctx,
                         const ResolvedSequenceRules<T>& rules, const SequenceReplaceMoveSpec<Accept>& move) {
        RegisterSequenceReplaceMove(model, var, ctx, rules, move.weight, move.accept);
    }
};

template <raden::util::StrongIdType T, class M, class TStorage>
void ApplySequenceMove(Model& model, const Var<Sequence<T, TStorage>> var, const OrderedMoveContext<T>& ctx,
                       const ResolvedSequenceRules<T>& rules, const M& move) {
    if constexpr (kIsMoveOf<M, OrderedMoveKind>) {
        ApplyOrderedMove(model, var, ctx, move);
    } else {
        static_assert(!kIsMoveOf<M, SequenceArrayMoveKind>,
                      "複数のメンバーをまたぐ操作は、配列版の AddSequenceMoves (変数群) にのみ指定できます。");
        static_assert(kIsMoveOf<M, SequenceMoveKind>,
                      "列の決定変数には順序コンテナ共通の操作記述子か、列の操作記述子のみ指定できます。");
        MoveRegistrar<M>::Register(model, var, ctx, rules, move);
    }
}

template <raden::util::StrongIdType T, class... M, class TStorage>
void ApplySequenceMoves(Model& model, const Var<Sequence<T, TStorage>> var, const OrderedMoveContext<T>& ctx,
                        const ResolvedSequenceRules<T>& rules, const MoveSpec<M...>& moves) {
    std::apply([&](const M&... move) { (ApplySequenceMove(model, var, ctx, rules, move), ...); }, moves.tuple_);
}

template <raden::util::StrongIdType T, class TStorage>
std::string DescribeSequenceRulesViolation(const Sequence<T, TStorage>& initial, const Set<T>* candidates,
                                           const std::size_t min_size, const std::size_t max_size,
                                           const std::size_t fixed_prefix_len) {
    std::size_t out_of_candidates = 0;
    std::string first_out;
    if (candidates != nullptr) {
        for (std::size_t i = fixed_prefix_len; i < initial.size(); ++i) {
            if (candidates->contains(initial[i])) continue;
            if (out_of_candidates == 0) first_out = initial[i].ToString();
            ++out_of_candidates;
        }
    }

    std::string detail;
    if (out_of_candidates > 0) {
        detail += "固定接頭辞の外に候補の外の要素が " + std::to_string(out_of_candidates) +
                  " 件あります (elem = " + first_out + " ほか)。";
    }
    if (initial.size() > max_size) {
        detail += "長さ " + std::to_string(initial.size()) + " が長さの上限 " + std::to_string(max_size) +
                  " を超えています。";
    }
    if (initial.size() < min_size) {
        detail +=
            "長さ " + std::to_string(initial.size()) + " が長さの下限 " + std::to_string(min_size) + " に足りません。";
    }
    return detail;
}

template <raden::util::StrongIdType T, class TStorage>
ResolvedSequenceRules<T> ResolveSequenceRules(Model& model, const Var<Sequence<T, TStorage>> var,
                                              const SequenceMoveRules<T>& rules, const bool movable) {
    const Sequence<T, TStorage>& initial = detail::MoveOutputAccess::InitialValue(model, var);
    const KeySpace<T> elem_space = model.GetKeySpace<T>();
    const std::string var_name = model.GetName(var);
    ThrowIfFollowUnusable(rules.candidate_follow, std::holds_alternative<Var<Set<T>>>(rules.candidates), var_name);
    const std::size_t k = rules.fixed_prefix_len;
    if (!(k <= initial.size())) [[unlikely]] {
        throw raden::util::Exception("固定接頭辞長が列の長さを超えています。var_name = " + var_name +
                                         " fixed_prefix_len = " + std::to_string(k) +
                                         " 列の長さ = " + std::to_string(initial.size()));
    }

    ResolvedSequenceRules<T> resolved;
    resolved.elem_space_size = elem_space.size();
    resolved.min_size = rules.min_size;
    resolved.fixed_prefix_len = k;

    const auto check_initial = [&](const Set<T>* candidates, const std::size_t min_size, const std::size_t max_size) {
        ThrowIfInitialValueViolatesRules(movable, var_name,
                                         DescribeSequenceRulesViolation(initial, candidates, min_size, max_size, k));
    };
    const auto resolve_max = [&](const std::size_t default_max) {
        ThrowIfSizeRangeInvalid(rules.min_size, rules.max_size.value_or(default_max), var_name);
        resolved.max_size = std::min(rules.max_size.value_or(default_max), default_max);
        if (!(k <= resolved.max_size)) [[unlikely]] {
            throw raden::util::Exception("固定接頭辞長が長さの上限を超えています。var_name = " + var_name +
                                             " fixed_prefix_len = " + std::to_string(k) +
                                             " max_size = " + std::to_string(resolved.max_size));
        }
    };
    const auto count_movable_candidates = [&](const Set<T>& candidates) {
        const Sequence<T, TStorage>& seq = initial;
        std::size_t prefix_in_candidates = 0;
        for (std::size_t i = 0; i < k; ++i) {
            if (candidates.contains(seq[i])) ++prefix_in_candidates;
        }
        return candidates.size() - prefix_in_candidates;
    };
    const auto throw_if_min_exceeds = [&](const std::size_t placeable_count) {
        if (!(rules.min_size <= placeable_count)) [[unlikely]] {
            throw raden::util::Exception("長さの下限が列に並びうる要素の数を超えています。var_name = " + var_name +
                                             " min_size = " + std::to_string(rules.min_size) +
                                             " 並びうる要素の数 = " + std::to_string(placeable_count));
        }
    };
    const auto throw_if_min_unreachable = [&]() { throw_if_min_exceeds(k + resolved.movable_candidate_count); };

    raden::util::VisitVariant(
        rules.candidates,
        [&](WholeKeySpace) {
            resolved.movable_candidate_count = elem_space.size() - k;
            resolve_max(elem_space.size());
            throw_if_min_unreachable();
            check_initial(nullptr, rules.min_size, resolved.max_size);
        },
        [&](const Const<Set<T>>& candidates) {
            CheckIssuer(Issuer::Of(candidates.GetModelId()), model.GetModelId(), "列の候補集合",
                        detail::IssuedKind::Const);
            if (candidates.Value().empty()) [[unlikely]] {
                throw raden::util::Exception("候補集合が空です。var_name = " + var_name);
            }
            const Set<T>& candidate_set = candidates.Value();
            resolved.movable_candidate_count = count_movable_candidates(candidate_set);
            resolve_max(k + resolved.movable_candidate_count);
            throw_if_min_unreachable();
            check_initial(&candidate_set, rules.min_size, resolved.max_size);
            if (candidate_set.size() != elem_space.size()) {
                resolved.candidates = candidates.SharedValue();
            }
        },
        [&](const Var<Set<T>> candidates_var) {
            resolved.candidates_var = candidates_var;
            resolve_max(elem_space.size());
            if (model.GetVarKind(candidates_var) == VarKind::Derived) {
                throw_if_min_exceeds(elem_space.size());
                check_initial(nullptr, rules.min_size, resolved.max_size);
            } else {
                const Set<T>& candidates = detail::DefinitionValueAccess::Get(model, candidates_var);
                if (candidates.empty()) [[unlikely]] {
                    throw raden::util::Exception("登録時点の候補集合が空です。var_name = " + var_name);
                }
                resolved.movable_candidate_count = count_movable_candidates(candidates);
                throw_if_min_unreachable();
                check_initial(&candidates, rules.min_size, resolved.max_size);
            }
        });
    return resolved;
}

template <raden::util::StrongIdType T, class TStorage>
bool FollowCandidates(Sequence<T, TStorage>& seq, const Set<T>& candidates, const OrderRelationsState<T>& state,
                      OrderedRepairScratch<T>& sc, raden::util::RandomEngine& rng,
                      const ResolvedSequenceRules<T>& rules, std::vector<std::pair<std::size_t, T>>& removed) {
    if (!removed.empty()) seq.EraseInsert(removed, {});
    while (seq.size() < rules.min_size) {
        const std::size_t count =
            CountNonMemberCandidates(seq, &candidates, rules.elem_space_size, rules.fixed_prefix_len);
        if (count == 0) return false;
        const T elem = DrawNonMemberCandidate(rng, seq, &candidates, rules.elem_space_size, count);
        const auto [lo, hi] = FeasiblePositionRange(seq, state, sc, elem, rules.fixed_prefix_len);
        seq.Insert(rng.DrawInt<std::size_t>(lo, hi), elem);
    }
    return true;
}

template <raden::util::StrongIdType T, class TStorage>
void CollectOutOfCandidates(const Sequence<T, TStorage>& seq, const Set<T>& candidates,
                            const std::size_t fixed_prefix_len, std::vector<std::pair<std::size_t, T>>& removed) {
    removed.clear();
    for (std::size_t i = fixed_prefix_len; i < seq.size(); ++i) {
        if (!candidates.contains(seq[i])) removed.emplace_back(i, seq[i]);
    }
}

template <raden::util::StrongIdType T, class TStorage>
void AddSequenceCandidatesRepair(Model& model, const Var<Sequence<T, TStorage>> var, const Var<Set<T>> candidates_var,
                                 const std::shared_ptr<const OrderRelationsState<T>>& state,
                                 const ResolvedSequenceRules<T>& rules) {
    if (model.HasRepair(var)) return;

    const auto work_scratch =
        model.AddWork<OrderRepairScratch<T>>(detail::OrderRepairScratchAccess::Wrap(detail::BuildInitScratch(*state)));
    const auto work_removed = model.AddWork<std::vector<std::pair<std::size_t, T>>>();
    model.AddRepair(
        detail::LibraryLabel("repair"), In(candidates_var), Out(var), Work(work_scratch, work_removed),

        [state, rules](VarAccessor& var_accessor, raden::util::RandomEngine& rng, const auto& input_var_refs,
                       const auto& output_var_refs, const auto& work_var_refs) -> bool {
            const auto& [candidates_ref] = input_var_refs;
            const auto& [seq_ref] = output_var_refs;
            const auto& [scratch_ref, removed_ref] = work_var_refs;
            const Set<T>& candidates = var_accessor.GetValue(candidates_ref);

            auto& removed = var_accessor.MutateValue(removed_ref);
            CollectOutOfCandidates(var_accessor.GetValue(seq_ref), candidates, rules.fixed_prefix_len, removed);
            if (removed.empty() && var_accessor.GetValue(seq_ref).size() >= rules.min_size) return true;

            return FollowCandidates(var_accessor.MutateValue(seq_ref), candidates, *state,
                                    detail::OrderRepairScratchAccess::Get(var_accessor.MutateValue(scratch_ref)), rng,
                                    rules, removed);
        });
}

template <raden::util::StrongIdType T, class TStorage>
void AddSequenceCandidatesChoice(Model& model, const Var<Sequence<T, TStorage>> var, const Var<Set<T>> candidates_var,
                                 const std::shared_ptr<const OrderRelationsState<T>>& state,
                                 const ResolvedSequenceRules<T>& rules, const std::size_t max_attempts) {
    if (model.HasChoice(var)) return;

    const auto work_scratch =
        model.AddWork<OrderRepairScratch<T>>(detail::OrderRepairScratchAccess::Wrap(detail::BuildInitScratch(*state)));
    const auto work_removed = model.AddWork<std::vector<std::pair<std::size_t, T>>>();
    const auto work_order = model.AddWork<std::vector<T>>();
    model.AddChoice(
        detail::LibraryLabel("choice"), In(candidates_var), Out(var), Work(work_scratch, work_removed, work_order),

        [state, rules, max_attempts](VarAccessor& var_accessor, raden::util::RandomEngine& rng,
                                     const auto& input_var_refs, const auto& output_var_refs, const auto& work_var_refs,
                                     const std::size_t attempt) -> ChoiceAttemptResult {
            const auto& [candidates_ref] = input_var_refs;
            const auto& [seq_ref] = output_var_refs;
            const auto& [scratch_ref, removed_ref, order_ref] = work_var_refs;

            auto& removed = var_accessor.MutateValue(removed_ref);
            std::vector<T>& order = var_accessor.MutateValue(order_ref);
            const Sequence<T, TStorage>& current = var_accessor.GetValue(seq_ref);
            if (attempt == 0) {
                const Set<T>& candidates = var_accessor.GetValue(candidates_ref);
                CollectOutOfCandidates(current, candidates, rules.fixed_prefix_len, removed);
                order.clear();
                for (const T& elem : candidates) {
                    if (!current.contains(elem)) order.push_back(elem);
                }
            }

            const std::size_t kept = current.size() - removed.size();
            const std::size_t refill = rules.min_size > kept ? rules.min_size - kept : 0;
            if (refill > order.size()) return ChoiceAttemptResult::Exhausted;
            const std::size_t group_count = refill == 0 ? 1 : (order.size() + refill - 1) / refill;
            const std::size_t attempt_count = std::min(group_count, max_attempts);
            if (attempt >= attempt_count) return ChoiceAttemptResult::Exhausted;
            const ChoiceAttemptResult applied =
                attempt + 1 >= attempt_count ? ChoiceAttemptResult::AppliedAndExhausted : ChoiceAttemptResult::Applied;

            if (removed.empty() && refill == 0) return applied;

            Sequence<T, TStorage>& seq = var_accessor.MutateValue(seq_ref);
            if (!removed.empty()) seq.EraseInsert(removed, {});
            OrderedRepairScratch<T>& sc = detail::OrderRepairScratchAccess::Get(var_accessor.MutateValue(scratch_ref));
            const auto insert = [&](const T elem) {
                const auto [lo, hi] = FeasiblePositionRange(seq, *state, sc, elem, rules.fixed_prefix_len);
                seq.Insert(rng.DrawInt<std::size_t>(lo, hi), elem);
            };

            const std::size_t first = attempt * refill;
            const std::size_t fresh_end = std::min(first + refill, order.size());
            for (std::size_t i = first; i < fresh_end; ++i) {
                std::swap(order[i], order[rng.DrawInt<std::size_t>(i, order.size() - 1)]);
                insert(order[i]);
            }
            const std::size_t shortage = first + refill - fresh_end;
            for (std::size_t i = 0; i < shortage; ++i) {
                std::swap(order[i], order[rng.DrawInt<std::size_t>(i, first - 1)]);
                insert(order[i]);
            }
            return applied;
        });
}

template <raden::util::StrongIdType T, class TStorage>
void AddDeferredSequenceCandidatesCheck(Model& model, const Var<Sequence<T, TStorage>> var,
                                        const Var<Set<T>> candidates_var, const KeySpace<T>& elem_space,
                                        const ResolvedSequenceRules<T>& rules, const std::string& var_name,
                                        const bool movable) {
    const Sequence<T, TStorage> initial = detail::MoveOutputAccess::InitialValue(model, var);
    model.AddInitialPropagationHook(
        [candidates_var, elem_space, rules, var_name, movable, initial](const Model& propagated) {
            const Set<T>& candidates = propagated.GetValue(candidates_var);
            if (candidates.empty()) [[unlikely]] {
                throw raden::util::Exception("初期伝播後の候補集合が空です。var_name = " + var_name);
            }
            ThrowIfOutOfElemSpace(candidates, elem_space, "初期伝播後の候補集合。var_name = " + var_name);
            const std::string detail = DescribeSequenceRulesViolation(
                initial, &candidates, 0, std::numeric_limits<std::size_t>::max(), rules.fixed_prefix_len);
            if (!detail.empty()) {
                ThrowIfInitialValueViolatesRules(movable, var_name, "初期伝播後の候補集合と照合した。" + detail);
            }
        });
}

template <raden::util::StrongIdType T>
bool SequenceMembersMayChange(const ResolvedSequenceRules<T>& rules) noexcept {
    return rules.candidates_var.has_value() || CanInsertIntoSequence(rules) || CanEraseFromSequence(rules) ||
           CanReplaceInSequence(rules);
}

template <raden::util::StrongIdType T, class TStorage>
void AddSequenceRulesContract(Model& model, const Var<Sequence<T, TStorage>> var,
                              const ResolvedSequenceRules<T>& rules) {
    const auto describe = [rules](const Sequence<T, TStorage>& seq, const Set<T>* candidates) {
        return DescribeSequenceRulesViolation(seq, candidates, rules.min_size, rules.max_size, rules.fixed_prefix_len);
    };
    if (rules.candidates_var.has_value()) {
        model.AddMoveContract(detail::LibraryLabel("sequence_moves"), In(var, *rules.candidates_var),
                              [describe](const VarAccessor& va, const auto& inputs) {
                                  const auto& [seq_ref, candidates_ref] = inputs;
                                  return describe(va.GetValue(seq_ref), &va.GetValue(candidates_ref));
                              });
        return;
    }
    model.AddMoveContract(detail::LibraryLabel("sequence_moves"), In(var),
                          [describe, candidates = rules.candidates](const VarAccessor& va, const auto& inputs) {
                              const auto& [seq_ref] = inputs;
                              return describe(va.GetValue(seq_ref), candidates.get());
                          });
}

template <raden::util::StrongIdType T, class TStorage>
OrderedMoveContext<T> PrepareSequenceMember(Model& model, const Var<Sequence<T, TStorage>> var,
                                            const SequenceMoveRules<T>& rules, const ResolvedSequenceRules<T>& resolved,
                                            const OrderRelations<T>& relations, const bool movable) {
    OrderedMoveContext<T> ctx = BuildOrderedMoveContext(model, var, relations, rules.fixed_prefix_len, movable);

    const bool dynamic = resolved.candidates_var.has_value();
    ctx.size_bound = resolved.max_size;
    if (SequenceMembersMayChange(resolved)) ctx.order_unique = false;

    if (dynamic) {
        const Var<Set<T>> candidates_var = *resolved.candidates_var;
        if (model.GetVarKind(candidates_var) == VarKind::Derived) {
            AddDeferredSequenceCandidatesCheck(model, var, candidates_var, model.GetKeySpace<T>(), resolved,
                                               model.GetName(var), movable);
        }
        if (movable) {
            raden::util::VisitVariant(
                rules.candidate_follow,
                [&](DrawFollow) { AddSequenceCandidatesRepair(model, var, candidates_var, ctx.relations, resolved); },
                [&](const ScanFollow& scan) {
                    AddSequenceCandidatesChoice(model, var, candidates_var, ctx.relations, resolved, scan.max_attempts);
                });
        }
    }
    if (movable) AddSequenceRulesContract(model, var, resolved);
    return ctx;
}

inline constexpr std::size_t kSequenceNoDynamicCandidates = static_cast<std::size_t>(-1);

template <raden::util::StrongIdType T>
struct SequenceMemberEntry {
    OrderedMoveContext<T> ctx;
    ResolvedSequenceRules<T> rules;
    std::size_t dynamic_index = kSequenceNoDynamicCandidates;
};

template <raden::util::StrongIdType Key, raden::util::StrongIdType T, class TStorage>
struct SequenceArrayContext {
    using key_type = Key;
    using container_type = Sequence<T, TStorage>;

    raden::util::IdVector<Key, Var<Sequence<T, TStorage>>> vars;
    std::shared_ptr<const raden::util::IdVector<Key, SequenceMemberEntry<T>>> entries;
    raden::util::IdVector<Key, bool> is_movable;
    std::vector<Var<Set<T>>> dynamic_vars;
    WorkHandle<OrderRepairScratch<T>> scratch;
};

template <raden::util::StrongIdType T, class DynamicRefs>
const Set<T>* MemberCandidates(VarAccessor& var_accessor, const DynamicRefs& dynamic_refs,
                               const SequenceMemberEntry<T>& entry) {
    if (entry.dynamic_index == kSequenceNoDynamicCandidates) return entry.rules.candidates.get();
    return &var_accessor.GetValue(dynamic_refs[entry.dynamic_index]);
}

template <raden::util::StrongIdType T>
std::optional<std::size_t> ReplaceableMemberBound(const SequenceMemberEntry<T>& entry) {
    if (!CanReplaceInSequence(entry.rules)) return std::nullopt;
    return entry.rules.fixed_prefix_len;
}

template <raden::util::StrongIdType T>
bool IsSwapDrawableMember(const bool movable, const SequenceMemberEntry<T>& entry) {
    return movable && ReplaceableMemberBound(entry).has_value();
}

template <raden::util::StrongIdType Key, raden::util::StrongIdType T>
bool CanSwapInSequenceArray(const raden::util::IdVector<Key, bool>& is_movable,
                            const raden::util::IdVector<Key, SequenceMemberEntry<T>>& entries) {
    std::size_t drawable = 0;
    for (const auto key : entries.GetKeys()) {
        if (IsSwapDrawableMember(is_movable[key], entries[key])) ++drawable;
    }
    return drawable >= 2;
}

template <raden::util::StrongIdType Key, raden::util::StrongIdType T, class Accept, class TStorage>
void RegisterSequenceGroupMove(Model& model, const SequenceArrayContext<Key, T, TStorage>& array,
                               const SequenceInsertMoveSpec<Accept>& move) {
    if (!detail::ShouldRegisterMove(move.weight)) return;
    const std::optional<Var<Set<Key>>> population = DrawableMemberKeys(
        model, array,
        [](const SequenceMemberEntry<T>& entry) -> std::optional<std::size_t> {
            if (!CanInsertIntoSequence(entry.rules)) return std::nullopt;
            return entry.rules.max_size;
        },
        false);
    if (!population.has_value()) return;

    model.AddMove(detail::LibraryLabel("sequence_insert_move"), move.weight, Track(array.dynamic_vars),
                  ConcatPeek(Peek(*population), move.accept.peek), Out(array.vars), Work(array.scratch),

                  [entries = array.entries, pred = move.accept.pred](
                      VarAccessor& var_accessor, raden::util::RandomEngine& rng, const auto& input_var_refs,
                      const auto& output_var_refs, const auto& work_refs) -> bool {
                      const std::optional<Key> key = DrawMemberKey<Key>(var_accessor, rng, std::get<1>(input_var_refs));
                      if (!key.has_value()) return false;
                      const SequenceMemberEntry<T>& entry = (*entries)[*key];
                      const auto& [seq_refs] = output_var_refs;
                      return DriveSequenceInsert<Accept>(
                          var_accessor, rng, DropFront<2>(input_var_refs),
                          MemberCandidates(var_accessor, std::get<0>(input_var_refs), entry), seq_refs[*key],
                          std::get<0>(work_refs), entry.ctx, entry.rules, pred);
                  });
}

template <raden::util::StrongIdType Key, raden::util::StrongIdType T, class Accept, class TStorage>
void RegisterSequenceGroupMove(Model& model, const SequenceArrayContext<Key, T, TStorage>& array,
                               const SequenceEraseMoveSpec<Accept>& move) {
    if (!detail::ShouldRegisterMove(move.weight)) return;
    const std::optional<Var<Set<Key>>> population = DrawableMemberKeys(
        model, array,
        [](const SequenceMemberEntry<T>& entry) -> std::optional<std::size_t> {
            if (!CanEraseFromSequence(entry.rules)) return std::nullopt;
            return std::max(entry.rules.min_size, entry.rules.fixed_prefix_len);
        },
        true);
    if (!population.has_value()) return;

    model.AddMove(detail::LibraryLabel("sequence_erase_move"), move.weight, Track(),
                  ConcatPeek(Peek(*population), move.accept.peek), Out(array.vars), Work(),

                  [entries = array.entries, pred = move.accept.pred](
                      VarAccessor& var_accessor, raden::util::RandomEngine& rng, const auto& input_var_refs,
                      const auto& output_var_refs, const auto&) -> bool {
                      const std::optional<Key> key = DrawMemberKey<Key>(var_accessor, rng, std::get<0>(input_var_refs));
                      if (!key.has_value()) return false;
                      const SequenceMemberEntry<T>& entry = (*entries)[*key];
                      const auto& [seq_refs] = output_var_refs;
                      return DriveSequenceErase<Accept>(var_accessor, rng, DropFront<1>(input_var_refs), seq_refs[*key],
                                                        entry.ctx, entry.rules, pred);
                  });
}

template <raden::util::StrongIdType Key, raden::util::StrongIdType T, class Accept, class TStorage>
void RegisterSequenceGroupMove(Model& model, const SequenceArrayContext<Key, T, TStorage>& array,
                               const SequenceReplaceMoveSpec<Accept>& move) {
    if (!detail::ShouldRegisterMove(move.weight)) return;
    const std::optional<Var<Set<Key>>> population = DrawableMemberKeys(model, array, ReplaceableMemberBound<T>, true);
    if (!population.has_value()) return;

    model.AddMove(detail::LibraryLabel("sequence_replace_move"), move.weight, Track(array.dynamic_vars),
                  ConcatPeek(Peek(*population), move.accept.peek), Out(array.vars), Work(array.scratch),

                  [entries = array.entries, pred = move.accept.pred](
                      VarAccessor& var_accessor, raden::util::RandomEngine& rng, const auto& input_var_refs,
                      const auto& output_var_refs, const auto& work_refs) -> bool {
                      const std::optional<Key> key = DrawMemberKey<Key>(var_accessor, rng, std::get<1>(input_var_refs));
                      if (!key.has_value()) return false;
                      const SequenceMemberEntry<T>& entry = (*entries)[*key];
                      const auto& [seq_refs] = output_var_refs;
                      return DriveSequenceReplace<Accept>(
                          var_accessor, rng, DropFront<2>(input_var_refs),
                          MemberCandidates(var_accessor, std::get<0>(input_var_refs), entry), seq_refs[*key],
                          std::get<0>(work_refs), entry.ctx, entry.rules, pred);
                  });
}

template <raden::util::StrongIdType T, class TStorage>
struct SequenceSwapSide {
    const Sequence<T, TStorage>* seq;
    const Set<T>* candidates;
    std::size_t fixed_prefix_len;
};

template <raden::util::StrongIdType T, class TStorage>
bool CanMoveAcross(const T elem, const SequenceSwapSide<T, TStorage>& to) {
    return !to.seq->contains(elem) && (to.candidates == nullptr || to.candidates->contains(elem));
}

template <raden::util::StrongIdType T, class TStorage>
std::size_t CountMovableAcross(const SequenceSwapSide<T, TStorage>& from, const SequenceSwapSide<T, TStorage>& to) {
    std::size_t count = 0;
    for (std::size_t pos = from.fixed_prefix_len; pos < from.seq->size(); ++pos) {
        if (CanMoveAcross((*from.seq)[pos], to)) ++count;
    }
    return count;
}

template <raden::util::StrongIdType T, class TStorage>
std::size_t NthMovableAcross(const SequenceSwapSide<T, TStorage>& from, const SequenceSwapSide<T, TStorage>& to,
                             std::size_t index) noexcept(!raden::kIsDebug) {
    for (std::size_t pos = from.fixed_prefix_len; pos < from.seq->size(); ++pos) {
        if (!CanMoveAcross((*from.seq)[pos], to)) continue;
        if (index == 0) return pos;
        --index;
    }
    if constexpr (raden::kIsDebug) {
        throw raden::util::Exception("移せる要素の順位が選出可能数を超えています。");
    }
    return from.fixed_prefix_len;
}

template <class Accept, raden::util::StrongIdType Key, raden::util::StrongIdType T, class PeekRefs,
          class SeqRefs, class DynamicRefs, class Pred>
bool DriveSequenceArraySwap(VarAccessor& var_accessor, raden::util::RandomEngine& rng, const PeekRefs& peek_refs,
                            const Set<Key>& keys, const SeqRefs& seq_refs, const DynamicRefs& dynamic_refs,
                            const WorkRef<OrderRepairScratch<T>>& scratch_ref,
                            const raden::util::IdVector<Key, SequenceMemberEntry<T>>& entries, const Pred& pred) {
    if (keys.size() < 2) return false;
    OrderedRepairScratch<T>& sc = detail::OrderRepairScratchAccess::Get(var_accessor.MutateValue(scratch_ref));

    constexpr std::size_t kAttempts = AttemptsFor<Accept>(true);
    for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
        const auto [i, j] = rng.DrawTwoDistinctInts<std::size_t>(0, keys.size() - 1);
        const Key key1 = keys[i];
        const Key key2 = keys[j];
        const SequenceMemberEntry<T>& entry1 = entries[key1];
        const SequenceMemberEntry<T>& entry2 = entries[key2];
        const auto& seq1 = var_accessor.GetValue(seq_refs[key1]);
        const auto& seq2 = var_accessor.GetValue(seq_refs[key2]);
        using Side = SequenceSwapSide<T, typename OrderedStorageOf<std::remove_cvref_t<decltype(seq1)>>::type>;
        const Side side1{&seq1, MemberCandidates(var_accessor, dynamic_refs, entry1), entry1.rules.fixed_prefix_len};
        const Side side2{&seq2, MemberCandidates(var_accessor, dynamic_refs, entry2), entry2.rules.fixed_prefix_len};
        AuditFeasibleOnDrive(seq1, entry1.ctx, "sequence_swap_move");
        AuditFeasibleOnDrive(seq2, entry2.ctx, "sequence_swap_move");

        const std::size_t count1 = CountMovableAcross(side1, side2);
        if (count1 == 0) continue;
        const std::size_t count2 = CountMovableAcross(side2, side1);
        if (count2 == 0) continue;
        const std::size_t pos1 = NthMovableAcross(side1, side2, rng.DrawInt<std::size_t>(0, count1 - 1));
        const std::size_t pos2 = NthMovableAcross(side2, side1, rng.DrawInt<std::size_t>(0, count2 - 1));
        const T elem1 = seq1[pos1];
        const T elem2 = seq2[pos2];
        const std::size_t placed1 =
            SwapPlacement(rng, seq1, *entry1.ctx.relations, sc, elem2, side1.fixed_prefix_len, pos1, elem1);
        const std::size_t placed2 =
            SwapPlacement(rng, seq2, *entry2.ctx.relations, sc, elem1, side2.fixed_prefix_len, pos2, elem2);
        if constexpr (!IsAcceptAllV<Accept>) {
            if (!pred(var_accessor, rng, peek_refs, key1, seq1, elem1, placed1, key2, seq2, elem2, placed2)) continue;
        }

        const std::pair<std::size_t, T> erased1[] = {{pos1, elem1}};
        const std::pair<std::size_t, T> inserted1[] = {{placed1, elem2}};
        const std::pair<std::size_t, T> erased2[] = {{pos2, elem2}};
        const std::pair<std::size_t, T> inserted2[] = {{placed2, elem1}};
        var_accessor.MutateValue(seq_refs[key1]).EraseInsert(erased1, inserted1);
        var_accessor.MutateValue(seq_refs[key2]).EraseInsert(erased2, inserted2);
        return true;
    }
    return false;
}

template <raden::util::StrongIdType Key, raden::util::StrongIdType T, class Accept, class TStorage>
void RegisterSequenceGroupMove(Model& model, const SequenceArrayContext<Key, T, TStorage>& array,
                               const SequenceSwapMoveSpec<Accept>& move) {
    if (!detail::ShouldRegisterMove(move.weight) || !CanSwapInSequenceArray(array.is_movable, *array.entries)) return;
    const std::optional<Var<Set<Key>>> population = DrawableMemberKeys(model, array, ReplaceableMemberBound<T>, true);

    model.AddMove(detail::LibraryLabel("sequence_swap_move"), move.weight, Track(array.dynamic_vars),
                  ConcatPeek(Peek(*population), move.accept.peek), Out(array.vars), Work(array.scratch),

                  [entries = array.entries, pred = move.accept.pred](
                      VarAccessor& var_accessor, raden::util::RandomEngine& rng, const auto& input_var_refs,
                      const auto& output_var_refs, const auto& work_refs) -> bool {
                      const auto& [seq_refs] = output_var_refs;
                      return DriveSequenceArraySwap<Accept>(var_accessor, rng, DropFront<2>(input_var_refs),
                                                            var_accessor.GetValue(std::get<1>(input_var_refs)),
                                                            seq_refs, std::get<0>(input_var_refs),
                                                            std::get<0>(work_refs), *entries, pred);
                  });
}

template <raden::util::StrongIdType Key, raden::util::StrongIdType T, class M, class TStorage>
void ApplySequenceArrayMove(Model& model, const SequenceArrayContext<Key, T, TStorage>& array, const M& move) {
    if constexpr (kIsMoveOf<M, OrderedMoveKind>) {
        RegisterOrderedGroupReorder(model, array, move);
    } else {
        static_assert(kIsMoveOf<M, SequenceMoveKind> || kIsMoveOf<M, SequenceArrayMoveKind>,
                      "列の決定変数には順序コンテナ共通の操作記述子か、列の操作記述子のみ指定できます。");
        RegisterSequenceGroupMove(model, array, move);
    }
}

template <raden::util::StrongIdType Key, raden::util::StrongIdType T, class... M, class TStorage>
void ApplySequenceArrayMoves(Model& model, const SequenceArrayContext<Key, T, TStorage>& array,
                             const MoveSpec<M...>& moves) {
    std::apply([&](const M&... move) { (ApplySequenceArrayMove(model, array, move), ...); }, moves.tuple_);
}

}  // namespace detail

/**
 * @brief 宣言済みの列変数へ操作を張る。
 * @note 契約は登録時に変数の初期値へ当てる。初期値を契約へ直すことはしない。
 * @note 動的候補集合の変数には、候補集合の変化へ列を追随させる追随ノード (契約の追随の仕方に従い修復または選択) を
 *   冪等に張る。追随は操作の有無・重みによらない。
 * @post 並べ替えの操作は、契約の長さの上限から固定接頭辞長を引いた可動域が操作に足りない場合、または
 *   契約の上で長さもメンバーも変わり得ず (動的候補集合が無く、挿入・削除・差し替えのどれも契約の上で成り立ち得ない)、
 *   前後関係が在籍要素の並びを一意に確定させる場合は登録しない。
 * @post 操作を張らないのは、各記述子の @post が挙げる、契約だけで必ず失敗すると分かる場合に限る。同じ列へ張る
 *   他の操作 (独自の操作ノードを含む) の有無と登録時点の長さでは決めない (長さが上限に達した列に挿入だけを張っても
 *   挿入は張られ、毎回スキップする。登録時点の長さが 1 の列に並べ替えだけを張っても、契約の長さの上限が足りれば
 *   並べ替えは張られ、列を伸ばす独自の操作が無ければ毎回スキップする)。
 * @throws raden::util::Exception moves の記述子の weight が負・NaN・±Inf の場合 (登録時、常時検査)。
 * @throws raden::util::Exception rules の定数の欄 (候補集合) が未発行か、model 以外のモデルで発行された場合
 * (登録時)。
 * @throws raden::util::Exception T のキー空間が未宣言または空の場合、前後関係が model 以外のモデルのキー空間から
 *   構築されている場合、契約の解決に失敗した場合、可動要素または不在の要素
 *   から固定接頭辞の要素への前後関係がある場合、固定接頭辞の並びが前後関係と両立しない場合、または初期値が契約
 *   (前後関係を含む) を満たさない場合。
 * @throws raden::util::Exception 候補集合が派生変数のとき、初期伝播の完了時 (初期解が制約を満たすときに限る)
 *   に、候補集合が空か要素のキー空間の外の要素を含む場合、または初期値の固定接頭辞の外の要素が候補集合の外にある
 *   場合。
 * @complexity O(N log N + E + 契約の解決) (N はキー空間のサイズ、E は前後関係の辺数)。
 * @note 契約の照合と追随ノードの登録は moves が空でも行う。
 * @note 同じ変数へは 1 度だけ呼ぶ (複数回の呼び出しは非推奨)。2 度目以降の呼び出しは追随ノードを張らず、
 *   最初の呼び出しのものを使う。
 * @note Debug では、長さの範囲と候補との包含を Move の契約 "sequence_moves"
 *   (`Model::AddMoveContract`) として張る。同じ変数を書く別の Move が契約を破れば、その手の後で
 *   破った Move を名指して送出する。
 */
template <class T, MoveSpecType MovesT = StandardOrderedMoveSpec, class TStorage>
void AddSequenceMoves(Model& model, const Var<Sequence<T, TStorage>> var, const SequenceMoveRules<T>& rules = {},
                      const MovesT& moves = StandardOrderedMoves()) {
    const detail::ResolvedSequenceRules<T> resolved = detail::ResolveSequenceRules(model, var, rules, true);
    detail::OrderedMoveContext<T> ctx = detail::PrepareSequenceMember(
        model, var, rules, resolved, detail::RelationsOrEmpty(model, rules.relations), true);
    ctx.scratch = model.AddWork<OrderRepairScratch<T>>(
        detail::OrderRepairScratchAccess::Wrap(detail::BuildInitScratch(*ctx.relations)));
    detail::ApplySequenceMoves(model, var, ctx, resolved, moves);
}

/**
 * @brief 宣言済みの列変数配列へ群の操作を張る。キーごとに独立した列の決定を束ねる。
 * @note 同じ要素が複数のメンバーに並んでよい。メンバー間で要素を移す操作は交換 (SequenceSwapMove) だけ。
 *   契約の検査と追随ノードの登録はメンバーごとに単一版と同じ。追随ノードは可動メンバーにだけ張る。初期値が契約を
 *   満たさないメンバーがあれば、可動か固定かによらず送出する。
 * @note 操作ノードは記述子 1 つにつき束全体へ 1 つ張られ、駆動時に、その操作が成り立つ長さのメンバーを一様に引いて
 *   から、そのメンバーの契約で単一版と同じ操作をする。moves の weight はそのまま束の重みになり、束の選出頻度は
 *   メンバー数に依存しない。固定キーと、その操作にとって契約の上で縮退しているメンバーは抽選に入らない。
 * @post ある操作の抽選対象が空なら、その群ノードだけ登録しない。空の配列には何も登録しない。並べ替えの操作の
 *   抽選対象は単一版の登録ゲートでメンバーごとに決める。
 * @throws raden::util::Exception moves の記述子の weight が負・NaN・±Inf の場合 (登録時、常時検査)。
 * @throws raden::util::Exception rules の定数の欄 (fixed_keys・候補集合) が未発行か、model
 * 以外のモデルで発行された場合 (登録時)。
 * @throws raden::util::Exception vars の発行元が model と違う場合 (未発行の配列を含む)、rules.members が空でなく
 *   vars と要素数が一致しない場合、
 *   rules.fixed_keys がメンバーの範囲外のキーを含む場合、vars が空でなく要素 ID 型 T のキー空間が model に未宣言の
 *   場合、メンバーの初期値が契約を満たさない場合、または各メンバーの契約の解決に失敗した場合 (単一版に準ずる)。
 * @throws raden::util::Exception 候補集合が派生変数のメンバーについて、単一版と同じく初期伝播の完了時に
 *   照合し、満たさなければ送出する (固定メンバーを含む)。
 * @complexity O(メンバー数 × (N + 契約の解決)) (N は要素のキー空間のサイズ)。
 * @note 契約の照合と追随ノードの登録は moves が空でも行う。
 * @note 同じ変数へは 1 度だけ呼ぶ (複数回の呼び出しは非推奨)。2 度目以降の呼び出しは追随ノードを張らず、
 *   最初の呼び出しのものを使う。
 * @note Debug では、可動メンバーごとに、長さの範囲と候補との包含を Move の契約 "sequence_moves"
 *   (`Model::AddMoveContract`) として張る。同じ変数を書く別の Move が契約を破れば、その手の後で
 *   破った Move を名指して送出する。
 */
template <raden::util::StrongIdType Key, raden::util::StrongIdType T,
          MoveSpecType MovesT = StandardOrderedMoveSpec, class TStorage>
void AddSequenceMoves(Model& model, const VarArray<Key, Sequence<T, TStorage>>& vars,
                      const SequenceArrayMoveRules<Key, T>& rules = {}, const MovesT& moves = StandardOrderedMoves()) {
    model.CheckHandleModelId(vars);
    const bool all_default = rules.members.empty();
    if (!all_default && vars.size() != rules.members.size()) [[unlikely]] {
        throw raden::util::Exception(
            "列変数と契約のメンバー数が一致しません (全メンバーを契約無しにするなら members を空にする)。変数=" +
            std::to_string(vars.size()) + " 契約=" + std::to_string(rules.members.size()));
    }

    detail::SequenceArrayContext<Key, T, TStorage> array;
    array.vars = detail::VarsOf(vars);
    array.is_movable = detail::MakeMovableFlags(model.GetModelId(), rules.fixed_keys, vars.size(),
                                                detail::FirstMemberLabel(model, vars));
    detail::CheckMoveSpecWeights(moves);
    if (vars.empty()) return;

    const SequenceMoveRules<T> default_rules{};
    std::optional<OrderRelations<T>> no_relations;
    raden::util::IdVector<Key, detail::SequenceMemberEntry<T>> entries;
    entries.reserve(vars.size());
    for (const auto key : vars.GetKeys()) {
        const SequenceMoveRules<T>& member_rules = all_default ? default_rules : rules.members[key];
        const bool movable = array.is_movable[key];
        detail::SequenceMemberEntry<T> entry;
        entry.rules = detail::ResolveSequenceRules(model, vars[key], member_rules, movable);
        if (!member_rules.relations.has_value() && !no_relations.has_value()) {
            no_relations.emplace(model.GetKeySpace<T>());
        }
        entry.ctx = detail::PrepareSequenceMember(
            model, vars[key], member_rules, entry.rules,
            member_rules.relations.has_value() ? *member_rules.relations : *no_relations, movable);
        if (movable && entry.rules.candidates_var.has_value()) {
            entry.dynamic_index = array.dynamic_vars.size();
            array.dynamic_vars.push_back(*entry.rules.candidates_var);
        }
        entries.push_back(std::move(entry));
    }

    const detail::OrderRelationsState<T>* scratch_basis = entries[Key::FromIndex(0)].ctx.relations.get();
    for (const detail::SequenceMemberEntry<T>& entry : entries) {
        if (entry.ctx.relations->is_dependency) scratch_basis = entry.ctx.relations.get();
    }
    array.scratch = model.AddWork<OrderRepairScratch<T>>(
        detail::OrderRepairScratchAccess::Wrap(detail::BuildInitScratch(*scratch_basis)));
    for (detail::SequenceMemberEntry<T>& entry : entries) entry.ctx.scratch = array.scratch;
    array.entries =
        std::make_shared<const raden::util::IdVector<Key, detail::SequenceMemberEntry<T>>>(std::move(entries));

    detail::ApplySequenceArrayMoves(model, array, moves);
}

}  // namespace raden::cbls

#endif  // RADEN_CBLS_SEQUENCE_MOVE_H
