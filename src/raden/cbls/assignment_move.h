#ifndef RADEN_CBLS_ASSIGNMENT_MOVE_H
#define RADEN_CBLS_ASSIGNMENT_MOVE_H

#include <algorithm>
#include <cstddef>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

#include "raden/cbls/assignment_move_rules.h"
#include "raden/cbls/assignment_value.h"
#include "raden/cbls/decision_spec.h"
#include "raden/cbls/definition.h"
#include "raden/cbls/detail/initial_value_violation.h"
#include "raden/cbls/key_space.h"
#include "raden/cbls/model.h"
#include "raden/cbls/move_accept.h"
#include "raden/cbls/move_spec.h"
#include "raden/cbls/set.h"
#include "raden/cbls/tuning.h"
#include "raden/cbls/var.h"
#include "raden/cbls/var_accessor.h"
#include "raden/cbls/var_impl.h"
#include "raden/cbls/var_ref.h"
#include "raden/cbls/work_handle.h"
#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/func.h"
#include "raden/util/hash.h"
#include "raden/util/id_vector.h"
#include "raden/util/random.h"
#include "raden/util/strong_id.h"
#include "raden/util/traits.h"
#include "raden/util/variant_visitor.h"

namespace raden::cbls {

namespace detail {

template <raden::util::StrongIdType T>
T DrawFromSpace(raden::util::RandomEngine& rng, const std::size_t space_size, const T old_value) {
    return T::FromIndex(rng.DrawIndexExcluding(space_size, old_value.ToIndex()));
}

struct CandidateRange {
    std::size_t draw_count = 0;
    std::size_t skipped_rank = 0;
    bool skips = false;
};

template <raden::util::StrongIdType T>
CandidateRange MakeCandidateRange(const Set<T>& candidates, const T old_value) {
    const std::size_t count = candidates.size();
    if (count == 0) return {};

    const auto it = std::lower_bound(candidates.begin(), candidates.end(), old_value);
    if (it == candidates.end() || *it != old_value) return {count, 0, false};

    if (count == 1) return {};
    return {count - 1, static_cast<std::size_t>(it - candidates.begin()), true};
}

template <raden::util::StrongIdType T>
T DrawFromCandidateRange(raden::util::RandomEngine& rng, const Set<T>& candidates, const CandidateRange& range) {
    const std::size_t rank = range.skips ? rng.DrawIndexExcluding(range.draw_count + 1, range.skipped_rank)
                                         : rng.DrawInt<std::size_t>(0, range.draw_count - 1);
    return candidates[rank];
}

template <raden::util::StrongIdType T>
std::optional<T> SelectDifferentValueInCandidates(raden::util::RandomEngine& rng, const Set<T>& candidates,
                                                  const T old_value) {
    const CandidateRange range = MakeCandidateRange(candidates, old_value);
    if (range.draw_count == 0) return std::nullopt;
    return DrawFromCandidateRange(rng, candidates, range);
}

template <class A>
inline constexpr bool kIsOptionalAssignment = raden::util::IsOptionalV<A>;

struct OptionalStateRange {
    CandidateRange values;
    bool includes_unassigned = false;

    [[nodiscard]] std::size_t Count() const noexcept { return values.draw_count + (includes_unassigned ? 1 : 0); }
};

template <raden::util::StrongIdType U>
OptionalStateRange MakeOptionalStateRange(const Set<U>* candidates, const std::size_t value_space_size,
                                          const std::optional<U>& old_value, const bool allow_unassigned) {
    OptionalStateRange range;
    range.includes_unassigned = allow_unassigned && old_value.has_value();
    if (!old_value.has_value()) {
        range.values = {candidates ? candidates->size() : value_space_size, 0, false};
    } else if (candidates) {
        range.values = MakeCandidateRange(*candidates, *old_value);
    } else if (value_space_size >= 2) {
        range.values = {value_space_size - 1, old_value->ToIndex(), true};
    }
    return range;
}

template <raden::util::StrongIdType U>
std::optional<U> DrawOptionalState(raden::util::RandomEngine& rng, const Set<U>* candidates,
                                   const OptionalStateRange& range) {
    const std::size_t drawn = rng.DrawInt<std::size_t>(0, range.Count() - 1);
    if (drawn == range.values.draw_count) return std::nullopt;
    const std::size_t rank = (range.values.skips && drawn >= range.values.skipped_rank) ? drawn + 1 : drawn;
    return candidates ? (*candidates)[rank] : U::FromIndex(rank);
}

template <raden::util::StrongIdType U>
bool AdmitsOptionalValue(const std::optional<U>& value, const Set<U>* candidates, const bool allow_unassigned) {
    if (!value.has_value()) return allow_unassigned;
    return candidates == nullptr || candidates->contains(*value);
}

template <ManyToOneAssignmentValue A>
void AddAssignmentCandidatesRepair(Model& model, const Var<A> assignment_var,
                                   const Var<Set<AssignmentGroup<A>>> candidates_var, const bool allow_unassigned) {
    using U = AssignmentGroup<A>;
    model.GetOrAddRepair(
        detail::LibraryLabel("repair"), In(candidates_var), Out(assignment_var), Work(),

        [allow_unassigned](VarAccessor& var_accessor, raden::util::RandomEngine& rng, const auto& input_var_refs,
                           const auto& output_var_refs, const auto&) -> bool {
            const auto& [candidates_ref] = input_var_refs;
            const auto& [assignment_ref] = output_var_refs;

            const Set<U>& candidates = var_accessor.GetValue(candidates_ref);
            if constexpr (kIsOptionalAssignment<A>) {
                const A old_value = var_accessor.GetValue(assignment_ref);
                if (AdmitsOptionalValue(old_value, &candidates, allow_unassigned)) return true;

                const OptionalStateRange range =
                    MakeOptionalStateRange(&candidates, candidates.size(), old_value, allow_unassigned);
                if (range.Count() == 0) return false;
                var_accessor.SetValue(assignment_ref, DrawOptionalState(rng, &candidates, range));
                return true;
            } else {
                const A old_value = var_accessor.GetValue(assignment_ref);
                if (candidates.contains(old_value)) return true;

                const std::optional<A> new_value = SelectDifferentValueInCandidates(rng, candidates, old_value);
                if (!new_value.has_value()) return false;

                var_accessor.SetValue(assignment_ref, *new_value);
                return true;
            }
        });
}

template <ManyToOneAssignmentValue A>
void AddAssignmentCandidatesChoice(Model& model, const Var<A> assignment_var,
                                   const Var<Set<AssignmentGroup<A>>> candidates_var, const std::size_t max_attempts,
                                   const bool allow_unassigned) {
    using U = AssignmentGroup<A>;
    if (model.HasChoice(assignment_var)) return;

    const WorkHandle<std::vector<A>> order_handle = model.AddWork<std::vector<A>>();
    model.AddChoice(
        detail::LibraryLabel("choice"), In(candidates_var), Out(assignment_var), Work(order_handle),

        [max_attempts, allow_unassigned](VarAccessor& var_accessor, raden::util::RandomEngine& rng,
                                         const auto& input_var_refs, const auto& output_var_refs, const auto& work_refs,
                                         const std::size_t attempt) -> ChoiceAttemptResult {
            const auto& [candidates_ref] = input_var_refs;
            const auto& [assignment_ref] = output_var_refs;
            const auto& [order_ref] = work_refs;

            const A old_value = var_accessor.GetValue(assignment_ref);
            std::vector<A>& order = var_accessor.MutateValue(order_ref);
            if (attempt == 0) {
                const Set<U>& candidates = var_accessor.GetValue(candidates_ref);
                order.assign(candidates.begin(), candidates.end());
                if constexpr (kIsOptionalAssignment<A>) {
                    if (allow_unassigned) order.push_back(std::nullopt);
                }
                const auto it = std::find(order.begin(), order.end(), old_value);
                if (it != order.end()) std::iter_swap(order.begin(), it);
            }
            if (attempt >= order.size() || attempt >= max_attempts) return ChoiceAttemptResult::Exhausted;

            const bool is_last = (attempt + 1 >= order.size()) || (attempt + 1 >= max_attempts);
            const ChoiceAttemptResult applied =
                is_last ? ChoiceAttemptResult::AppliedAndExhausted : ChoiceAttemptResult::Applied;

            if (attempt == 0 && order.front() == old_value) return applied;

            const std::size_t pick = rng.DrawInt<std::size_t>(attempt, order.size() - 1);
            std::swap(order[attempt], order[pick]);
            var_accessor.SetValue(assignment_ref, order[attempt]);
            return applied;
        });
}

template <ManyToOneAssignmentValue A>
void AddAssignmentCandidatesFollower(Model& model, const Var<A> assignment_var,
                                     const Var<Set<AssignmentGroup<A>>> candidates_var,
                                     const CandidateFollow& candidate_follow, const bool allow_unassigned) {
    raden::util::VisitVariant(
        candidate_follow,
        [&](DrawFollow) { AddAssignmentCandidatesRepair(model, assignment_var, candidates_var, allow_unassigned); },
        [&](const ScanFollow& scan) {
            AddAssignmentCandidatesChoice(model, assignment_var, candidates_var, scan.max_attempts, allow_unassigned);
        });
}

template <raden::util::StrongIdType T>
KeySpace<T> GetValueSpaceForAssignmentRules(const Model& model) {
    const KeySpace<T> value_space = model.GetKeySpace<T>();
    if (value_space.empty()) [[unlikely]] {
        throw raden::util::Exception("割当値のキー空間が空です。選出できる値が存在しません。");
    }
    return value_space;
}

template <raden::util::StrongIdType T>
void ThrowIfCandidatesOutOfValueSpace(const Set<T>& candidates, const KeySpace<T>& value_space,
                                      const std::string& var_name) {
    if (!candidates.empty() && !value_space.contains(candidates.back())) [[unlikely]] {
        throw raden::util::Exception("候補集合がキー空間外の値を含みます。var_name = " + var_name +
                                         " value = " + candidates.back().ToString());
    }
}

template <ManyToOneAssignmentValue A>
void AddDeferredAssignmentCandidatesCheck(Model& model, const Var<A> assignment_var,
                                          const Var<Set<AssignmentGroup<A>>> candidates_var,
                                          const KeySpace<AssignmentGroup<A>>& value_space, const std::string& var_name,
                                          const bool allow_unassigned, const bool movable) {
    using U = AssignmentGroup<A>;
    const A initial = detail::MoveOutputAccess::InitialValue(model, assignment_var);
    model.AddInitialPropagationHook(
        [candidates_var, value_space, var_name, allow_unassigned, movable, initial](const Model& propagated) {
            const Set<U>& candidates = propagated.GetValue(candidates_var);
            if (candidates.empty() && !allow_unassigned) [[unlikely]] {
                throw raden::util::Exception("初期伝播後の候補集合が空です。var_name = " + var_name);
            }
            ThrowIfCandidatesOutOfValueSpace(candidates, value_space, var_name);
            const auto admits = [&](const A& value) {
                if constexpr (kIsOptionalAssignment<A>) {
                    return AdmitsOptionalValue(value, &candidates, allow_unassigned);
                } else {
                    return candidates.contains(value);
                }
            };
            if (!admits(initial)) {
                ThrowIfInitialValueViolatesRules(
                    movable, var_name,
                    "初期値 " + raden::util::ToString(initial) + " が初期伝播後の候補集合に含まれません。");
            }
        });
}

template <raden::util::StrongIdType T>
std::string DescribeCandidatesViolation(const T value, const Set<T>* candidates) {
    if (candidates == nullptr || candidates->contains(value)) return {};
    return "値 " + value.ToString() + " が候補集合に含まれません。";
}

template <raden::util::StrongIdType U>
std::string DescribeCandidatesViolation(const std::optional<U>& value, const Set<U>* candidates,
                                        const bool allow_unassigned) {
    if (AdmitsOptionalValue(value, candidates, allow_unassigned)) return {};
    if (!value.has_value()) return "未割当を許さない契約で、値が未割当です。";
    return DescribeCandidatesViolation(*value, candidates);
}

template <ManyToOneAssignmentValue A>
std::string DescribeAssignmentViolation(const A& value, const Set<AssignmentGroup<A>>* candidates,
                                        const bool allow_unassigned) {
    if constexpr (kIsOptionalAssignment<A>) {
        return DescribeCandidatesViolation(value, candidates, allow_unassigned);
    } else {
        return DescribeCandidatesViolation(value, candidates);
    }
}

template <ManyToOneAssignmentValue A>
void AddManyToOneRulesContract(Model& model, const Var<A> assignment_var,
                               const ResolvedManyToOneAssignmentRules<AssignmentGroup<A>>& rules) {
    const bool allow_unassigned = rules.allow_unassigned;
    if (rules.candidates_var.has_value()) {
        model.AddMoveContract(detail::LibraryLabel("many_to_one_assignment_moves"),
                              In(assignment_var, *rules.candidates_var),
                              [allow_unassigned](const VarAccessor& va, const auto& inputs) {
                                  const auto& [assignment_ref, candidates_ref] = inputs;
                                  return DescribeAssignmentViolation(va.GetValue(assignment_ref),
                                                                     &va.GetValue(candidates_ref), allow_unassigned);
                              });
        return;
    }
    model.AddMoveContract(detail::LibraryLabel("many_to_one_assignment_moves"), In(assignment_var),
                          [allow_unassigned, candidates = rules.candidates](const VarAccessor& va, const auto& inputs) {
                              const auto& [assignment_ref] = inputs;
                              return DescribeAssignmentViolation(va.GetValue(assignment_ref), candidates.get(),
                                                                 allow_unassigned);
                          });
}

template <raden::util::StrongIdType Key, raden::util::StrongIdType Value>
void AddOneToOneRulesContract(Model& model, const raden::util::IdVector<Key, Var<Value>>& assignment_vars,
                              const std::size_t value_space_size) {
    model.AddMoveContract(detail::LibraryLabel("one_to_one_assignment_moves"), In(assignment_vars),
                          [value_space_size](const VarAccessor& va, const auto& inputs) -> std::string {
                              const auto& [assignment_refs] = inputs;
                              raden::util::IdVector<Value, bool> seen(value_space_size, false);
                              for (const auto key : assignment_refs.GetKeys()) {
                                  const Value value = va.GetValue(assignment_refs[key]);
                                  if (seen[value]) {
                                      return "値 " + value.ToString() + " を複数のキーが持っています (全単射でない)。";
                                  }
                                  seen[value] = true;
                              }
                              return {};
                          });
}

}  // namespace detail

/** @brief 多対一割当の操作種別。 */
struct ManyToOneAssignmentMoveKind {};

/**
 * @brief 多対一割当の配列にだけ張れる操作種別。複数のメンバーをまたいで書き換える操作の記述子が持つ。
 */
struct ManyToOneAssignmentArrayMoveKind {};

/** @brief 一対一割当の操作種別。 */
struct OneToOneAssignmentMoveKind {};

/**
 * @brief 多対一割当の再選出 (Redraw) 操作の記述子。
 * @tparam Accept AcceptSpec 型。
 */
template <class Accept>
struct ManyToOneRedrawMoveSpec {
    using Kind = ManyToOneAssignmentMoveKind;
    double weight;
    Accept accept;
};

/**
 * @brief 多対一割当の配列の交換 (Swap) 操作の記述子。
 * @tparam Accept AcceptSpec 型。
 */
template <class Accept>
struct ManyToOneSwapMoveSpec {
    using Kind = ManyToOneAssignmentArrayMoveKind;
    double weight;
    Accept accept;
};

/**
 * @brief 一対一割当のスワップ (Swap) 操作の記述子。
 * @tparam Accept AcceptSpec 型。
 */
template <class Accept>
struct OneToOneSwapMoveSpec {
    using Kind = OneToOneAssignmentMoveKind;
    double weight;
    Accept accept;
};

/**
 * @brief 多対一割当の再選出 (Redraw) 操作を記述する。
 *
 * 候補集合から現在値と異なる値を一様に 1 つ選び、割当変数へ設定する。未割当を取りうる割当
 * (`std::optional<U>`) では、契約が許すなら未割当も選出する状態の 1 つになる。
 * @tparam Accept AcceptSpec 型。
 * @param weight 操作選択重み。0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 採用可否述語。既定はフィルタなし。述語は
 *        `bool(const VarAccessor&, raden::util::RandomEngine& rng, const auto& peek_refs, T old_value,
 *        T new_value)` を満たすこと (T は割当変数の値型)。old_value は操作適用前の値。
 * @return 生成された記述子。
 * @post 静的な候補集合で状態数 (候補数 + 未割当を許すなら 1) が 1 以下の場合は操作を張らない。動的候補集合では
 *       宣言時点の候補数で可否を判定しない。
 * @post 選べる候補が無い場合、または述語が規定回数内に選出を採用しなかった場合に操作をスキップする
 *       (false 返却)。
 * @post 配列版では、引いたメンバーの動的候補が尽きていれば、述語が無くても規定回数まで別メンバーを
 *       引き直す。
 * @post 張られた操作は、現在の状態と異なる各状態 (候補値と、許すなら未割当) を等確率で選出する。
 * @complexity 張られた操作の 1 反復あたり、候補集合が値キー空間の全体なら O(1)、明示列挙または動的
 *             なら O(log m) (m は候補数)。想定規模は候補数 m = 1〜10⁵ (典型 10〜10²)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
ManyToOneRedrawMoveSpec<Accept> ManyToOneRedrawMove(const double weight, Accept accept = Accept{}) {
    return {weight, std::move(accept)};
}

/**
 * @brief 多対一割当の配列で、2 つのメンバーの値を交換する操作を記述する。
 *
 * 抽選対象のメンバーから相異なる 2 つを選び、その値を交換する。交換後に互いの候補集合の外へ出る対と、値が等しい対
 * (交換しても状態が変わらない) は棄却して引き直す。
 * 未割当を取りうる割当では、片方が未割当の対の交換は割当の移し替えになり、未割当を受け取る側の契約が未割当を
 * 許さない対も棄却する。
 * 2 つのメンバーをまたぐため配列版の登録にだけ指定でき、単一版の登録に渡すとコンパイル時に落ちる。
 * @tparam Accept AcceptSpec 型。
 * @param weight 操作選択重み。0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 採用可否述語。既定はフィルタなし。述語は `bool(const VarAccessor&,
 *        raden::util::RandomEngine& rng, const auto& peek_refs, Key key1, T value1, Key key2, T value2)` を
 *        満たすこと (T は割当変数の値型)。value1 / value2 は交換前の値であり、交換後は key1 が value2 を、key2 が
 *        value1 を持つ。key1 と key2 の順序に意味は無い。
 * @return 生成された記述子。
 * @post 抽選対象のメンバー (可動で、静的な候補集合なら状態数が 2 以上) が 2 つ未満の場合は操作を張らない。
 * @post 張られた操作は、抽選対象のメンバーの順序なし対のうち交換できるもの (値が異なり、交換後も双方の
 *       契約に収まる) を等確率で選出する。
 * @post 交換できる対を引けない場合、または述語が採用しない場合は、規定回数まで引き直したうえで操作を
 *       スキップする (false 返却)。引き直しの回数は棄却の理由によらず共有する。
 * @complexity 張られた操作の 1 反復あたり、候補集合が値キー空間の全体なら O(1)、明示列挙または動的
 *             なら O(log m) (m は候補数)。想定規模は候補数 m = 1〜10⁵ (典型 10〜10²)。
 * @note 標準ミックスには含まれない。値ごとの割当数に制約 (容量など) がある割当で、Moves() に
 *   明示して張る。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
ManyToOneSwapMoveSpec<Accept> ManyToOneSwapMove(const double weight, Accept accept = Accept{}) {
    return {weight, std::move(accept)};
}

/**
 * @brief 一対一割当 (全単射) のスワップ操作を記述する。
 *
 * 契約の可動キーからランダムな 2
 * つを選び、その値を交換する。固定キーは選出母集団に入らないため、その値は探索を通じて変わらない。
 * @tparam Accept AcceptSpec 型。
 * @param weight 操作選択重み。0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 採用可否述語。既定はフィルタなし。述語は
 *        `bool(const VarAccessor&, raden::util::RandomEngine& rng, const auto& peek_refs, Key key1, Value value1,
 *        Key key2, Value value2)` を満たすこと。value1 / value2 は交換前の値であり、交換後は
 *        key1 が value2 を、key2 が value1 を持つ。
 * @return 生成された記述子。
 * @post 可動キーが 2 つ未満の場合は操作を張らない。
 * @post 張られた操作は、相異なる可動キーの順序なし対を等確率で選出する。
 * @post 述語が規定回数内に選出を採用しなかった場合に操作をスキップする (false 返却)。
 * @complexity 張られた操作の 1 反復あたり O(1)。想定規模はキー数 N = 10〜10⁵ (典型 10³)。
 * @note 固定キーの除外は契約が担う。述語で固定キーを棄却すると引き直しが発生し、固定率が高いほど
 *   受理率が落ちる。述語には選出内容に依存する条件だけを置くこと。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
OneToOneSwapMoveSpec<Accept> OneToOneSwapMove(const double weight, Accept accept = Accept{}) {
    return {weight, std::move(accept)};
}

/** @brief 多対一割当の標準ミックス (Redraw) の型。生成関数の既定引数に用いる。 */
using StandardManyToOneAssignmentMoveSpec = MoveSpec<ManyToOneRedrawMoveSpec<AcceptSpec<detail::AcceptAll>>>;

/** @brief 一対一割当の標準ミックス (Swap) の型。生成関数の既定引数に用いる。 */
using StandardOneToOneAssignmentMoveSpec = MoveSpec<OneToOneSwapMoveSpec<AcceptSpec<detail::AcceptAll>>>;

/**
 * @brief 多対一割当の標準ミックス (Redraw) を指定した合計重みで記述する。
 *
 * 採用可否述語はなし。
 * 述語を渡す場合は Moves() に記述子を並べて指定する。
 * @param weight 束へ配る合計重み。既定は 1.0 で、他の束との相対的な選出頻度を変える場合にのみ指定する。
 * @return 記述子を並べた MoveSpec。
 */
inline StandardManyToOneAssignmentMoveSpec StandardManyToOneAssignmentMoves(const double weight = 1.0) {
    return Moves(ManyToOneRedrawMove(weight * kManyToOneStandardRedrawWeight));
}

/**
 * @brief 一対一割当の標準ミックス (Swap) を指定した合計重みで記述する。
 *
 * 採用可否述語はなし。
 * 述語を渡す場合は Moves() に記述子を並べて指定する。
 * @param weight 束へ配る合計重み。既定は 1.0 で、他の束との相対的な選出頻度を変える場合にのみ指定する。
 * @return 記述子を並べた MoveSpec。
 */
inline StandardOneToOneAssignmentMoveSpec StandardOneToOneAssignmentMoves(const double weight = 1.0) {
    return Moves(OneToOneSwapMove(weight * kOneToOneStandardSwapWeight));
}

namespace detail {

template <ManyToOneAssignmentValue A, class Accept>
void RegisterManyToOneRedrawMove(Model& model, const Var<A> assignment_var,
                                 const ResolvedManyToOneAssignmentRules<AssignmentGroup<A>>& rules, const double weight,
                                 Accept accept) {
    using U = AssignmentGroup<A>;
    if (!detail::ShouldRegisterMove(weight)) return;

    const std::size_t value_space_size = rules.value_space_size;
    const std::optional<Var<Set<U>>> candidates_var = rules.candidates_var;
    const std::shared_ptr<const Set<U>> static_candidates = rules.candidates;
    const bool allow_unassigned = rules.allow_unassigned;

    constexpr std::size_t kAttempts = AttemptsFor<Accept>();

    std::vector<Var<Set<U>>> dynamic_vars;
    if (candidates_var.has_value()) {
        dynamic_vars.push_back(*candidates_var);
    } else {
        const std::size_t candidate_count = static_candidates ? static_candidates->size() : value_space_size;
        if (candidate_count + (allow_unassigned ? 1 : 0) <= 1) return;
    }

    const auto move_fn = [value_space_size, static_candidates, allow_unassigned, pred = std::move(accept.pred)](
                             VarAccessor& var_accessor, raden::util::RandomEngine& rng, const auto& input_var_refs,
                             const auto& output_var_refs, const auto&) -> bool {
        const auto& dynamic_refs = std::get<0>(input_var_refs);
        const auto& [assignment_ref] = output_var_refs;
        const A old_value = var_accessor.GetValue(assignment_ref);
        const Set<U>* const candidates =
            dynamic_refs.empty() ? static_candidates.get() : &var_accessor.GetValue(dynamic_refs[0]);

        if constexpr (kIsOptionalAssignment<A>) {
            const OptionalStateRange range =
                MakeOptionalStateRange(candidates, value_space_size, old_value, allow_unassigned);
            if (range.Count() == 0) return false;
            for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
                const A new_value = DrawOptionalState(rng, candidates, range);
                if constexpr (!IsAcceptAllV<Accept>) {
                    if (!pred(var_accessor, rng, DropFront<1>(input_var_refs), old_value, new_value)) continue;
                }
                var_accessor.SetValue(assignment_ref, new_value);
                return true;
            }
            return false;
        } else {
            (void)allow_unassigned;

            CandidateRange range;
            if (candidates) {
                range = MakeCandidateRange(*candidates, old_value);
                if (range.draw_count == 0) return false;
            }

            for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
                const A new_value = candidates ? DrawFromCandidateRange(rng, *candidates, range)
                                               : DrawFromSpace<A>(rng, value_space_size, old_value);
                if constexpr (!IsAcceptAllV<Accept>) {
                    if (!pred(var_accessor, rng, DropFront<1>(input_var_refs), old_value, new_value)) continue;
                }
                var_accessor.SetValue(assignment_ref, new_value);
                return true;
            }
            return false;
        }
    };

    model.AddMove(detail::LibraryLabel("many_to_one_redraw_move"), weight, Track(std::move(dynamic_vars)), accept.peek,
                  Out(assignment_var), Work(), move_fn);
}

template <raden::util::StrongIdType Key, raden::util::StrongIdType Value, class Accept>
void RegisterOneToOneSwapMove(Model& model, const raden::util::IdVector<Key, Var<Value>>& assignments,
                              const ResolvedOneToOneAssignmentRules<Key>& rules, const double weight, Accept accept) {
    const std::size_t movable_key_count = rules.movable_key_count;
    const std::shared_ptr<const Set<Key>> movable_keys = rules.movable_keys;

    if (!detail::ShouldRegisterMove(weight) || movable_key_count < 2) return;

    constexpr std::size_t kAttempts = AttemptsFor<Accept>();

    model.AddMove(detail::LibraryLabel("one_to_one_swap_move"), weight, Track(), accept.peek, Out(assignments), Work(),

                  [movable_key_count, movable_keys, pred = std::move(accept.pred)](
                      VarAccessor& var_accessor, raden::util::RandomEngine& rng, const auto& input_var_refs,
                      const auto& output_var_refs, const auto&) -> bool {
                      const auto& [assign_refs] = output_var_refs;

                      for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
                          const auto [i, j] = rng.DrawTwoDistinctInts<std::size_t>(0, movable_key_count - 1);
                          const Key key1 = movable_keys ? (*movable_keys)[i] : Key::FromIndex(i);
                          const Key key2 = movable_keys ? (*movable_keys)[j] : Key::FromIndex(j);

                          const Value value1 = var_accessor.GetValue(assign_refs[key1]);
                          const Value value2 = var_accessor.GetValue(assign_refs[key2]);

                          if constexpr (!IsAcceptAllV<Accept>) {
                              if (!pred(var_accessor, rng, input_var_refs, key1, value1, key2, value2)) continue;
                          }

                          var_accessor.SetValue(assign_refs[key1], value2);
                          var_accessor.SetValue(assign_refs[key2], value1);
                          return true;
                      }
                      return false;
                  });
}

template <raden::util::StrongIdType Key, ManyToOneAssignmentValue A>
struct ManyToOneAssignmentArrayContext {
    raden::util::IdVector<Key, Var<A>> vars;
    raden::util::IdVector<Key, ResolvedManyToOneAssignmentRules<AssignmentGroup<A>>> resolved;
    raden::util::IdVector<Key, bool> is_movable;
};

inline constexpr std::size_t kNoDynamicCandidates = static_cast<std::size_t>(-1);

template <raden::util::StrongIdType Key, raden::util::StrongIdType T>
struct ManyToOneDrawableMember {
    Key key{};
    std::shared_ptr<const Set<T>> static_candidates;
    std::size_t dynamic_index = kNoDynamicCandidates;
    bool allow_unassigned = false;

    template <class DynamicRefs>
    const Set<T>* Candidates(const VarAccessor& var_accessor, const DynamicRefs& dynamic_refs) const {
        return dynamic_index != kNoDynamicCandidates ? &var_accessor.GetValue(dynamic_refs[dynamic_index])
                                                     : static_candidates.get();
    }
};

template <raden::util::StrongIdType Key, raden::util::StrongIdType T>
struct ManyToOneDrawableMembers {
    std::vector<ManyToOneDrawableMember<Key, T>> members;
    std::vector<Var<Set<T>>> dynamic_vars;
};

template <raden::util::StrongIdType Key, ManyToOneAssignmentValue A>
ManyToOneDrawableMembers<Key, AssignmentGroup<A>> CollectManyToOneDrawableMembers(
    const ManyToOneAssignmentArrayContext<Key, A>& array) {
    using U = AssignmentGroup<A>;
    ManyToOneDrawableMembers<Key, U> drawable;
    for (const auto key : array.vars.GetKeys()) {
        if (!array.is_movable[key]) continue;
        const ResolvedManyToOneAssignmentRules<U>& member = array.resolved[key];
        if (member.candidates_var.has_value()) {
            drawable.members.push_back({key, nullptr, drawable.dynamic_vars.size(), member.allow_unassigned});
            drawable.dynamic_vars.push_back(*member.candidates_var);
            continue;
        }
        const std::shared_ptr<const Set<U>> static_candidates = member.candidates;
        const std::size_t candidate_count = static_candidates ? static_candidates->size() : member.value_space_size;
        if (candidate_count + (member.allow_unassigned ? 1 : 0) <= 1) continue;
        drawable.members.push_back({key, static_candidates, kNoDynamicCandidates, member.allow_unassigned});
    }
    return drawable;
}

template <raden::util::StrongIdType Key, ManyToOneAssignmentValue A, class Accept>
void RegisterManyToOneRedrawMoves(Model& model, const ManyToOneAssignmentArrayContext<Key, A>& array,
                                  const double weight, Accept accept) {
    using U = AssignmentGroup<A>;
    if (!detail::ShouldRegisterMove(weight)) return;

    ManyToOneDrawableMembers<Key, U> drawable = CollectManyToOneDrawableMembers(array);
    if (drawable.members.empty()) return;

    const std::size_t value_space_size = array.resolved[drawable.members.front().key].value_space_size;
    const bool redraws = !drawable.dynamic_vars.empty();
    const std::size_t attempts = AttemptsFor<Accept>(redraws);

    model.AddMove(
        detail::LibraryLabel("many_to_one_redraw_move"), weight, Track(std::move(drawable.dynamic_vars)), accept.peek,
        Out(array.vars), Work(),

        [value_space_size, attempts,
         entries = std::make_shared<const std::vector<ManyToOneDrawableMember<Key, U>>>(std::move(drawable.members)),
         pred = std::move(accept.pred)](VarAccessor& var_accessor, raden::util::RandomEngine& rng,
                                        const auto& input_var_refs, const auto& output_var_refs, const auto&) -> bool {
            const auto& dynamic_refs = std::get<0>(input_var_refs);
            const auto& [assign_refs] = output_var_refs;

            for (std::size_t attempt = 0; attempt < attempts; ++attempt) {
                const ManyToOneDrawableMember<Key, U>& entry =
                    (*entries)[rng.DrawInt<std::size_t>(0, entries->size() - 1)];
                const auto& assignment_ref = assign_refs[entry.key];
                const A old_value = var_accessor.GetValue(assignment_ref);
                const Set<U>* candidates = entry.Candidates(var_accessor, dynamic_refs);

                A new_value{};
                if constexpr (kIsOptionalAssignment<A>) {
                    const OptionalStateRange range =
                        MakeOptionalStateRange(candidates, value_space_size, old_value, entry.allow_unassigned);
                    if (range.Count() == 0) continue;
                    new_value = DrawOptionalState(rng, candidates, range);
                } else {
                    if (candidates != nullptr) {
                        const CandidateRange range = MakeCandidateRange(*candidates, old_value);
                        if (range.draw_count == 0) continue;
                        new_value = DrawFromCandidateRange(rng, *candidates, range);
                    } else {
                        new_value = DrawFromSpace<A>(rng, value_space_size, old_value);
                    }
                }
                if constexpr (!IsAcceptAllV<Accept>) {
                    if (!pred(var_accessor, rng, DropFront<1>(input_var_refs), old_value, new_value)) continue;
                }
                var_accessor.SetValue(assignment_ref, new_value);
                return true;
            }
            return false;
        });
}

template <raden::util::StrongIdType Key, ManyToOneAssignmentValue A, class Accept>
void RegisterManyToOneSwapMoves(Model& model, const ManyToOneAssignmentArrayContext<Key, A>& array, const double weight,
                                Accept accept) {
    using U = AssignmentGroup<A>;
    if (!detail::ShouldRegisterMove(weight)) return;

    ManyToOneDrawableMembers<Key, U> drawable = CollectManyToOneDrawableMembers(array);
    if (drawable.members.size() < 2) return;

    model.AddMove(
        detail::LibraryLabel("many_to_one_swap_move"), weight, Track(std::move(drawable.dynamic_vars)), accept.peek,
        Out(array.vars), Work(),

        [entries = std::make_shared<const std::vector<ManyToOneDrawableMember<Key, U>>>(std::move(drawable.members)),
         pred = std::move(accept.pred)](VarAccessor& var_accessor, raden::util::RandomEngine& rng,
                                        const auto& input_var_refs, const auto& output_var_refs, const auto&) -> bool {
            const auto& dynamic_refs = std::get<0>(input_var_refs);
            const auto& [assign_refs] = output_var_refs;

            constexpr bool kRedraws = true;
            constexpr std::size_t kAttempts = AttemptsFor<Accept>(kRedraws);
            for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
                const auto [i, j] = rng.DrawTwoDistinctInts<std::size_t>(0, entries->size() - 1);
                const ManyToOneDrawableMember<Key, U>& entry1 = (*entries)[i];
                const ManyToOneDrawableMember<Key, U>& entry2 = (*entries)[j];
                const A value1 = var_accessor.GetValue(assign_refs[entry1.key]);
                const A value2 = var_accessor.GetValue(assign_refs[entry2.key]);
                const Set<U>* const candidates1 = entry1.Candidates(var_accessor, dynamic_refs);
                const Set<U>* const candidates2 = entry2.Candidates(var_accessor, dynamic_refs);

                if constexpr (kIsOptionalAssignment<A>) {
                    if (value1 == value2) continue;
                    if (!AdmitsOptionalValue(value2, candidates1, entry1.allow_unassigned)) continue;
                    if (!AdmitsOptionalValue(value1, candidates2, entry2.allow_unassigned)) continue;
                } else {
                    if (value1 == value2) continue;
                    if (candidates1 != nullptr && !candidates1->contains(value2)) continue;
                    if (candidates2 != nullptr && !candidates2->contains(value1)) continue;
                }
                if constexpr (!IsAcceptAllV<Accept>) {
                    if (!pred(var_accessor, rng, DropFront<1>(input_var_refs), entry1.key, value1, entry2.key,
                              value2)) {
                        continue;
                    }
                }
                var_accessor.SetValue(assign_refs[entry1.key], value2);
                var_accessor.SetValue(assign_refs[entry2.key], value1);
                return true;
            }
            return false;
        });
}

template <ManyToOneAssignmentValue A, class M>
void ApplyManyToOneMove(Model& model, const Var<A> assignment_var,
                        const ResolvedManyToOneAssignmentRules<AssignmentGroup<A>>& rules, const M& move) {
    static_assert(!kIsMoveOf<M, ManyToOneAssignmentArrayMoveKind>,
                  "複数のメンバーをまたぐ操作は、配列版の AddManyToOneAssignmentMoves (変数群) にのみ"
                  "指定できます。");
    static_assert(kIsMoveOf<M, ManyToOneAssignmentMoveKind>,
                  "多対一割当の決定変数には多対一割当の操作記述子のみ指定できます。");
    MoveRegistrar<M>::Register(model, assignment_var, rules, move);
}

template <class Accept>
struct MoveRegistrar<ManyToOneRedrawMoveSpec<Accept>> {
    template <ManyToOneAssignmentValue A>
    static void Register(Model& model, const Var<A> assignment_var,
                         const ResolvedManyToOneAssignmentRules<AssignmentGroup<A>>& rules,
                         const ManyToOneRedrawMoveSpec<Accept>& move) {
        RegisterManyToOneRedrawMove(model, assignment_var, rules, move.weight, move.accept);
    }

    template <raden::util::StrongIdType Key, ManyToOneAssignmentValue A>
    static void Register(Model& model, const ManyToOneAssignmentArrayContext<Key, A>& array,
                         const ManyToOneRedrawMoveSpec<Accept>& move) {
        RegisterManyToOneRedrawMoves(model, array, move.weight, move.accept);
    }
};

template <class Accept>
struct MoveRegistrar<ManyToOneSwapMoveSpec<Accept>> {
    template <raden::util::StrongIdType Key, ManyToOneAssignmentValue A>
    static void Register(Model& model, const ManyToOneAssignmentArrayContext<Key, A>& array,
                         const ManyToOneSwapMoveSpec<Accept>& move) {
        RegisterManyToOneSwapMoves(model, array, move.weight, move.accept);
    }
};

template <ManyToOneAssignmentValue A, class... M>
void ApplyManyToOneMoves(Model& model, const Var<A> assignment_var,
                         const ResolvedManyToOneAssignmentRules<AssignmentGroup<A>>& rules,
                         const MoveSpec<M...>& moves) {
    std::apply([&](const M&... move) { (ApplyManyToOneMove(model, assignment_var, rules, move), ...); }, moves.tuple_);
}

template <raden::util::StrongIdType Key, ManyToOneAssignmentValue A, class... M>
void ApplyManyToOneArrayMoves(Model& model, const ManyToOneAssignmentArrayContext<Key, A>& array,
                              const MoveSpec<M...>& moves) {
    static_assert(
        ((kIsMoveOf<M, ManyToOneAssignmentMoveKind> || kIsMoveOf<M, ManyToOneAssignmentArrayMoveKind>) && ...),
        "多対一割当の決定変数には多対一割当の操作記述子のみ指定できます。");
    std::apply([&](const M&... move) { (MoveRegistrar<M>::Register(model, array, move), ...); }, moves.tuple_);
}
template <ManyToOneAssignmentValue A>
ResolvedManyToOneAssignmentRules<AssignmentGroup<A>> ResolveManyToOneAssignmentRules(
    Model& model, const Var<A> assignment_var, const ManyToOneAssignmentMoveRules<A>& rules, const bool movable) {
    using U = AssignmentGroup<A>;
    using Resolved = ResolvedManyToOneAssignmentRules<U>;

    bool allow_unassigned = false;
    if constexpr (kIsOptionalAssignment<A>) allow_unassigned = rules.allow_unassigned;

    const A value = detail::MoveOutputAccess::InitialValue(model, assignment_var);
    const KeySpace<U> value_space = GetValueSpaceForAssignmentRules<U>(model);
    const std::string var_name = model.GetName(assignment_var);
    ThrowIfFollowUnusable(rules.candidate_follow, std::holds_alternative<Var<Set<U>>>(rules.candidates), var_name);

    const auto check_initial = [&](const Set<U>* candidates) {
        ThrowIfInitialValueViolatesRules(movable, var_name,
                                         DescribeAssignmentViolation(value, candidates, allow_unassigned));
    };

    return raden::util::VisitVariant(
        rules.candidates,
        [&](WholeKeySpace) -> Resolved {
            if constexpr (kIsOptionalAssignment<A>) check_initial(nullptr);
            return {nullptr, std::nullopt, value_space.size(), allow_unassigned};
        },
        [&](const Const<Set<U>>& candidates) -> Resolved {
            CheckIssuer(Issuer::Of(candidates.GetModelId()), model.GetModelId(), "割当の候補集合",
                        detail::IssuedKind::Const);
            if (candidates.Value().empty() && !allow_unassigned) [[unlikely]] {
                throw raden::util::Exception("候補集合が空です。var_name = " + var_name);
            }
            const Set<U>& candidate_set = candidates.Value();
            check_initial(&candidate_set);

            std::shared_ptr<const Set<U>> interned_candidates;
            if (candidate_set.size() != value_space.size()) {
                interned_candidates = candidates.SharedValue();
            }
            return {std::move(interned_candidates), std::nullopt, value_space.size(), allow_unassigned};
        },
        [&](const Var<Set<U>> candidates_var) -> Resolved {
            if (model.GetVarKind(candidates_var) == VarKind::Derived) {
                if constexpr (kIsOptionalAssignment<A>) check_initial(nullptr);
                AddDeferredAssignmentCandidatesCheck(model, assignment_var, candidates_var, value_space, var_name,
                                                     allow_unassigned, movable);
            } else {
                const Set<U>& candidates = detail::DefinitionValueAccess::Get(model, candidates_var);
                if (candidates.empty() && !allow_unassigned) [[unlikely]] {
                    throw raden::util::Exception("登録時点の候補集合が空です。var_name = " + var_name);
                }
                check_initial(&candidates);
            }
            if (movable) {
                AddAssignmentCandidatesFollower(model, assignment_var, candidates_var, rules.candidate_follow,
                                                allow_unassigned);
            }
            return {nullptr, candidates_var, value_space.size(), allow_unassigned};
        });
}

template <raden::util::StrongIdType Key, raden::util::StrongIdType Value>
ResolvedOneToOneAssignmentRules<Key> ResolveOneToOneAssignmentRules(
    Model& model, const raden::util::IdVector<Key, Var<Value>>& assignment_vars,
    const OneToOneAssignmentMoveRules<Key>& rules) {
    raden::util::IdVector<Key, Value> values;
    values.reserve(assignment_vars.size());
    for (const auto key : assignment_vars.GetKeys()) {
        values.push_back(detail::MoveOutputAccess::InitialValue(model, assignment_vars[key]));
    }

    const KeySpace<Value> value_space = model.GetKeySpace<Value>();
    if (assignment_vars.size() != value_space.size()) [[unlikely]] {
        throw raden::util::Exception(
            "割当数と値キー空間のサイズが一致しません。全単射が成立しません。"
            "割当数=" +
            std::to_string(assignment_vars.size()) + " キー空間=" + std::to_string(value_space.size()));
    }

    const raden::util::IdVector<Key, bool> is_movable = MakeMovableFlags(
        model.GetModelId(), rules.fixed_keys, assignment_vars.size(), FirstMemberLabel(model, assignment_vars));

    raden::util::IdVector<Value, bool> taken(value_space.size(), false);
    for (const bool movable_pass : {false, true}) {
        for (const auto key : assignment_vars.GetKeys()) {
            if (is_movable[key] != movable_pass) continue;
            const Value value = values[key];
            if (taken[value]) [[unlikely]] {
                ThrowIfInitialValueViolatesRules(
                    movable_pass, model.GetName(assignment_vars[key]),
                    "割当値 " + value.ToString() + " が他のキーと重複しています (全単射でない)。");
            }
            taken[value] = true;
        }
    }

    std::shared_ptr<const Set<Key>> movable_keys;
    std::size_t movable_key_count = assignment_vars.size();
    if (FixesAnyKey(rules.fixed_keys)) {
        std::vector<Key> movable;
        movable.reserve(assignment_vars.size());
        for (const auto key : is_movable.GetKeys()) {
            if (is_movable[key]) movable.push_back(key);
        }
        movable_key_count = movable.size();
        movable_keys = model.InternConstant(Set<Key>(movable)).value;
    }
    return {std::move(movable_keys), movable_key_count, value_space.size()};
}

template <raden::util::StrongIdType Key, raden::util::StrongIdType Value, class M>
void ApplyOneToOneMove(Model& model, const raden::util::IdVector<Key, Var<Value>>& assignment_vars,
                       const ResolvedOneToOneAssignmentRules<Key>& rules, const M& move) {
    static_assert(kIsMoveOf<M, OneToOneAssignmentMoveKind>,
                  "一対一割当の決定変数には一対一割当の操作記述子のみ指定できます。");
    MoveRegistrar<M>::Register(model, assignment_vars, rules, move);
}

template <class Accept>
struct MoveRegistrar<OneToOneSwapMoveSpec<Accept>> {
    template <raden::util::StrongIdType Key, raden::util::StrongIdType Value>
    static void Register(Model& model, const raden::util::IdVector<Key, Var<Value>>& assignment_vars,
                         const ResolvedOneToOneAssignmentRules<Key>& rules, const OneToOneSwapMoveSpec<Accept>& move) {
        RegisterOneToOneSwapMove(model, assignment_vars, rules, move.weight, move.accept);
    }
};

template <raden::util::StrongIdType Key, raden::util::StrongIdType Value, class... M>
void ApplyOneToOneMoves(Model& model, const raden::util::IdVector<Key, Var<Value>>& assignment_vars,
                        const ResolvedOneToOneAssignmentRules<Key>& rules, const MoveSpec<M...>& moves) {
    std::apply([&](const M&... move) { (ApplyOneToOneMove(model, assignment_vars, rules, move), ...); }, moves.tuple_);
}
}  // namespace detail

/**
 * @brief 宣言済みの割当変数へ多対一割当の操作を張る。
 *
 * 契約の候補集合から現在値と異なる値を選び直す操作を張る。割当変数そのものは Model::AddDecisionVar で
 * 宣言しておく。契約の検査は登録時に変数の保存した初期値へ対して行う。
 *
 * 候補集合の 3 形態 (値キー空間の全体 / 静的な明示列挙 / 実行時に変化する集合変数) は rules の値で選ぶ。
 * 割当変数の値型が `std::optional<U>` なら未割当を取りうる割当になり、未割当を取りうるかは rules の
 * allow_unassigned で決める (既定は許す)。
 * @tparam T 割当変数の値型。StrongIdType を満たす値キー型か、その optional。
 * @tparam MovesT MoveSpec 型。
 * @param model 操作ノードを登録するモデル。
 * @param var 対象の割当変数。
 * @param rules 契約 (候補集合と追随の仕方、optional の割当では未割当の可否)。省略 (`{}`) は契約無し (候補は値キー
 *   空間全体、追随は Draw、未割当は許す)。
 * @param moves 張る操作の集合。既定は標準ミックス。
 * @pre 値キー型のキー空間が model に宣言済みであること。
 * @post moves の指定に従い "many_to_one_redraw_move" 操作ノードが登録される。静的な候補集合で状態数 (候補数 +
 *   未割当を許すなら 1) が 1 以下の場合は登録しない。
 * @throws raden::util::Exception moves の記述子の weight が負・NaN・±Inf の場合 (登録時、常時検査)。
 * @throws raden::util::Exception rules の定数の欄 (候補集合) が未発行か、model 以外のモデルで発行された場合
 * (登録時)。
 * @throws raden::util::Exception 契約の解決に失敗した場合 。
 *   var が派生変数の場合と、初期値が契約を満たさない場合を含む。
 * @note 動的候補集合の検査は、候補集合が決定変数なら登録時点の値に対して、派生変数なら初期伝播の完了後の
 *   値に対して行う。実行時の候補集合への追随は rules の candidate_follow で選ぶ (既定は Draw()、Scan(k) は
 *   走査上限 k の選び直し)。
 * @note 検査と追随ノードの登録は moves が空でも行う。
 * @note 同じ変数へは 1 度だけ呼ぶ (複数回の呼び出しは非推奨)。2 度目以降の呼び出しは追随ノードを張らず、
 *   最初の呼び出しのものを使う。
 * @note Debug では、規則を Move の契約 "many_to_one_assignment_moves"
 *   (`Model::AddMoveContract`) として張る。同じ変数を書く別の Move が契約を破れば、その手の後で
 *   破った Move を名指して送出する。
 */
template <ManyToOneAssignmentValue T, MoveSpecType MovesT = StandardManyToOneAssignmentMoveSpec>
void AddManyToOneAssignmentMoves(Model& model, const Var<T> var, const ManyToOneAssignmentMoveRules<T>& rules = {},
                                 const MovesT& moves = StandardManyToOneAssignmentMoves()) {
    const detail::ResolvedManyToOneAssignmentRules<detail::AssignmentGroup<T>> resolved =
        detail::ResolveManyToOneAssignmentRules<T>(model, var, rules, true);
    detail::AddManyToOneRulesContract(model, var, resolved);
    detail::ApplyManyToOneMoves(model, var, resolved, moves);
}

/**
 * @brief 宣言済みの割当変数配列へ群の操作を張る。キーごとに独立した割当の決定を束ねる。
 *
 * 各メンバーは横断制約を持たない独立した決定である。契約はメンバーごとに並べて受ける。
 * 固定キーのメンバーが派生変数の候補集合を持つ場合、その候補集合が初期伝播後に初期値を含まなければ送出する。
 *
 * 操作ノードは記述子 1 つにつき束全体へ 1 つ張られ、可動メンバーを一様に引いてからそのメンバーの候補集合で選出する。
 * 固定キーと、静的な候補集合で候補数が 1 以下のメンバー (未割当を許すなら候補数 0) は抽選対象に入らない。
 *
 * 値型が `std::optional<U>` なら未割当を取りうる割当の配列になり、未割当を取りうるかはメンバーごとの契約の
 * allow_unassigned で決める (必ず割り当てるメンバーだけ false にする)。交換は片方が未割当の対なら割当の移し替えに
 * なり、未割当を受け取るメンバーが未割当を許すことも条件に加わる。
 * @tparam Key StrongIdType を満たすキー型。
 * @tparam T 割当変数の値型。StrongIdType を満たす値キー型か、その optional。
 * @tparam MovesT MoveSpec 型。
 * @param model 操作ノードを登録するモデル。
 * @param vars メンバーの割当変数群。
 * @param rules メンバーごとの契約と、操作を張らないキー。省略、または `members` が空なら全メンバーを契約無し
 *   (単一版の省略と同じ) として扱う。
 * @param moves 配列全体へ張る操作の集合。既定は標準ミックス。
 * @pre 値キー型のキー空間が model に宣言済みであること。
 * @post moves の指定に従い、再選出は "many_to_one_redraw_move"、交換は "many_to_one_swap_move"
 *   の群操作ノードが登録される。抽選対象のメンバーが足りない場合 (再選出は 0、交換は 2 未満。空の配列を含む) は
 *   登録しない。
 * @throws raden::util::Exception moves の記述子の weight が負・NaN・±Inf の場合 (登録時、常時検査)。
 * @throws raden::util::Exception rules の定数の欄 (fixed_keys・候補集合) が未発行か、model
 * 以外のモデルで発行された場合 (登録時)。
 * @throws raden::util::Exception vars の発行元が model と違う場合 (未発行の配列を含む)、rules.members が空でなく
 *   vars と要素数が一致しない場合、rules.fixed_keys がメンバーの範囲外のキーを含む場合、または各メンバーの契約の
 *   解決に失敗した場合 (透過)。
 * @complexity O(メンバー数 + |fixed_keys| + 各メンバーの契約解決)。
 * @note 同じ変数へは 1 度だけ呼ぶ (複数回の呼び出しは非推奨)。2 度目以降の呼び出しは追随ノードを張らず、
 *   最初の呼び出しのものを使う。
 * @note Debug では、可動メンバーごとに規則を Move の契約 "many_to_one_assignment_moves"
 *   (`Model::AddMoveContract`) として張る。同じ変数を書く別の Move が契約を破れば、その手の後で
 *   破った Move を名指して送出する。
 */
template <raden::util::StrongIdType Key, ManyToOneAssignmentValue T,
          MoveSpecType MovesT = StandardManyToOneAssignmentMoveSpec>
void AddManyToOneAssignmentMoves(Model& model, const VarArray<Key, T>& vars,
                                 const ManyToOneAssignmentArrayMoveRules<Key, T>& rules = {},
                                 const MovesT& moves = StandardManyToOneAssignmentMoves()) {
    model.CheckHandleModelId(vars);
    const bool all_default = rules.members.empty();
    if (!all_default && vars.size() != rules.members.size()) [[unlikely]] {
        throw raden::util::Exception(
            "割当変数と契約のメンバー数が一致しません (全メンバーを契約無しにするなら members を空にする)。変数=" +
            std::to_string(vars.size()) + " 契約=" + std::to_string(rules.members.size()));
    }

    detail::ManyToOneAssignmentArrayContext<Key, T> array;
    array.vars = detail::VarsOf(vars);
    array.is_movable = detail::MakeMovableFlags(model.GetModelId(), rules.fixed_keys, vars.size(),
                                                detail::FirstMemberLabel(model, vars));
    detail::CheckMoveSpecWeights(moves);
    if (vars.empty()) return;
    array.resolved.reserve(vars.size());
    const ManyToOneAssignmentMoveRules<T> default_rules{};
    for (const auto key : vars.GetKeys()) {
        const ManyToOneAssignmentMoveRules<T>& member_rules = all_default ? default_rules : rules.members[key];
        array.resolved.push_back(
            detail::ResolveManyToOneAssignmentRules<T>(model, vars[key], member_rules, array.is_movable[key]));
        if (array.is_movable[key]) detail::AddManyToOneRulesContract(model, vars[key], array.resolved[key]);
    }
    detail::ApplyManyToOneArrayMoves(model, array, moves);
}

/**
 * @brief 宣言済みの割当変数群へ一対一割当 (全単射スワップ) の操作を張る。
 *
 * 変数群の保存した初期値が値キー空間の全単射 (各値が重複なくちょうど 1 回ずつ出現) であることを登録時に検査し、
 * 変数群そのものは Model::AddDecisionVarArray で宣言しておく。
 *
 * 固定キーは操作の選出母集団から外れるため、その値は探索を通じて初期値のまま変わらない。全単射の検査は
 * 固定キーを含む全キーに対して行う。
 * @tparam Key StrongIdType を満たすキー型。
 * @tparam Value StrongIdType を満たす値型。
 * @tparam MovesT MoveSpec 型。
 * @param model 操作ノードを登録するモデル。
 * @param vars キーから値への割当変数群。
 * @param rules 契約 (操作を張らないキー)。省略 (`{}`) は全キー可動。
 * @param moves 張る操作の集合。既定は標準ミックス。
 * @pre 値 ID 型 Value のキー空間が model に宣言済みであること。
 * @post moves の指定に従い "one_to_one_swap_move" 操作ノードが登録される。可動キーが 2 つ未満の
 *   場合 (空の配列を含む) は何も登録しない。
 * @throws raden::util::Exception moves の記述子の weight が負・NaN・±Inf の場合 (登録時、常時検査)。
 * @throws raden::util::Exception rules の定数の欄 (fixed_keys) が未発行か、model 以外のモデルで発行された場合
 * (登録時)。
 * @throws raden::util::Exception vars の発行元が model と違う場合 (未発行の配列を含む)、vars に派生変数がある場合、
 *   Value のキー空間が未宣言の場合 (vars が空のときに限る)、割当数と Value のキー空間の大きさが一致しない場合、
 *   初期値が重複・被覆漏れのいずれかである場合、または rules.fixed_keys が割当変数の範囲外のキーを含む場合。
 * @complexity O(n + |fixed_keys|) (n はキー空間サイズ)。固定キーがあれば、可動キーの集合の構築 O(n log n) が
 *   加わる。
 * @note 値域はキー数から導出せず宣言済みキー空間から取る。
 * @note 検査は moves が空でも行う。
 * @note Debug では、全単射であることを Move の契約 "one_to_one_assignment_moves"
 *   (`Model::AddMoveContract`) として張る。同じ変数を書く別の Move が契約を破れば、その手の後で
 *   破った Move を名指して送出する。
 */
template <raden::util::StrongIdType Key, raden::util::StrongIdType Value,
          MoveSpecType MovesT = StandardOneToOneAssignmentMoveSpec>
void AddOneToOneAssignmentMoves(Model& model, const VarArray<Key, Value>& vars,
                                const OneToOneAssignmentMoveRules<Key>& rules = {},
                                const MovesT& moves = StandardOneToOneAssignmentMoves()) {
    model.CheckHandleModelId(vars);
    const detail::ResolvedOneToOneAssignmentRules<Key> resolved =
        detail::ResolveOneToOneAssignmentRules<Key, Value>(model, detail::VarsOf(vars), rules);
    detail::CheckMoveSpecWeights(moves);
    if (vars.empty()) return;
    detail::AddOneToOneRulesContract(model, detail::VarsOf(vars), resolved.value_space_size);
    detail::ApplyOneToOneMoves(model, detail::VarsOf(vars), resolved, moves);
}

}  // namespace raden::cbls

#endif  // RADEN_CBLS_ASSIGNMENT_MOVE_H
