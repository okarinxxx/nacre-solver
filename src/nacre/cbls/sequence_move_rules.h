#ifndef NACRE_CBLS_SEQUENCE_MOVE_RULES_H
#define NACRE_CBLS_SEQUENCE_MOVE_RULES_H

#include <cstddef>
#include <memory>
#include <optional>

#include "nacre/cbls/decision_spec.h"
#include "nacre/cbls/order_relations.h"
#include "nacre/cbls/set.h"
#include "nacre/cbls/var.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/strong_id.h"

namespace nacre::cbls {

/** @brief 可変長列へ張る操作の契約。 */
template <nacre::util::StrongIdType T>
struct SequenceMoveRules {
    CandidateSpec<T> candidates{};
    std::size_t min_size = 0;
    /** @brief 省略時は、固定接頭辞の長さ + 接頭辞の外にある候補の数。動的候補集合では要素キー空間のサイズ。 */
    std::optional<std::size_t> max_size{};
    /** @brief 先頭のこの数の要素は操作の対象外で、探索を通じて位置も並びも変わらない。 */
    std::size_t fixed_prefix_len = 0;
    /** @brief 並びが守る前後関係。 */
    std::optional<OrderRelations<T>> relations{};
    CandidateFollow candidate_follow{};
};

/** @brief 可変長列の配列へ張る操作の契約。 */
template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T>
struct SequenceArrayMoveRules {
    /** @brief 空なら全員が既定の契約。 */
    nacre::util::IdVector<Key, SequenceMoveRules<T>> members;
    /** @brief 操作を張らないキー */
    std::optional<Const<Set<Key>>> fixed_keys{};
};

namespace detail {

template <nacre::util::StrongIdType T>
struct ResolvedSequenceRules {
    std::shared_ptr<const Set<T>> candidates;
    std::optional<Var<Set<T>>> candidates_var;
    std::size_t elem_space_size = 0;
    std::size_t min_size = 0;
    std::size_t max_size = 0;
    std::size_t fixed_prefix_len = 0;
    std::size_t movable_candidate_count = 0;
};

}  // namespace detail

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_SEQUENCE_MOVE_RULES_H
