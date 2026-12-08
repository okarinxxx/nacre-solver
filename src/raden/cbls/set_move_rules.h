#ifndef RADEN_CBLS_SET_MOVE_RULES_H
#define RADEN_CBLS_SET_MOVE_RULES_H

#include <cstddef>
#include <memory>
#include <optional>
#include <vector>

#include "raden/cbls/decision_spec.h"
#include "raden/cbls/set.h"
#include "raden/cbls/var.h"
#include "raden/util/id_vector.h"
#include "raden/util/strong_id.h"

namespace raden::cbls {

template <raden::util::StrongIdType T>
struct SetMoveRules {
    /** @brief 固定要素には効かない (候補集合の外の要素を所属のまま固定してよい)。 */
    CandidateSpec<T> candidates{};
    std::size_t min_size = 0;
    /** @brief 既定は静的な明示列挙では候補数、それ以外では要素キー空間のサイズ。 */
    std::optional<std::size_t> max_size{};
    /**
     * @brief 所属を初期値のまま固定する要素。所属していれば取り除かれず、所属していなければ挿入されない。
     * @note 固定がサイズ範囲と矛盾する構成 (所属する固定要素だけでサイズ上限を超える、所属しない固定要素を除くと
     *       サイズ下限に届かない) は登録時に送出する。後者は、候補集合が派生変数のときは検査しない。
     */
    std::optional<Const<Set<T>>> fixed_elems{};
    /** @brief 動的候補集合が変化したときの追随の仕方。既定は 1 回抽選 (Draw)。 */
    CandidateFollow candidate_follow{};
};

template <raden::util::StrongIdType Key, raden::util::StrongIdType T>
struct SetArrayMoveRules {
    /** @brief 空なら全メンバーが既定の契約 */
    raden::util::IdVector<Key, SetMoveRules<T>> members;
    /** @brief 操作を張らないキー */
    std::optional<Const<Set<Key>>> fixed_keys{};
};

namespace detail {

template <raden::util::StrongIdType T>
struct SetFixedElems {
    std::shared_ptr<const Set<T>> elems;
    std::shared_ptr<const Set<T>> members;
};

template <raden::util::StrongIdType T>
struct ResolvedSetRules {
    std::shared_ptr<const Set<T>> candidates;
    std::optional<Var<Set<T>>> candidates_var;
    std::size_t elem_space_size = 0;
    std::size_t min_size = 0;
    std::size_t max_size = 0;
    SetFixedElems<T> fixed;
};

}  // namespace detail

}  // namespace raden::cbls

#endif  // RADEN_CBLS_SET_MOVE_RULES_H
