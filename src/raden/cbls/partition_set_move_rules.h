#ifndef RADEN_CBLS_PARTITION_SET_MOVE_RULES_H
#define RADEN_CBLS_PARTITION_SET_MOVE_RULES_H

#include <optional>

#include "raden/cbls/set.h"
#include "raden/cbls/var_array.h"
#include "raden/util/strong_id.h"

namespace raden::cbls {

/**
 * @brief 分割ブロック群へ張る操作の契約。省略 (`{}`) は全ブロック可動・制限なし。
 *
 * @post 固定ブロックの内容は探索を通じて初期値のまま変わらない。
 * @post 要素の行き先は、その要素の候補ブロックのうち可動なものに限る。
 * @note 固定ブロックに居る要素には候補ブロックが効かない。
 */
template <raden::util::StrongIdType Key, raden::util::StrongIdType T>
struct PartitionSetMoveRules {
    /** @brief 操作を張らないキー */
    std::optional<Const<Set<Key>>> fixed_keys{};
    /** @brief 要素ごとに置いてよいブロックの集合。nullopt の要素はどの可動ブロックへも置ける */
    std::optional<ConstArray<T, std::optional<Set<Key>>>> candidate_blocks{};
};

}  // namespace raden::cbls

#endif  // RADEN_CBLS_PARTITION_SET_MOVE_RULES_H
