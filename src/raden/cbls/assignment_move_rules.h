#ifndef RADEN_CBLS_ASSIGNMENT_MOVE_RULES_H
#define RADEN_CBLS_ASSIGNMENT_MOVE_RULES_H

#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

#include "raden/cbls/assignment_value.h"
#include "raden/cbls/decision_spec.h"
#include "raden/cbls/set.h"
#include "raden/cbls/var.h"
#include "raden/util/hash.h"
#include "raden/util/id_vector.h"
#include "raden/util/strong_id.h"
#include "raden/util/traits.h"

namespace raden::cbls {

/**
 * @brief 多対一割当の値型: 値キー (StrongId) か、未割当を取りうるその optional。
 * @tparam A 判定対象の型。
 */
template <class A>
concept ManyToOneAssignmentValue =
    raden::util::StrongIdType<A> ||
    (raden::util::IsOptionalV<A> && raden::util::StrongIdType<typename A::value_type>);

/**
 * @brief 多対一割当の変数へ張る操作の契約。割当変数がとりうる値の候補 (値キー空間の全体、静的な明示列挙、
 *        実行時に変化する集合変数のいずれか) と、動的候補集合の追随の仕方 (Draw / Scan) を規定する。
 * @tparam T 割当変数の値型 (StrongIdType を満たす値キー型)。未割当を取りうる割当は下の特殊化を使う。
 */
template <ManyToOneAssignmentValue T>
struct ManyToOneAssignmentMoveRules {
    CandidateSpec<T> candidates{};
    CandidateFollow candidate_follow{};
};

template <raden::util::StrongIdType U>
struct ManyToOneAssignmentMoveRules<std::optional<U>> {
    CandidateSpec<U> candidates{};
    CandidateFollow candidate_follow{};
    bool allow_unassigned = true;
};

/**
 * @brief 多対一割当の配列へ張る操作の契約。契約はメンバーごとに並べて受ける。`members` が空なら全メンバーが契約無し。
 * @tparam Key StrongIdType を満たすキー型。
 * @tparam T 割当変数の値型 (値キー型か、その optional)。
 */
template <raden::util::StrongIdType Key, ManyToOneAssignmentValue T>
struct ManyToOneAssignmentArrayMoveRules {
    raden::util::IdVector<Key, ManyToOneAssignmentMoveRules<T>> members;
    std::optional<Const<Set<Key>>> fixed_keys{};
};

namespace detail {

template <raden::util::StrongIdType T>
struct ResolvedManyToOneAssignmentRules {
    std::shared_ptr<const Set<T>> candidates;
    std::optional<Var<Set<T>>> candidates_var;
    std::size_t value_space_size = 0;
    bool allow_unassigned = false;
};

}  // namespace detail

/**
 * @brief 一対一割当 (全単射) の変数群へ張る操作の契約。規定するのはどのキーへ操作を張らないか (固定キー) だけである。
 * @tparam Key StrongIdType を満たすキー型。
 */
template <raden::util::StrongIdType Key>
struct OneToOneAssignmentMoveRules {
    std::optional<Const<Set<Key>>> fixed_keys{};
};

namespace detail {

template <raden::util::StrongIdType Key>
struct ResolvedOneToOneAssignmentRules {
    std::shared_ptr<const Set<Key>> movable_keys;
    std::size_t movable_key_count = 0;
    std::size_t value_space_size = 0;
};

}  // namespace detail

}  // namespace raden::cbls

#endif  // RADEN_CBLS_ASSIGNMENT_MOVE_RULES_H
