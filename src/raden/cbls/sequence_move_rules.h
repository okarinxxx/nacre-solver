#ifndef RADEN_CBLS_SEQUENCE_MOVE_RULES_H
#define RADEN_CBLS_SEQUENCE_MOVE_RULES_H

#include <cstddef>
#include <memory>
#include <optional>

#include "raden/cbls/decision_spec.h"
#include "raden/cbls/order_relations.h"
#include "raden/cbls/set.h"
#include "raden/cbls/var.h"
#include "raden/util/id_vector.h"
#include "raden/util/strong_id.h"

namespace raden::cbls {

/** @brief 可変長列へ張る操作の契約。 */
template <raden::util::StrongIdType T>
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
template <raden::util::StrongIdType Key, raden::util::StrongIdType T>
struct SequenceArrayMoveRules {
    /** @brief 空なら全員が既定の契約。 */
    raden::util::IdVector<Key, SequenceMoveRules<T>> members;
    /** @brief 操作を張らないキー */
    std::optional<Const<Set<Key>>> fixed_keys{};
};

namespace detail {

template <raden::util::StrongIdType T>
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

}  // namespace raden::cbls

#endif  // RADEN_CBLS_SEQUENCE_MOVE_RULES_H
