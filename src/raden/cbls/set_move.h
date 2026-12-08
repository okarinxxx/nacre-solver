#ifndef RADEN_CBLS_SET_MOVE_H
#define RADEN_CBLS_SET_MOVE_H

#include <algorithm>
#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "raden/cbls/decision_spec.h"
#include "raden/cbls/definition.h"
#include "raden/cbls/detail/initial_value_violation.h"
#include "raden/cbls/element.h"
#include "raden/cbls/key_space.h"
#include "raden/cbls/model.h"
#include "raden/cbls/move_accept.h"
#include "raden/cbls/move_spec.h"
#include "raden/cbls/predicate.h"
#include "raden/cbls/set.h"
#include "raden/cbls/set_move_rules.h"
#include "raden/cbls/tuning.h"
#include "raden/cbls/var.h"
#include "raden/cbls/var_accessor.h"
#include "raden/cbls/var_impl.h"
#include "raden/cbls/var_ref.h"
#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/id_vector.h"
#include "raden/util/random.h"
#include "raden/util/strong_id.h"
#include "raden/util/variant_visitor.h"

namespace raden::cbls {

namespace detail {

template <class S>
class SortedCursor {
   public:
    explicit SortedCursor(const S& set) : it_(set.begin()), end_(set.end()) {}
    explicit SortedCursor(const S* set) : SortedCursor(set != nullptr ? *set : Empty()) {}

    template <class T>
    bool Contains(const T elem) {
        while (it_ != end_ && *it_ < elem) ++it_;
        return it_ != end_ && *it_ == elem;
    }

   private:
    static const S& Empty() {
        static const S empty;
        return empty;
    }

    decltype(std::declval<const S&>().begin()) it_;
    decltype(std::declval<const S&>().end()) end_;
};

template <class S, raden::util::StrongIdType T = typename S::value_type>
std::size_t CountNonMembersInSpace(const S& set, const std::size_t space_size,
                                   const std::type_identity_t<Set<T>>* excluded) {
    if (excluded == nullptr) return space_size - set.size();
    std::size_t excluded_non_members = 0;
    for (const T& elem : *excluded) {
        if (!set.contains(elem)) ++excluded_non_members;
    }
    return space_size - set.size() - excluded_non_members;
}

template <class S>
std::size_t NthIndexOutsideSet(const S& set, const std::size_t rank) {
    return SetContainerAccess::NthAbsent(set, rank);
}

template <class S, raden::util::StrongIdType T = typename S::value_type>
T NthNonMemberInSpace(const S& set, const std::size_t index, const std::type_identity_t<Set<T>>* excluded) {
    std::size_t rank = index;
    std::size_t candidate = NthIndexOutsideSet(set, rank);
    if (excluded == nullptr) return T::FromIndex(candidate);
    for (const T& elem : *excluded) {
        if (elem.ToIndex() > candidate) break;
        if (!set.contains(elem)) candidate = NthIndexOutsideSet(set, ++rank);
    }
    return T::FromIndex(candidate);
}

template <class S, raden::util::StrongIdType T = typename S::value_type>
std::size_t CountNonMembersInCandidates(const std::type_identity_t<Set<T>>& candidates, const S& set,
                                        const std::type_identity_t<Set<T>>* excluded) {
    std::size_t count = 0;
    SortedCursor<S> members(set);
    SortedCursor<Set<T>> fixed(excluded);
    for (const T& elem : candidates) {
        if (members.Contains(elem) || fixed.Contains(elem)) continue;
        ++count;
    }
    return count;
}

template <class S, raden::util::StrongIdType T = typename S::value_type>
T NthNonMemberInCandidates(const std::type_identity_t<Set<T>>& candidates, const S& set, std::size_t index,
                           const std::type_identity_t<Set<T>>* excluded) noexcept(!raden::kIsDebug) {
    SortedCursor<S> members(set);
    SortedCursor<Set<T>> fixed(excluded);
    for (const T& elem : candidates) {
        if (members.Contains(elem) || fixed.Contains(elem)) continue;
        if (index == 0) return elem;
        --index;
    }
    if constexpr (raden::kIsDebug) {
        throw raden::util::Exception("未所属要素の順位が候補数を超えています。");
    }
    return T::FromIndex(0);
}

template <class S, raden::util::StrongIdType T = typename S::value_type>
std::size_t CountMembersExcept(const S& set, const std::type_identity_t<Set<T>>* excluded) {
    if (excluded == nullptr) return set.size();
    std::size_t count = 0;
    SortedCursor<Set<T>> fixed(excluded);
    for (const T elem : set) {
        if (fixed.Contains(elem)) continue;
        ++count;
    }
    return count;
}

template <class S, raden::util::StrongIdType T = typename S::value_type>
T NthMemberExcept(const S& set, std::size_t index,
                  const std::type_identity_t<Set<T>>* excluded) noexcept(!raden::kIsDebug) {
    if (excluded == nullptr) return set[index];
    SortedCursor<Set<T>> fixed(excluded);
    for (const T elem : set) {
        if (fixed.Contains(elem)) continue;
        if (index == 0) return elem;
        --index;
    }
    if constexpr (raden::kIsDebug) {
        throw raden::util::Exception("所属要素の順位が選出可能数を超えています。");
    }
    return T::FromIndex(0);
}

template <raden::util::StrongIdType T, class S = Set<T>>
struct SetSwapSide {
    const S* set;
    const Set<T>* candidates;
    const Set<T>* fixed;
};

template <raden::util::StrongIdType T, class S>
bool CanMoveAcross(const T elem, const SetSwapSide<T, S>& from, const SetSwapSide<T, S>& to) {
    return (from.fixed == nullptr || !from.fixed->contains(elem)) && !to.set->contains(elem) &&
           (to.candidates == nullptr || to.candidates->contains(elem)) &&
           (to.fixed == nullptr || !to.fixed->contains(elem));
}

template <raden::util::StrongIdType T, class S>
std::size_t CountMovableAcross(const SetSwapSide<T, S>& from, const SetSwapSide<T, S>& to) {
    return static_cast<std::size_t>(
        std::count_if(from.set->begin(), from.set->end(), [&](const T elem) { return CanMoveAcross(elem, from, to); }));
}

template <raden::util::StrongIdType T, class S>
T NthMovableAcross(const SetSwapSide<T, S>& from, const SetSwapSide<T, S>& to,
                   std::size_t index) noexcept(!raden::kIsDebug) {
    for (const T elem : *from.set) {
        if (!CanMoveAcross(elem, from, to)) continue;
        if (index == 0) return elem;
        --index;
    }
    if constexpr (raden::kIsDebug) {
        throw raden::util::Exception("移せる要素の順位が選出可能数を超えています。");
    }
    return T::FromIndex(0);
}

template <raden::util::StrongIdType T, class C>
void AddCandidatesRepair(Model& model, const Var<C> set_var, const Var<Set<T>> candidates_var,
                         const std::size_t min_size, const SetFixedElems<T>& fixed) {
    if (model.HasRepair(set_var)) return;

    const WorkHandle<std::vector<T>> work_removed = model.AddWork<std::vector<T>>();
    model.AddRepair(
        detail::LibraryLabel("repair"), In(candidates_var), Out(set_var), Work(work_removed),

        [min_size, fixed](VarAccessor& var_accessor, raden::util::RandomEngine& rng, const auto& input_var_refs,
                          const auto& output_var_refs, const auto& work_var_refs) -> bool {
            const auto& [candidates_ref] = input_var_refs;
            const auto& [set_ref] = output_var_refs;
            const auto& [removed_ref] = work_var_refs;

            const Set<T>& candidates = var_accessor.GetValue(candidates_ref);
            const Set<T>* const excluded = fixed.elems.get();

            std::vector<T>& removed = var_accessor.MutateValue(removed_ref);
            removed.clear();
            for (const T elem : var_accessor.GetValue(set_ref)) {
                if (excluded != nullptr && excluded->contains(elem)) continue;
                if (!candidates.contains(elem)) removed.push_back(elem);
            }
            if (removed.empty() && var_accessor.GetValue(set_ref).size() >= min_size) return true;

            C& set = var_accessor.MutateValue(set_ref);
            set.EraseRange(removed);

            while (set.size() < min_size) {
                const std::size_t count = CountNonMembersInCandidates(candidates, set, excluded);
                if (count == 0) return false;
                set.Insert(NthNonMemberInCandidates(candidates, set, rng.DrawInt<std::size_t>(0, count - 1), excluded));
            }
            return true;
        });
}

template <raden::util::StrongIdType T, class C>
void AddSetCandidatesChoice(Model& model, const Var<C> set_var, const Var<Set<T>> candidates_var,
                            const std::size_t min_size, const SetFixedElems<T>& fixed, const std::size_t max_attempts) {
    if (model.HasChoice(set_var)) return;

    const WorkHandle<std::vector<T>> work_removed = model.AddWork<std::vector<T>>();
    const WorkHandle<std::vector<T>> work_order = model.AddWork<std::vector<T>>();
    model.AddChoice(
        detail::LibraryLabel("choice"), In(candidates_var), Out(set_var), Work(work_removed, work_order),

        [min_size, fixed, max_attempts](VarAccessor& var_accessor, raden::util::RandomEngine& rng,
                                        const auto& input_var_refs, const auto& output_var_refs,
                                        const auto& work_var_refs, const std::size_t attempt) -> ChoiceAttemptResult {
            const auto& [candidates_ref] = input_var_refs;
            const auto& [set_ref] = output_var_refs;
            const auto& [removed_ref, order_ref] = work_var_refs;

            std::vector<T>& removed = var_accessor.MutateValue(removed_ref);
            std::vector<T>& order = var_accessor.MutateValue(order_ref);
            const C& current = var_accessor.GetValue(set_ref);
            if (attempt == 0) {
                const Set<T>& candidates = var_accessor.GetValue(candidates_ref);
                const Set<T>* const excluded = fixed.elems.get();
                removed.clear();
                for (const T elem : current) {
                    if (excluded != nullptr && excluded->contains(elem)) continue;
                    if (!candidates.contains(elem)) removed.push_back(elem);
                }
                order.clear();
                for (const T& elem : candidates) {
                    if (excluded != nullptr && excluded->contains(elem)) continue;
                    if (!current.contains(elem)) order.push_back(elem);
                }
            }

            const std::size_t kept = current.size() - removed.size();
            const std::size_t refill = min_size > kept ? min_size - kept : 0;
            if (refill > order.size()) return ChoiceAttemptResult::Exhausted;
            const std::size_t group_count = refill == 0 ? 1 : (order.size() + refill - 1) / refill;
            const std::size_t attempt_count = std::min(group_count, max_attempts);
            if (attempt >= attempt_count) return ChoiceAttemptResult::Exhausted;
            const ChoiceAttemptResult applied =
                attempt + 1 >= attempt_count ? ChoiceAttemptResult::AppliedAndExhausted : ChoiceAttemptResult::Applied;

            if (removed.empty() && refill == 0) return applied;

            C& set = var_accessor.MutateValue(set_ref);
            set.EraseRange(removed);

            const std::size_t first = attempt * refill;
            const std::size_t fresh_end = std::min(first + refill, order.size());
            for (std::size_t i = first; i < fresh_end; ++i) {
                std::swap(order[i], order[rng.DrawInt<std::size_t>(i, order.size() - 1)]);
                set.Insert(order[i]);
            }
            const std::size_t shortage = first + refill - fresh_end;
            for (std::size_t i = 0; i < shortage; ++i) {
                std::swap(order[i], order[rng.DrawInt<std::size_t>(i, first - 1)]);
                set.Insert(order[i]);
            }
            return applied;
        });
}

template <raden::util::StrongIdType T, class C>
void AddSetCandidatesFollower(Model& model, const Var<C> set_var, const Var<Set<T>> candidates_var,
                              const std::size_t min_size, const SetFixedElems<T>& fixed,
                              const CandidateFollow& candidate_follow) {
    raden::util::VisitVariant(
        candidate_follow, [&](DrawFollow) { AddCandidatesRepair(model, set_var, candidates_var, min_size, fixed); },
        [&](const ScanFollow& scan) {
            AddSetCandidatesChoice(model, set_var, candidates_var, min_size, fixed, scan.max_attempts);
        });
}

template <raden::util::StrongIdType T, class C>
std::string DescribeSetRulesViolation(const C& initial, const Set<T>* candidates, const std::size_t min_size,
                                      const std::size_t max_size, const Set<T>* fixed_elems) {
    std::size_t out_of_candidates = 0;
    std::string first_out;
    if (candidates != nullptr) {
        for (const T elem : initial) {
            if (candidates->contains(elem) || (fixed_elems != nullptr && fixed_elems->contains(elem))) continue;
            if (out_of_candidates == 0) first_out = elem.ToString();
            ++out_of_candidates;
        }
    }

    std::string detail;
    if (out_of_candidates > 0) {
        detail += "候補集合の外の要素が " + std::to_string(out_of_candidates) + " 件あります (elem = " + first_out +
                  " ほか)。";
    }
    if (initial.size() > max_size) {
        detail += "サイズ " + std::to_string(initial.size()) + " がサイズ上限 " + std::to_string(max_size) +
                  " を超えています。";
    }
    if (initial.size() < min_size) {
        detail += "サイズ " + std::to_string(initial.size()) + " がサイズ下限 " + std::to_string(min_size) +
                  " に足りません。";
    }
    return detail;
}

template <raden::util::StrongIdType T, class C>
std::string DescribeSetRulesBreach(const C& set, const Set<T>* candidates, const ResolvedSetRules<T>& rules) {
    std::string detail =
        DescribeSetRulesViolation(set, candidates, rules.min_size, rules.max_size, rules.fixed.elems.get());
    if (rules.fixed.elems == nullptr) return detail;
    for (const T& elem : *rules.fixed.elems) {
        if (set.contains(elem) == rules.fixed.members->contains(elem)) continue;
        detail += "固定要素 " + elem.ToString() + " の所属が登録時点と食い違います。";
        break;
    }
    return detail;
}

template <raden::util::StrongIdType T, class C>
void AddSetRulesContract(Model& model, const Var<C> set_var, const ResolvedSetRules<T>& rules) {
    if (rules.candidates_var.has_value()) {
        model.AddMoveContract(detail::LibraryLabel("set_moves"), In(set_var, *rules.candidates_var),
                              [rules](const VarAccessor& va, const auto& inputs) {
                                  const auto& [set_ref, candidates_ref] = inputs;
                                  return DescribeSetRulesBreach(va.GetValue(set_ref), &va.GetValue(candidates_ref),
                                                                rules);
                              });
        return;
    }
    model.AddMoveContract(detail::LibraryLabel("set_moves"), In(set_var),
                          [rules](const VarAccessor& va, const auto& inputs) {
                              const auto& [set_ref] = inputs;
                              return DescribeSetRulesBreach(va.GetValue(set_ref), rules.candidates.get(), rules);
                          });
}

template <raden::util::StrongIdType T, class C>
void AddDeferredSetCandidatesCheck(Model& model, const Var<C> set_var, const Var<Set<T>> candidates_var,
                                   const KeySpace<T>& elem_space, const SetFixedElems<T>& fixed,
                                   const std::string& var_name, const bool movable) {
    const C initial = detail::MoveOutputAccess::InitialValue(model, set_var);
    model.AddInitialPropagationHook(
        [candidates_var, elem_space, fixed, var_name, movable, initial](const Model& propagated) {
            const Set<T>& candidates = propagated.GetValue(candidates_var);
            if (candidates.empty()) [[unlikely]] {
                throw raden::util::Exception("初期伝播後の候補集合が空です。var_name = " + var_name);
            }
            ThrowIfOutOfElemSpace(candidates, elem_space, "初期伝播後の候補集合。var_name = " + var_name);

            const std::string detail = DescribeSetRulesViolation(
                initial, &candidates, 0, std::numeric_limits<std::size_t>::max(), fixed.elems.get());
            if (!detail.empty()) {
                ThrowIfInitialValueViolatesRules(movable, var_name, "初期伝播後の候補集合と照合した。" + detail);
            }
        });
}

template <raden::util::StrongIdType T>
KeySpace<T> GetElemSpaceForSetRules(const Model& model) {
    const KeySpace<T> elem_space = model.GetKeySpace<T>();
    if (elem_space.empty()) [[unlikely]] {
        throw raden::util::Exception("要素のキー空間が空です。挿入・削除できる要素が存在しません。");
    }
    return elem_space;
}

template <raden::util::StrongIdType T>
Set<T> MakeInitialSet(const std::vector<T>& initial, const std::string& var_name) {
    std::vector<T> sorted = initial;
    std::sort(sorted.begin(), sorted.end());
    const auto duplicate = std::adjacent_find(sorted.begin(), sorted.end());
    if (duplicate != sorted.end()) [[unlikely]] {
        throw raden::util::Exception("初期値に重複があります。var_name = " + var_name +
                                         " elem = " + duplicate->ToString());
    }
    return Set<T>(initial);
}

}  // namespace detail

struct SetMoveKind {};

/** @brief 集合の配列の 2 メンバーをまたぐ操作の種別。配列版の登録にだけ指定できる。 */
struct SetArrayMoveKind {};

template <class Accept>
struct SetInsertMoveSpec {
    using Kind = SetMoveKind;
    double weight;
    Accept accept;
};

template <class Accept>
struct SetEraseMoveSpec {
    using Kind = SetMoveKind;
    double weight;
    Accept accept;
};

template <class Accept>
struct SetReplaceMoveSpec {
    using Kind = SetMoveKind;
    double weight;
    Accept accept;
};

template <class Accept>
struct SetSwapMoveSpec {
    using Kind = SetArrayMoveKind;
    double weight;
    Accept accept;
};

/**
 * @brief 集合への要素挿入 (Insert) 操作を記述する。
 * @post 候補集合のうち集合に属さない要素を一様に 1 つ選び、集合へ挿入する。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 述語は
 *        `bool(const VarAccessor&, raden::util::RandomEngine& rng, const auto& peek_refs, const Set<T>& set,
 *        T inserted_elem)` を満たすこと。set は操作適用前の値 (型は対象の集合の型)。
 * @post 縮退した契約では操作を張らない (条件は AddSetMoves に書く)。
 * @post 集合がサイズ上限に達している場合、挿入できる要素 (候補集合のうち未所属で固定でないもの) が無い場合、
 *       または述語が規定回数内に選出を採用しなかった場合に操作をスキップする (false 返却)。
 * @post 配列版では、引いたメンバーに挿入できる候補が無ければ、述語が無くても規定回数まで別メンバーを
 *       引き直す。
 * @complexity 張られた操作の 1 反復あたり、候補集合が要素キー空間の全体なら O(n + f log n)、明示列挙なら
 *             O(m + n + f) (n は集合の要素数、m は候補集合のサイズ、f は固定要素の数。固定要素が無ければ
 *             それぞれ O(n)、O(m + n))。
 *             想定規模は集合の要素数 n = 1〜10⁵ (典型 10〜10²)、候補集合のサイズ m = 1〜10⁵ (典型 10〜10²)、
 *             固定要素の数 f = 0〜10⁵ (典型 0)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
SetInsertMoveSpec<Accept> SetInsertMove(const double weight, Accept accept = Accept{}) {
    return {weight, std::move(accept)};
}

/**
 * @brief 集合からの要素削除 (Erase) 操作を記述する。
 * @post 集合の要素を一様に 1 つ選び、集合から取り除く。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 述語は
 *        `bool(const VarAccessor&, raden::util::RandomEngine& rng, const auto& peek_refs, const Set<T>& set,
 *        T erased_elem)` を満たすこと。set は操作適用前の値 (型は対象の集合の型)。
 * @post 縮退した契約では操作を張らない (条件は AddSetMoves に書く)。
 * @post 集合がサイズ下限に達している場合、所属要素がすべて固定の場合、または述語が規定回数内に選出を
 *       採用しなかった場合に操作をスキップする (false 返却)。
 * @post 配列版では、引いたメンバーの所属要素がすべて固定なら、述語が無くても規定回数まで別メンバーを
 *       引き直す。
 * @complexity 張られた操作の 1 反復あたり O(n + f) (n は集合の要素数、f は固定要素の数。選出は固定要素が
 *             無ければ O(1)、あれば O(n + f)。Erase に O(n))。
 *             想定規模は集合の要素数 n = 1〜10⁵ (典型 10〜10²)、固定要素の数 f = 0〜10⁵ (典型 0)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
SetEraseMoveSpec<Accept> SetEraseMove(const double weight, Accept accept = Accept{}) {
    return {weight, std::move(accept)};
}

/**
 * @brief 集合の要素差し替え (Replace) 操作を記述する。
 * @post 集合の要素を 1 つ選んで取り除き、候補集合のうち集合に属さない要素を 1 つ選んで挿入する。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 述語は
 *        `bool(const VarAccessor&, raden::util::RandomEngine& rng, const auto& peek_refs, const Set<T>& set,
 *        T erased_elem, T inserted_elem)` を満たすこと。set は操作適用前の値 (型は対象の集合の型)。
 * @post 縮退した契約では操作を張らない (条件は AddSetMoves に書く)。
 * @post 集合が空か所属要素がすべて固定の場合、挿入できる要素 (候補集合のうち未所属で固定でないもの) が無い
 *       場合、または述語が規定回数内に選出を採用しなかった場合に操作をスキップする (false 返却)。
 * @post 配列版では、引いたメンバーが差し替えられなければ (空・全要素が固定・挿入できる候補が無い)、述語が
 *       無くても規定回数まで別メンバーを引き直す。
 * @post 操作が成功した場合、集合のサイズは変化しない。
 * @complexity 張られた操作の 1 反復あたり、候補集合が要素キー空間の全体なら O(n + f log n)、明示列挙なら
 *             O(m + n + f) (n は集合の要素数、m は候補集合のサイズ、f は固定要素の数。固定要素が無ければ
 *             それぞれ O(n)、O(m + n))。
 *             想定規模は集合の要素数 n = 1〜10⁵ (典型 10〜10²)、候補集合のサイズ m = 1〜10⁵ (典型 10〜10²)、
 *             固定要素の数 f = 0〜10⁵ (典型 0)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
SetReplaceMoveSpec<Accept> SetReplaceMove(const double weight, Accept accept = Accept{}) {
    return {weight, std::move(accept)};
}

/**
 * @brief 集合の配列の 2 メンバー間で要素を交換する (Swap) 操作を記述する。
 * @post 相異なる 2 メンバー k1, k2 を一様に引き、k1 の所属要素のうち k2 へ移せる a と、k2 の所属要素のうち k1 へ
 *       移せる b を一様に引いて、k1 から a を抜いて b を入れ、k2 から b を抜いて a を入れる。移せる要素とは、
 *       出す側の固定要素でなく、受け取る側に所属せず、受け取る側の候補集合に入り、受け取る側の固定要素でないもの
 *       である。どちらかに移せる要素が無いメンバーの対は引き直す。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 述語は
 *        `bool(const VarAccessor&, raden::util::RandomEngine& rng, const auto& peek_refs, Key key1,
 *        const Set<T>& set1, T elem1, Key key2, const Set<T>& set2, T elem2)` を満たすこと。elem1 が key1 から
 *        key2 へ、elem2 が key2 から key1 へ移る。set1 / set2 は操作適用前の値 (型はメンバーの集合の型)。
 * @post 抽選対象のメンバー (差し替えと同じ) が 2 つ未満の場合は操作を張らない。
 * @post 移せる要素のあるメンバーの対が規定回数内に引けなかった場合、または述語が規定回数内に選出を採用
 *       しなかった場合に操作をスキップする (false 返却)。両者は引き直しの回数を共有する。
 * @post 操作が成功した場合、各メンバーのサイズと各要素の所属メンバー数は変化しない。
 * @complexity 張られた操作の 1 反復あたり O(n log max(n, m, f)) (n は関与する集合の要素数、m は受け取る側の
 *             候補集合のサイズ、f は固定要素の数。移せる要素の数え上げで、所属要素ごとに所属・候補・固定を
 *             二分探索する。Erase / Insert に O(n))。
 *             想定規模は関与する集合の要素数 n = 1〜10³ (典型 10〜10²、配列の要素 1 つ分)、
 *             候補集合のサイズ m = 1〜10⁵ (典型 10〜10²)、固定要素の数 f = 0〜10⁵ (典型 0)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
SetSwapMoveSpec<Accept> SetSwapMove(const double weight, Accept accept = Accept{}) {
    return {weight, std::move(accept)};
}

using StandardSetMoveSpec =
    MoveSpec<SetInsertMoveSpec<AcceptSpec<detail::AcceptAll>>, SetEraseMoveSpec<AcceptSpec<detail::AcceptAll>>,
             SetReplaceMoveSpec<AcceptSpec<detail::AcceptAll>>>;

/**
 * @brief 標準ミックス (Insert / Erase / Replace) を指定した合計重みで記述する。
 * @param weight 各操作へ weight / 3 を配る。
 * @note 採用可否述語は付けない。配分や述語を変える場合は Moves() に記述子を並べて指定する。
 */
inline StandardSetMoveSpec StandardSetMoves(const double weight = 1.0) {
    return Moves(SetInsertMove(weight * kSetStandardMoveWeight), SetEraseMove(weight * kSetStandardMoveWeight),
                 SetReplaceMove(weight * kSetStandardMoveWeight));
}

namespace detail {

template <raden::util::StrongIdType T>
std::size_t CountMovableStaticCandidates(const ResolvedSetRules<T>& rules) {
    const Set<T>* const fixed_elems = rules.fixed.elems.get();
    if (!rules.candidates) return rules.elem_space_size - (fixed_elems ? fixed_elems->size() : 0);
    std::size_t fixed_candidates = 0;
    if (fixed_elems) {
        for (const T& elem : *fixed_elems) {
            if (rules.candidates->contains(elem)) ++fixed_candidates;
        }
    }
    return rules.candidates->size() - fixed_candidates;
}

struct SetSizeReach {
    std::size_t floor = 0;
    std::size_t ceiling = 0;
    std::size_t fixed_member_count = 0;
    std::optional<std::size_t> movable_candidates;
};

template <raden::util::StrongIdType T>
SetSizeReach ComputeSetSizeReach(const ResolvedSetRules<T>& rules) {
    SetSizeReach reach;
    reach.fixed_member_count = rules.fixed.members ? rules.fixed.members->size() : 0;
    reach.floor = std::max(rules.min_size, reach.fixed_member_count);
    reach.ceiling = rules.max_size;
    if (!rules.candidates_var.has_value()) {
        reach.movable_candidates = CountMovableStaticCandidates(rules);
        reach.ceiling = std::min(reach.ceiling, reach.fixed_member_count + *reach.movable_candidates);
    }
    return reach;
}

template <raden::util::StrongIdType T>
bool IsSetResizeDegenerate(const ResolvedSetRules<T>& rules) {
    const SetSizeReach reach = ComputeSetSizeReach(rules);
    return reach.floor >= reach.ceiling;
}

template <raden::util::StrongIdType T>
bool IsSetReplaceDegenerate(const ResolvedSetRules<T>& rules) {
    const SetSizeReach reach = ComputeSetSizeReach(rules);
    if (reach.ceiling <= reach.fixed_member_count) return true;
    if (!reach.movable_candidates.has_value()) return false;
    return *reach.movable_candidates <= 1 || reach.floor >= reach.fixed_member_count + *reach.movable_candidates;
}

template <raden::util::StrongIdType T, class C, class Accept>
void RegisterSetInsertMove(Model& model, const Var<C> set_var, const ResolvedSetRules<T>& rules, const double weight,
                           Accept accept) {
    if (!detail::ShouldRegisterMove(weight) || IsSetResizeDegenerate(rules)) return;

    const std::size_t max_size = rules.max_size;
    const std::size_t elem_space_size = rules.elem_space_size;
    const std::optional<Var<Set<T>>> candidates_var = rules.candidates_var;
    const std::shared_ptr<const Set<T>> static_candidates = rules.candidates;

    constexpr std::size_t kAttempts = AttemptsFor<Accept>();

    std::vector<Var<Set<T>>> dynamic_vars;
    if (candidates_var.has_value()) {
        dynamic_vars.push_back(*candidates_var);
    }

    const auto move_fn = [max_size, elem_space_size, static_candidates, fixed = rules.fixed,
                          pred = std::move(accept.pred)](VarAccessor& var_accessor, raden::util::RandomEngine& rng,
                                                         const auto& input_var_refs, const auto& output_var_refs,
                                                         const auto&) -> bool {
        const auto& dynamic_refs = std::get<0>(input_var_refs);
        const auto& [set_ref] = output_var_refs;
        const C& set = var_accessor.GetValue(set_ref);
        const Set<T>* const candidates =
            dynamic_refs.empty() ? static_candidates.get() : &var_accessor.GetValue(dynamic_refs[0]);

        if (set.size() >= max_size) return false;
        const Set<T>* const excluded = fixed.elems.get();
        const std::size_t count = candidates ? CountNonMembersInCandidates(*candidates, set, excluded)
                                             : CountNonMembersInSpace(set, elem_space_size, excluded);
        if (count == 0) return false;

        T elem{};
        bool found = false;
        for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
            const std::size_t rank = rng.DrawInt<std::size_t>(0, count - 1);
            elem = candidates ? NthNonMemberInCandidates(*candidates, set, rank, excluded)
                              : NthNonMemberInSpace(set, rank, excluded);
            if constexpr (!IsAcceptAllV<Accept>) {
                if (!pred(var_accessor, rng, DropFront<1>(input_var_refs), set, elem)) continue;
            }
            found = true;
            break;
        }
        if (!found) return false;

        var_accessor.MutateValue(set_ref).Insert(elem);
        return true;
    };

    model.AddMove(detail::LibraryLabel("set_insert_move"), weight, Track(std::move(dynamic_vars)), accept.peek,
                  Out(set_var), Work(), move_fn);
}

template <raden::util::StrongIdType T, class C, class Accept>
void RegisterSetEraseMove(Model& model, const Var<C> set_var, const ResolvedSetRules<T>& rules, const double weight,
                          Accept accept) {
    if (!detail::ShouldRegisterMove(weight) || IsSetResizeDegenerate(rules)) return;

    const std::size_t min_size = rules.min_size;

    constexpr std::size_t kAttempts = AttemptsFor<Accept>();

    const auto move_fn = [min_size, fixed = rules.fixed, pred = std::move(accept.pred)](
                             VarAccessor& var_accessor, raden::util::RandomEngine& rng, const auto& input_var_refs,
                             const auto& output_var_refs, const auto&) -> bool {
        const auto& [set_ref] = output_var_refs;
        const C& set = var_accessor.GetValue(set_ref);

        if (set.size() <= min_size) return false;
        const Set<T>* const excluded = fixed.elems.get();
        const std::size_t count = CountMembersExcept(set, excluded);
        if (count == 0) return false;

        T elem{};
        bool found = false;
        for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
            elem = NthMemberExcept(set, rng.DrawInt<std::size_t>(0, count - 1), excluded);
            if constexpr (!IsAcceptAllV<Accept>) {
                if (!pred(var_accessor, rng, input_var_refs, set, elem)) continue;
            }
            found = true;
            break;
        }
        if (!found) return false;

        var_accessor.MutateValue(set_ref).Erase(elem);
        return true;
    };

    model.AddMove(detail::LibraryLabel("set_erase_move"), weight, Track(), accept.peek, Out(set_var), Work(), move_fn);
}

template <raden::util::StrongIdType T, class C, class Accept>
void RegisterSetReplaceMove(Model& model, const Var<C> set_var, const ResolvedSetRules<T>& rules, const double weight,
                            Accept accept) {
    if (!detail::ShouldRegisterMove(weight) || IsSetReplaceDegenerate(rules)) return;

    const std::size_t elem_space_size = rules.elem_space_size;
    const std::optional<Var<Set<T>>> candidates_var = rules.candidates_var;
    const std::shared_ptr<const Set<T>> static_candidates = rules.candidates;

    constexpr std::size_t kAttempts = AttemptsFor<Accept>();

    std::vector<Var<Set<T>>> dynamic_vars;
    if (candidates_var.has_value()) dynamic_vars.push_back(*candidates_var);

    const auto move_fn = [elem_space_size, static_candidates, fixed = rules.fixed, pred = std::move(accept.pred)](
                             VarAccessor& var_accessor, raden::util::RandomEngine& rng, const auto& input_var_refs,
                             const auto& output_var_refs, const auto&) -> bool {
        const auto& dynamic_refs = std::get<0>(input_var_refs);
        const auto& [set_ref] = output_var_refs;
        const C& set = var_accessor.GetValue(set_ref);
        const Set<T>* const candidates =
            dynamic_refs.empty() ? static_candidates.get() : &var_accessor.GetValue(dynamic_refs[0]);

        if (set.empty()) return false;
        const Set<T>* const excluded = fixed.elems.get();
        const std::size_t erasable = CountMembersExcept(set, excluded);
        if (erasable == 0) return false;
        const std::size_t count = candidates ? CountNonMembersInCandidates(*candidates, set, excluded)
                                             : CountNonMembersInSpace(set, elem_space_size, excluded);
        if (count == 0) return false;

        T erased_elem{};
        T inserted_elem{};
        bool found = false;
        for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
            erased_elem = NthMemberExcept(set, rng.DrawInt<std::size_t>(0, erasable - 1), excluded);
            const std::size_t rank = rng.DrawInt<std::size_t>(0, count - 1);
            inserted_elem = candidates ? NthNonMemberInCandidates(*candidates, set, rank, excluded)
                                       : NthNonMemberInSpace(set, rank, excluded);
            if constexpr (!IsAcceptAllV<Accept>) {
                if (!pred(var_accessor, rng, DropFront<1>(input_var_refs), set, erased_elem, inserted_elem)) {
                    continue;
                }
            }
            found = true;
            break;
        }
        if (!found) return false;

        C& mutable_set = var_accessor.MutateValue(set_ref);
        mutable_set.Erase(erased_elem);
        mutable_set.Insert(inserted_elem);
        return true;
    };

    model.AddMove(detail::LibraryLabel("set_replace_move"), weight, Track(std::move(dynamic_vars)), accept.peek,
                  Out(set_var), Work(), move_fn);
}

template <raden::util::StrongIdType Key, raden::util::StrongIdType T, class C = Set<T>>
struct SetArrayContext {
    raden::util::IdVector<Key, Var<C>> vars;
    raden::util::IdVector<Key, ResolvedSetRules<T>> resolved;
    raden::util::IdVector<Key, bool> is_movable;
};

inline constexpr std::size_t kSetNoDynamicCandidates = static_cast<std::size_t>(-1);

template <raden::util::StrongIdType Key, raden::util::StrongIdType T>
struct SetMemberEntry {
    Key key{};
    std::shared_ptr<const Set<T>> static_candidates;
    std::size_t dynamic_index = kSetNoDynamicCandidates;
    std::size_t min_size = 0;
    std::size_t max_size = 0;
    SetFixedElems<T> fixed;
};

template <raden::util::StrongIdType Key, raden::util::StrongIdType T, class DynamicRefs>
const Set<T>* SetMemberCandidates(VarAccessor& var_accessor, const DynamicRefs& dynamic_refs,
                                  const SetMemberEntry<Key, T>& entry) {
    if (entry.dynamic_index == kSetNoDynamicCandidates) return entry.static_candidates.get();
    return &var_accessor.GetValue(dynamic_refs[entry.dynamic_index]);
}

template <raden::util::StrongIdType Key, raden::util::StrongIdType T>
raden::util::IdVector<Key, SetMemberEntry<Key, T>> MakeSetEntryLookup(
    const std::vector<SetMemberEntry<Key, T>>& drawable, const std::size_t key_count) {
    raden::util::IdVector<Key, SetMemberEntry<Key, T>> lookup(key_count);
    for (const SetMemberEntry<Key, T>& entry : drawable) {
        lookup[entry.key] = entry;
    }
    return lookup;
}

template <raden::util::StrongIdType Key, class C>
Var<Set<Key>> InsertableKeys(Model& model, const raden::util::IdVector<Key, Var<C>>& set_vars,
                             raden::util::IdVector<Key, std::int64_t> max_sizes) {
    const VarArray<Key, std::int64_t> sizes = detail::ContainerSizes(model, set_vars);
    const auto k = model.Each<Key>();
    return detail::FilterIndexedExpr(model, sizes[k] < detail::ConstLeafOf(std::move(max_sizes)));
}

template <raden::util::StrongIdType Key, class C>
Var<Set<Key>> ErasableKeys(Model& model, const raden::util::IdVector<Key, Var<C>>& set_vars,
                           raden::util::IdVector<Key, std::int64_t> min_sizes) {
    const VarArray<Key, std::int64_t> sizes = detail::ContainerSizes(model, set_vars);
    const auto k = model.Each<Key>();
    return detail::FilterIndexedExpr(model, sizes[k] > detail::ConstLeafOf(std::move(min_sizes)));
}

template <raden::util::StrongIdType Key, raden::util::StrongIdType T, class C, class Exclude>
std::vector<SetMemberEntry<Key, T>> MakeSetDrawableEntries(Model& model, const SetArrayContext<Key, T, C>& array,
                                                           Exclude exclude, std::vector<Var<Set<T>>>& dynamic_vars) {
    std::vector<SetMemberEntry<Key, T>> drawable;
    for (const auto key : array.vars.GetKeys()) {
        if (!array.is_movable[key]) continue;
        const ResolvedSetRules<T>& rules = array.resolved[key];
        const std::optional<Var<Set<T>>> candidates_var = rules.candidates_var;
        if (exclude(rules)) continue;
        SetMemberEntry<Key, T> entry;
        entry.key = key;
        entry.min_size = rules.min_size;
        entry.max_size = rules.max_size;
        entry.fixed = rules.fixed;
        if (candidates_var.has_value()) {
            entry.dynamic_index = dynamic_vars.size();
            dynamic_vars.push_back(*candidates_var);
        } else {
            entry.static_candidates = rules.candidates;
        }
        drawable.push_back(std::move(entry));
    }
    return drawable;
}

template <raden::util::StrongIdType Key, raden::util::StrongIdType T, class C, class Accept>
void RegisterSetInsertMoves(Model& model, const SetArrayContext<Key, T, C>& array, const double weight, Accept accept) {
    if (!detail::ShouldRegisterMove(weight)) return;

    std::vector<Var<Set<T>>> dynamic_vars;
    std::vector<SetMemberEntry<Key, T>> drawable =
        MakeSetDrawableEntries(model, array, IsSetResizeDegenerate<T>, dynamic_vars);
    if (drawable.empty()) return;

    const std::size_t elem_space_size = array.resolved[drawable.front().key].elem_space_size;
    const std::size_t key_count = array.vars.size();

    raden::util::IdVector<Key, std::int64_t> max_sizes(key_count, 0);
    for (const SetMemberEntry<Key, T>& entry : drawable) {
        max_sizes[entry.key] = static_cast<std::int64_t>(entry.max_size);
    }
    const Var<Set<Key>> insertable_var = InsertableKeys(model, array.vars, std::move(max_sizes));

    constexpr std::size_t kAttempts = AttemptsFor<Accept>(true);

    model.AddMove(
        detail::LibraryLabel("set_insert_move"), weight, Track(std::move(dynamic_vars)),
        ConcatPeek(Peek(insertable_var), accept.peek), Out(array.vars), Work(),

        [elem_space_size,
         entries = std::make_shared<const raden::util::IdVector<Key, SetMemberEntry<Key, T>>>(
             MakeSetEntryLookup(drawable, key_count)),
         pred = std::move(accept.pred)](VarAccessor& var_accessor, raden::util::RandomEngine& rng,
                                        const auto& input_var_refs, const auto& output_var_refs, const auto&) -> bool {
            const auto& dynamic_refs = std::get<0>(input_var_refs);
            const auto& insertable_ref = std::get<1>(input_var_refs);
            const auto& [set_refs] = output_var_refs;

            const Set<Key>& insertable_keys = var_accessor.GetValue(insertable_ref);
            if (insertable_keys.empty()) return false;

            for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
                const Key key = insertable_keys[rng.DrawInt<std::size_t>(0, insertable_keys.size() - 1)];
                const SetMemberEntry<Key, T>& entry = (*entries)[key];
                const auto& set_ref = set_refs[entry.key];
                const C& set = var_accessor.GetValue(set_ref);
                const Set<T>* candidates = SetMemberCandidates(var_accessor, dynamic_refs, entry);

                const Set<T>* const excluded = entry.fixed.elems.get();
                const std::size_t count = candidates ? CountNonMembersInCandidates(*candidates, set, excluded)
                                                     : CountNonMembersInSpace(set, elem_space_size, excluded);
                if (count == 0) continue;

                const std::size_t rank = rng.DrawInt<std::size_t>(0, count - 1);
                const T elem = candidates ? NthNonMemberInCandidates(*candidates, set, rank, excluded)
                                          : NthNonMemberInSpace(set, rank, excluded);
                if constexpr (!IsAcceptAllV<Accept>) {
                    if (!pred(var_accessor, rng, DropFront<2>(input_var_refs), set, elem)) continue;
                }
                var_accessor.MutateValue(set_ref).Insert(elem);
                return true;
            }
            return false;
        });
}

template <raden::util::StrongIdType Key, raden::util::StrongIdType T, class C, class Accept>
void RegisterSetEraseMoves(Model& model, const SetArrayContext<Key, T, C>& array, const double weight, Accept accept) {
    if (!detail::ShouldRegisterMove(weight)) return;

    std::vector<Var<Set<T>>> dynamic_vars;
    std::vector<SetMemberEntry<Key, T>> drawable =
        MakeSetDrawableEntries(model, array, IsSetResizeDegenerate<T>, dynamic_vars);
    if (drawable.empty()) return;

    const std::size_t key_count = array.vars.size();

    raden::util::IdVector<Key, std::int64_t> min_sizes(key_count, std::numeric_limits<std::int64_t>::max());
    for (const SetMemberEntry<Key, T>& entry : drawable) {
        min_sizes[entry.key] = static_cast<std::int64_t>(entry.min_size);
    }
    const Var<Set<Key>> erasable_var = ErasableKeys(model, array.vars, std::move(min_sizes));

    const bool redraws = std::ranges::any_of(drawable, [](const SetMemberEntry<Key, T>& entry) {
        return entry.fixed.members != nullptr && entry.fixed.members->size() > entry.min_size;
    });
    const std::size_t attempts = AttemptsFor<Accept>(redraws);

    model.AddMove(
        detail::LibraryLabel("set_erase_move"), weight, Track(), ConcatPeek(Peek(erasable_var), accept.peek),
        Out(array.vars), Work(),

        [attempts,
         entries = std::make_shared<const raden::util::IdVector<Key, SetMemberEntry<Key, T>>>(
             MakeSetEntryLookup(drawable, key_count)),
         pred = std::move(accept.pred)](VarAccessor& var_accessor, raden::util::RandomEngine& rng,
                                        const auto& input_var_refs, const auto& output_var_refs, const auto&) -> bool {
            const auto& erasable_ref = std::get<0>(input_var_refs);
            const auto& [set_refs] = output_var_refs;

            const Set<Key>& erasable_keys = var_accessor.GetValue(erasable_ref);
            if (erasable_keys.empty()) return false;

            for (std::size_t attempt = 0; attempt < attempts; ++attempt) {
                const Key key = erasable_keys[rng.DrawInt<std::size_t>(0, erasable_keys.size() - 1)];
                const SetMemberEntry<Key, T>& entry = (*entries)[key];
                const auto& set_ref = set_refs[entry.key];
                const C& set = var_accessor.GetValue(set_ref);

                const Set<T>* const excluded = entry.fixed.elems.get();
                const std::size_t count = CountMembersExcept(set, excluded);
                if (count == 0) continue;

                const T elem = NthMemberExcept(set, rng.DrawInt<std::size_t>(0, count - 1), excluded);
                if constexpr (!IsAcceptAllV<Accept>) {
                    if (!pred(var_accessor, rng, DropFront<1>(input_var_refs), set, elem)) continue;
                }
                var_accessor.MutateValue(set_ref).Erase(elem);
                return true;
            }
            return false;
        });
}

template <raden::util::StrongIdType Key, raden::util::StrongIdType T, class C, class Accept>
void RegisterSetReplaceMoves(Model& model, const SetArrayContext<Key, T, C>& array, const double weight,
                             Accept accept) {
    if (!detail::ShouldRegisterMove(weight)) return;

    std::vector<Var<Set<T>>> dynamic_vars;
    std::vector<SetMemberEntry<Key, T>> drawable =
        MakeSetDrawableEntries(model, array, IsSetReplaceDegenerate<T>, dynamic_vars);
    if (drawable.empty()) return;

    const std::size_t elem_space_size = array.resolved[drawable.front().key].elem_space_size;
    constexpr std::size_t kAttempts = AttemptsFor<Accept>(true);

    model.AddMove(
        detail::LibraryLabel("set_replace_move"), weight, Track(std::move(dynamic_vars)), accept.peek, Out(array.vars),
        Work(),

        [elem_space_size, entries = std::make_shared<const std::vector<SetMemberEntry<Key, T>>>(std::move(drawable)),
         pred = std::move(accept.pred)](VarAccessor& var_accessor, raden::util::RandomEngine& rng,
                                        const auto& input_var_refs, const auto& output_var_refs, const auto&) -> bool {
            const auto& dynamic_refs = std::get<0>(input_var_refs);
            const auto& [set_refs] = output_var_refs;

            for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
                const auto& entry = (*entries)[rng.DrawInt<std::size_t>(0, entries->size() - 1)];
                const auto& set_ref = set_refs[entry.key];
                const C& set = var_accessor.GetValue(set_ref);
                const Set<T>* candidates = SetMemberCandidates(var_accessor, dynamic_refs, entry);

                if (set.empty()) continue;
                const Set<T>* const excluded = entry.fixed.elems.get();
                const std::size_t erasable = CountMembersExcept(set, excluded);
                if (erasable == 0) continue;
                const std::size_t count = candidates ? CountNonMembersInCandidates(*candidates, set, excluded)
                                                     : CountNonMembersInSpace(set, elem_space_size, excluded);
                if (count == 0) continue;

                const T erased_elem = NthMemberExcept(set, rng.DrawInt<std::size_t>(0, erasable - 1), excluded);
                const std::size_t rank = rng.DrawInt<std::size_t>(0, count - 1);
                const T inserted_elem = candidates ? NthNonMemberInCandidates(*candidates, set, rank, excluded)
                                                   : NthNonMemberInSpace(set, rank, excluded);
                if constexpr (!IsAcceptAllV<Accept>) {
                    if (!pred(var_accessor, rng, DropFront<1>(input_var_refs), set, erased_elem, inserted_elem)) {
                        continue;
                    }
                }
                C& mutable_set = var_accessor.MutateValue(set_ref);
                mutable_set.Erase(erased_elem);
                mutable_set.Insert(inserted_elem);
                return true;
            }
            return false;
        });
}

template <raden::util::StrongIdType Key, raden::util::StrongIdType T, class C, class Accept>
void RegisterSetSwapMoves(Model& model, const SetArrayContext<Key, T, C>& array, const double weight, Accept accept) {
    if (!detail::ShouldRegisterMove(weight)) return;

    std::vector<Var<Set<T>>> dynamic_vars;
    std::vector<SetMemberEntry<Key, T>> drawable =
        MakeSetDrawableEntries(model, array, IsSetReplaceDegenerate<T>, dynamic_vars);
    if (drawable.size() < 2) return;

    model.AddMove(
        detail::LibraryLabel("set_swap_move"), weight, Track(std::move(dynamic_vars)), accept.peek, Out(array.vars),
        Work(),

        [entries = std::make_shared<const std::vector<SetMemberEntry<Key, T>>>(std::move(drawable)),
         pred = std::move(accept.pred)](VarAccessor& var_accessor, raden::util::RandomEngine& rng,
                                        const auto& input_var_refs, const auto& output_var_refs, const auto&) -> bool {
            const auto& dynamic_refs = std::get<0>(input_var_refs);
            const auto& [set_refs] = output_var_refs;
            constexpr std::size_t kAttempts = AttemptsFor<Accept>(true);
            for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
                const auto [i, j] = rng.DrawTwoDistinctInts<std::size_t>(0, entries->size() - 1);
                const SetMemberEntry<Key, T>& entry1 = (*entries)[i];
                const SetMemberEntry<Key, T>& entry2 = (*entries)[j];
                const C& set1 = var_accessor.GetValue(set_refs[entry1.key]);
                const C& set2 = var_accessor.GetValue(set_refs[entry2.key]);
                const SetSwapSide<T, C> side1{&set1, SetMemberCandidates(var_accessor, dynamic_refs, entry1),
                                              entry1.fixed.elems.get()};
                const SetSwapSide<T, C> side2{&set2, SetMemberCandidates(var_accessor, dynamic_refs, entry2),
                                              entry2.fixed.elems.get()};

                const std::size_t count1 = CountMovableAcross(side1, side2);
                if (count1 == 0) continue;
                const std::size_t count2 = CountMovableAcross(side2, side1);
                if (count2 == 0) continue;
                const T elem1 = NthMovableAcross(side1, side2, rng.DrawInt<std::size_t>(0, count1 - 1));
                const T elem2 = NthMovableAcross(side2, side1, rng.DrawInt<std::size_t>(0, count2 - 1));
                if constexpr (!IsAcceptAllV<Accept>) {
                    if (!pred(var_accessor, rng, DropFront<1>(input_var_refs), entry1.key, set1, elem1, entry2.key,
                              set2, elem2)) {
                        continue;
                    }
                }
                C& mutable_set1 = var_accessor.MutateValue(set_refs[entry1.key]);
                mutable_set1.Erase(elem1);
                mutable_set1.Insert(elem2);
                C& mutable_set2 = var_accessor.MutateValue(set_refs[entry2.key]);
                mutable_set2.Erase(elem2);
                mutable_set2.Insert(elem1);
                return true;
            }
            return false;
        });
}

template <raden::util::StrongIdType T, class S>
SetFixedElems<T> ResolveSetFixedElems(Model& model, const std::optional<Const<Set<T>>>& fixed_elems, const S& set) {
    if (fixed_elems.has_value()) {
        CheckIssuer(Issuer::Of(fixed_elems->GetModelId()), model.GetModelId(), "固定要素の集合",
                    detail::IssuedKind::Const);
    }
    if (!FixesAnyKey(fixed_elems)) return {};

    const Set<T>& fixed_set = fixed_elems->Value();

    std::vector<T> members;
    members.reserve(fixed_set.size());
    for (const T& elem : fixed_set) {
        if (set.contains(elem)) members.push_back(elem);
    }

    SetFixedElems<T> fixed;
    fixed.elems = fixed_elems->SharedValue();
    fixed.members = model.InternConstant(Set<T>(std::move(members))).value;
    return fixed;
}

template <raden::util::StrongIdType T>
void ThrowIfFixedElemsExceedMax(const SetFixedElems<T>& fixed, const std::size_t max_size,
                                const std::string& var_name) {
    if (fixed.members == nullptr || fixed.members->size() <= max_size) return;
    throw raden::util::Exception(
        "所属する固定要素だけでサイズ上限を超えています (固定と契約の矛盾)。var_name = " + var_name +
        " 所属する固定要素の数 = " + std::to_string(fixed.members->size()) + " max_size = " + std::to_string(max_size));
}

template <raden::util::StrongIdType T>
void ThrowIfSizeRangeUnreachable(const SetFixedElems<T>& fixed, const Set<T>* candidates,
                                 const std::size_t elem_space_size, const std::size_t min_size,
                                 const std::size_t max_size, const std::string& var_name) {
    ThrowIfFixedElemsExceedMax(fixed, max_size, var_name);
    const std::size_t candidate_count = candidates != nullptr ? candidates->size() : elem_space_size;
    std::size_t reachable = candidate_count;
    if (fixed.elems != nullptr) {
        std::size_t fixed_candidates = 0;
        if (candidates == nullptr) {
            fixed_candidates = fixed.elems->size();
        } else {
            for (const T& elem : *candidates) {
                if (fixed.elems->contains(elem)) ++fixed_candidates;
            }
        }
        reachable = fixed.members->size() + (candidate_count - fixed_candidates);
    }
    if (!(min_size <= reachable)) [[unlikely]] {
        throw raden::util::Exception("サイズ下限へ届く要素が足りません。var_name = " + var_name +
                                         " 届く最大のサイズ = " + std::to_string(reachable) +
                                         " min_size = " + std::to_string(min_size));
    }
}

template <raden::util::StrongIdType T, class C>
ResolvedSetRules<T> ResolveSetRules(Model& model, const Var<C> set_var, const SetMoveRules<T>& rules,
                                    const bool movable) {
    using Resolved = ResolvedSetRules<T>;

    const C& set = detail::MoveOutputAccess::InitialValue(model, set_var);
    const KeySpace<T> elem_space = GetElemSpaceForSetRules<T>(model);
    const std::string var_name = model.GetName(set_var);
    ThrowIfFollowUnusable(rules.candidate_follow, std::holds_alternative<Var<Set<T>>>(rules.candidates), var_name);
    const SetFixedElems<T> fixed = ResolveSetFixedElems(model, rules.fixed_elems, set);

    const auto resolve_max = [&](const std::size_t default_max) {
        return std::min(rules.max_size.value_or(default_max), elem_space.size());
    };

    const auto check_initial = [&](const Set<T>* candidates, const std::size_t min_size, const std::size_t max_size) {
        ThrowIfInitialValueViolatesRules(
            movable, var_name, DescribeSetRulesViolation(set, candidates, min_size, max_size, fixed.elems.get()));
    };

    return raden::util::VisitVariant(
        rules.candidates,
        [&](WholeKeySpace) -> Resolved {
            const std::size_t resolved_max = resolve_max(elem_space.size());
            ThrowIfSizeRangeInvalid(rules.min_size, resolved_max, var_name);
            ThrowIfSizeRangeUnreachable<T>(fixed, nullptr, elem_space.size(), rules.min_size, resolved_max, var_name);
            check_initial(nullptr, rules.min_size, resolved_max);
            return {nullptr, std::nullopt, elem_space.size(), rules.min_size, resolved_max, fixed};
        },
        [&](const Const<Set<T>>& candidates) -> Resolved {
            CheckIssuer(Issuer::Of(candidates.GetModelId()), model.GetModelId(), "集合の候補集合",
                        detail::IssuedKind::Const);
            if (candidates.Value().empty()) [[unlikely]] {
                throw raden::util::Exception("候補集合が空です。var_name = " + var_name);
            }
            const Set<T>& candidate_set = candidates.Value();

            const std::size_t candidate_count = candidate_set.size();
            const std::size_t resolved_max = resolve_max(candidate_count);
            ThrowIfSizeRangeInvalid(rules.min_size, resolved_max, var_name);
            ThrowIfSizeRangeUnreachable(fixed, &candidate_set, elem_space.size(), rules.min_size, resolved_max,
                                        var_name);
            check_initial(&candidate_set, rules.min_size, resolved_max);

            std::shared_ptr<const Set<T>> interned_candidates;
            if (candidate_count != elem_space.size()) {
                interned_candidates = candidates.SharedValue();
            }
            return {
                std::move(interned_candidates), std::nullopt, elem_space.size(), rules.min_size, resolved_max, fixed};
        },
        [&](const Var<Set<T>> candidates_var) -> Resolved {
            const std::size_t resolved_max = resolve_max(elem_space.size());
            ThrowIfSizeRangeInvalid(rules.min_size, resolved_max, var_name);

            if (model.GetVarKind(candidates_var) == VarKind::Derived) {
                ThrowIfFixedElemsExceedMax(fixed, resolved_max, var_name);
                check_initial(nullptr, rules.min_size, resolved_max);
                AddDeferredSetCandidatesCheck(model, set_var, candidates_var, elem_space, fixed, var_name, movable);
            } else {
                const Set<T>& candidates = detail::DefinitionValueAccess::Get(model, candidates_var);
                if (candidates.empty()) [[unlikely]] {
                    throw raden::util::Exception("登録時点の候補集合が空です。var_name = " + var_name);
                }
                ThrowIfSizeRangeUnreachable(fixed, &candidates, elem_space.size(), rules.min_size, resolved_max,
                                            var_name);
                check_initial(&candidates, rules.min_size, resolved_max);
            }
            if (movable) {
                AddSetCandidatesFollower(model, set_var, candidates_var, rules.min_size, fixed, rules.candidate_follow);
            }
            return {nullptr, candidates_var, elem_space.size(), rules.min_size, resolved_max, fixed};
        });
}

template <raden::util::StrongIdType T, class C, class M>
void ApplySetMove(Model& model, const Var<C> set_var, const ResolvedSetRules<T>& rules, const M& move) {
    static_assert(!kIsMoveOf<M, SetArrayMoveKind>,
                  "複数のメンバーをまたぐ操作は、配列版の AddSetMoves (変数群) にのみ指定できます。");
    static_assert(kIsMoveOf<M, SetMoveKind>, "集合の決定変数には集合の操作記述子のみ指定できます。");
    MoveRegistrar<M>::Register(model, set_var, rules, move);
}

template <class Accept>
struct MoveRegistrar<SetInsertMoveSpec<Accept>> {
    template <raden::util::StrongIdType T, class C>
    static void Register(Model& model, const Var<C> set_var, const ResolvedSetRules<T>& rules,
                         const SetInsertMoveSpec<Accept>& move) {
        RegisterSetInsertMove(model, set_var, rules, move.weight, move.accept);
    }

    template <raden::util::StrongIdType Key, raden::util::StrongIdType T, class C>
    static void Register(Model& model, const SetArrayContext<Key, T, C>& array, const SetInsertMoveSpec<Accept>& move) {
        RegisterSetInsertMoves(model, array, move.weight, move.accept);
    }
};

template <class Accept>
struct MoveRegistrar<SetEraseMoveSpec<Accept>> {
    template <raden::util::StrongIdType T, class C>
    static void Register(Model& model, const Var<C> set_var, const ResolvedSetRules<T>& rules,
                         const SetEraseMoveSpec<Accept>& move) {
        RegisterSetEraseMove(model, set_var, rules, move.weight, move.accept);
    }

    template <raden::util::StrongIdType Key, raden::util::StrongIdType T, class C>
    static void Register(Model& model, const SetArrayContext<Key, T, C>& array, const SetEraseMoveSpec<Accept>& move) {
        RegisterSetEraseMoves(model, array, move.weight, move.accept);
    }
};

template <class Accept>
struct MoveRegistrar<SetReplaceMoveSpec<Accept>> {
    template <raden::util::StrongIdType T, class C>
    static void Register(Model& model, const Var<C> set_var, const ResolvedSetRules<T>& rules,
                         const SetReplaceMoveSpec<Accept>& move) {
        RegisterSetReplaceMove(model, set_var, rules, move.weight, move.accept);
    }

    template <raden::util::StrongIdType Key, raden::util::StrongIdType T, class C>
    static void Register(Model& model, const SetArrayContext<Key, T, C>& array,
                         const SetReplaceMoveSpec<Accept>& move) {
        RegisterSetReplaceMoves(model, array, move.weight, move.accept);
    }
};

template <class Accept>
struct MoveRegistrar<SetSwapMoveSpec<Accept>> {
    template <raden::util::StrongIdType Key, raden::util::StrongIdType T, class C>
    static void Register(Model& model, const SetArrayContext<Key, T, C>& array, const SetSwapMoveSpec<Accept>& move) {
        RegisterSetSwapMoves(model, array, move.weight, move.accept);
    }
};

template <raden::util::StrongIdType T, class C, class... M>
void ApplySetMoves(Model& model, const Var<C> set_var, const ResolvedSetRules<T>& rules, const MoveSpec<M...>& moves) {
    std::apply([&](const M&... move) { (ApplySetMove(model, set_var, rules, move), ...); }, moves.tuple_);
}

template <raden::util::StrongIdType Key, raden::util::StrongIdType T, class C, class... M>
void ApplySetArrayMoves(Model& model, const SetArrayContext<Key, T, C>& array, const MoveSpec<M...>& moves) {
    static_assert(((kIsMoveOf<M, SetMoveKind> || kIsMoveOf<M, SetArrayMoveKind>) && ...),
                  "集合の決定変数には集合の操作記述子のみ指定できます。");
    std::apply([&](const M&... move) { (MoveRegistrar<M>::Register(model, array, move), ...); }, moves.tuple_);
}
}  // namespace detail

/**
 * @brief Model::AddDecisionVar で宣言済みの集合変数へ、契約の候補集合とサイズ範囲を保つ操作を張る。
 * @tparam TStorage 集合の記憶域の型 (`Set` か `BitmapSet` か。引数から推論する)。
 * @post moves の指定に従い集合の操作ノードが登録される。その操作にとって縮退している契約ではそのノードを
 *   登録しない。静的な候補集合 (キー空間全体か `Const`) では、固定でない候補の数を c、所属する固定要素の数を
 *   p として、届くサイズの範囲を [max(min_size, p), min(max_size, p + c)] とする (動的候補集合では上端を
 *   max_size とし、c を数えない)。Insert と Erase は、この範囲が 1 点以下なら縮退する。Replace は、範囲の
 *   上端が p 以下のとき、または静的な候補集合で c が 1 以下か範囲の下端が p + c 以上のときに縮退する。
 * @throws raden::util::Exception moves の記述子の weight が負・NaN・±Inf の場合 (登録時、常時検査)。
 * @throws raden::util::Exception var が model 以外のモデルで発行されたか、派生変数の場合 (登録時)。
 * @throws raden::util::Exception 要素 ID 型 T のキー空間が model に未宣言か空の場合 (登録時)。
 * @throws raden::util::Exception rules の定数の欄 (候補集合・固定要素) が未発行か、model
 * 以外のモデルで発行された場合 (登録時)。
 * @throws raden::util::Exception 変数の初期値が契約を満たさない場合、または契約が満たせない構成の場合
 *   (登録時)。
 * @throws raden::util::Exception 候補集合が空の場合 (`Const` と決定変数は登録時)。派生変数の候補集合は
 *   初期伝播の完了時 (初期解が制約を満たすときに限る) に照合し、空の場合、要素のキー空間の外の要素を含む場合、
 *   または初期値の固定でない要素が候補集合の外にある場合に送出する。
 * @note 動的候補集合との照合は、候補集合が決定変数なら登録時点の値に対して行う。派生変数の場合は登録時点の
 *   値は伝播前の初期値なので、サイズ範囲だけを登録時に照合し、候補集合との包含は初期伝播の完了時に照合する
 *   (初期解が制約を満たすときに限る。違反すれば先に実行不能を返し、照合は行わない)。実行時の候補集合への追随は
 *   rules の candidate_follow で選ぶ。
 * @note 契約の照合と追随ノードの登録は moves が空でも行う。
 * @note 同じ変数へは 1 度だけ呼ぶ (複数回の呼び出しは非推奨)。2 度目以降の呼び出しは追随ノードを張らず、
 *   最初の呼び出しのものを使う。
 * @note Debug では、規則を Move の契約 "set_moves"
 *   (`Model::AddMoveContract`) として張る。同じ変数を書く別の Move が契約を破れば、その手の後で
 *   破った Move を名指して送出する。
 */
template <raden::util::StrongIdType T, MoveSpecType MovesT = StandardSetMoveSpec,
          class TStorage = detail::SetStorage<T>>
void AddSetMoves(Model& model, const Var<Set<T, TStorage>> var, const SetMoveRules<T>& rules = {},
                 const MovesT& moves = StandardSetMoves()) {
    const detail::ResolvedSetRules<T> resolved = detail::ResolveSetRules<T>(model, var, rules, true);
    detail::AddSetRulesContract(model, var, resolved);
    detail::ApplySetMoves(model, var, resolved, moves);
}

/**
 * @brief 宣言済みの集合変数配列へ群の操作を張る。キーごとに独立した集合の決定を束ねる。
 *
 * メンバーどうしの要素には何の関係も課さない (要素が全体で一意な集合群には PartitionSet を使う)。契約は
 * メンバーごとに単一版と同じく照合し、動的候補集合への追随は可動メンバーにだけ張る。初期値が契約を満たさない
 * メンバーがあれば、可動か固定かによらず送出する。
 *
 * 操作ノードは記述子 1 つにつき束全体へ 1 つ張られ (群登録)、駆動時に抽選対象のメンバーを一様に引いてから
 * そのメンバーの契約で選出する。moves の weight はそのまま群ノードの重みになり、メンバー数では割らない。
 * 抽選対象は可動メンバーのうち、その操作にとって縮退しているメンバーを除いたものである。
 * @tparam TStorage メンバーの集合の記憶域の型 (`Set` か `BitmapSet` か。引数から推論する)。
 * @post moves の指定に従い群操作ノードが登録される。ある操作の抽選対象が空なら、その群ノードだけ登録しない。
 *   空の配列には何も登録しない。
 * @throws raden::util::Exception moves の記述子の weight が負・NaN・±Inf の場合 (登録時、常時検査)。
 * @throws raden::util::Exception rules の定数の欄 (fixed_keys・候補集合・固定要素) が未発行か、model
 * 以外のモデルで発行された場合 (登録時)。
 * @throws raden::util::Exception vars の発行元が model と違う場合 (未発行の配列を含む)、rules.members が空でなく
 *   vars と要素数が一致しない場合、rules.fixed_keys がメンバーの範囲外のキーを含む場合、または各メンバーの契約の
 *   解決に失敗した場合 (透過。vars が空でなければ、要素 ID 型 T のキー空間が model に未宣言か空の場合を含む)。
 * @throws raden::util::Exception メンバーの候補集合が空の場合と、派生変数の候補集合を初期伝播の完了時に照合して
 *   満たさない場合 (単一版と同じ。固定メンバーを含む)。
 * @complexity O(メンバー数 + |fixed_keys| + 各メンバーの契約解決)。
 * @note 同じ変数へは 1 度だけ呼ぶ (複数回の呼び出しは非推奨)。2 度目以降の呼び出しは追随ノードを張らず、
 *   最初の呼び出しのものを使う。
 * @note Debug では、可動メンバーごとに規則を Move の契約 "set_moves"
 *   (`Model::AddMoveContract`) として張る。同じ変数を書く別の Move が契約を破れば、その手の後で
 *   破った Move を名指して送出する。
 */
template <raden::util::StrongIdType Key, raden::util::StrongIdType T, MoveSpecType MovesT = StandardSetMoveSpec,
          class TStorage = detail::SetStorage<T>>
void AddSetMoves(Model& model, const VarArray<Key, Set<T, TStorage>>& vars, const SetArrayMoveRules<Key, T>& rules = {},
                 const MovesT& moves = StandardSetMoves()) {
    model.CheckHandleModelId(vars);
    const bool all_default = rules.members.empty();
    if (!all_default && vars.size() != rules.members.size()) [[unlikely]] {
        throw raden::util::Exception(
            "集合変数と契約のメンバー数が一致しません (全メンバーを契約無しにするなら members を空にする)。変数=" +
            std::to_string(vars.size()) + " 契約=" + std::to_string(rules.members.size()));
    }

    detail::SetArrayContext<Key, T, Set<T, TStorage>> array;
    array.vars = detail::VarsOf(vars);
    array.is_movable = detail::MakeMovableFlags(model.GetModelId(), rules.fixed_keys, vars.size(),
                                                detail::FirstMemberLabel(model, vars));
    detail::CheckMoveSpecWeights(moves);
    if (vars.empty()) return;
    array.resolved.reserve(vars.size());
    const SetMoveRules<T> default_rules{};
    for (const auto key : vars.GetKeys()) {
        const SetMoveRules<T>& member_rules = all_default ? default_rules : rules.members[key];
        array.resolved.push_back(detail::ResolveSetRules<T>(model, vars[key], member_rules, array.is_movable[key]));
        if (array.is_movable[key]) detail::AddSetRulesContract(model, vars[key], array.resolved[key]);
    }
    detail::ApplySetArrayMoves(model, array, moves);
}

}  // namespace raden::cbls

#endif  // RADEN_CBLS_SET_MOVE_H
