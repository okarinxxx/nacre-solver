#ifndef RADEN_CBLS_PARTITION_SEQUENCE_MOVE_RULES_H
#define RADEN_CBLS_PARTITION_SEQUENCE_MOVE_RULES_H

#include <cstddef>
#include <optional>

#include "raden/cbls/order_relations.h"
#include "raden/cbls/set.h"
#include "raden/cbls/var_array.h"
#include "raden/util/id_vector.h"
#include "raden/util/strong_id.h"

namespace raden::cbls {

/**
 * @brief 分割を成す列の配列へ張る操作の契約。
 *
 * @post 固定キーの列の並びは探索を通じて初期値のまま変わらない。
 * @post 固定接頭辞の要素は列を移らず、列の中の位置も変わらない。候補ブロックは接頭辞の要素に効かない。
 * @post 各列の中で、その列に並ぶ要素どうしの前後関係 (閉包) を保つ。異なる列に並ぶ要素どうしの関係は見ない。
 */
template <raden::util::StrongIdType Key, raden::util::StrongIdType T>
struct PartitionSequenceMoveRules {
    std::optional<Const<Set<Key>>> fixed_keys{};
    /** @brief 要素ごとに置いてよい列の集合。nullopt の要素はどの可動な列へも置ける */
    std::optional<ConstArray<T, std::optional<Set<Key>>>> candidate_blocks{};
    /** @brief 省略は全列 0 */
    std::optional<ConstArray<Key, std::size_t>> fixed_prefix_lens{};
    std::optional<OrderRelations<T>> relations{};
};

}  // namespace raden::cbls

#endif  // RADEN_CBLS_PARTITION_SEQUENCE_MOVE_RULES_H
