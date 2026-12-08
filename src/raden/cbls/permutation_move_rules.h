#ifndef RADEN_CBLS_PERMUTATION_MOVE_RULES_H
#define RADEN_CBLS_PERMUTATION_MOVE_RULES_H

#include <cstddef>
#include <optional>

#include "raden/cbls/order_relations.h"
#include "raden/util/strong_id.h"

namespace raden::cbls {

/**
 * @brief 固定長順列へ張る操作の契約。
 *
 * 固定接頭辞の要素は探索を通じて位置も並びも変わらない。
 */
template <raden::util::StrongIdType T>
struct PermutationMoveRules {
    /** @brief 操作対象外とする先頭要素数。0 なら全要素が可動 */
    std::size_t fixed_prefix_len = 0;
    /** @brief 並びが守る前後関係。nullopt なら前後関係なし */
    std::optional<OrderRelations<T>> relations{};
};

}  // namespace raden::cbls

#endif  // RADEN_CBLS_PERMUTATION_MOVE_RULES_H
