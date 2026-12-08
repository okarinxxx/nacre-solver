#ifndef RADEN_CBLS_DECISION_SPEC_H
#define RADEN_CBLS_DECISION_SPEC_H

#include <cstddef>
#include <limits>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "raden/cbls/key_space.h"
#include "raden/cbls/set.h"
#include "raden/cbls/var.h"
#include "raden/cbls/var_array.h"
#include "raden/util/exception.h"
#include "raden/util/id_vector.h"
#include "raden/util/strong_id.h"

namespace raden::cbls {

/** @brief 候補集合がキー空間の全体であることを表す。 */
struct WholeKeySpace {};

/** @brief 候補集合の指定。既定構築はキー空間の全体を候補とする。 */
template <raden::util::StrongIdType T>
using CandidateSpec = std::variant<WholeKeySpace, Const<Set<T>>, Var<Set<T>>>;

/** @brief 動的候補集合の追随を 1 回抽選で行うことを表す。引き戻し先が下流の制約を満たすかは見ない。 */
struct DrawFollow {};

/** @brief 動的候補集合の追随を下流検証付きの走査で行うことを表す。下流のノード失敗を受けて引き戻し先を選び直す。 */
struct ScanFollow {
    std::size_t max_attempts;
};

/**
 * @brief 動的候補集合の追随の仕方。既定構築は DrawFollow となり、1 回抽選で引き戻す。
 *        候補集合が実行時に変化する形態でのみ意味を持ち、他の形態で走査を指定すると操作の登録時に弾かれる。
 */
using CandidateFollow = std::variant<DrawFollow, ScanFollow>;

/** @brief 1 回抽選で引き戻す追随を指定する。 */
inline CandidateFollow Draw() { return DrawFollow{}; }

/** @brief 走査上限の既定値。候補集合を走査し尽くすことを表す。 */
inline constexpr std::size_t kScanAllCandidates = std::numeric_limits<std::size_t>::max();

/**
 * @brief 下流検証付きの走査で追随することを指定する。
 * @param max_attempts 試行回数の上限。最初の試行を含むため、選び直せるのは最大 max_attempts - 1 回になる。
 *   既定は候補集合の全走査。0 は操作の登録時に弾かれる。
 */
inline CandidateFollow Scan(const std::size_t max_attempts = kScanAllCandidates) { return ScanFollow{max_attempts}; }

/** @brief 操作を張らないキーだけを規定する配列の契約。省略 (`{}`) は全メンバー可動。 */
template <raden::util::StrongIdType Key>
struct FixedKeysMoveRules {
    std::optional<Const<Set<Key>>> fixed_keys{};
};

namespace detail {

template <raden::util::StrongIdType Key>
raden::util::IdVector<Key, bool> MakeMovableFlags(const ModelId model_id,
                                                      const std::optional<Const<Set<Key>>>& fixed_keys,
                                                      const std::size_t member_count, const std::string& array_label) {
    raden::util::IdVector<Key, bool> is_movable(member_count, true);
    if (!fixed_keys.has_value()) return is_movable;
    CheckIssuer(Issuer::Of(fixed_keys->GetModelId()), model_id, "固定キーの集合", detail::IssuedKind::Const);
    for (const Key key : fixed_keys->Value()) {
        if (!(key.ToIndex() < member_count)) [[unlikely]] {
            throw raden::util::Exception("固定キーが範囲外です。array_label = " + array_label + " key = " +
                                             key.ToString() + " メンバー数=" + std::to_string(member_count));
        }
        is_movable[key] = false;
    }
    return is_movable;
}

template <class ModelT, class Vars>
std::string FirstMemberLabel(const ModelT& model, const Vars& vars) {
    if (vars.empty()) return "(空の配列)";
    return model.GetName(vars.front());
}

template <raden::util::StrongIdType Key>
bool FixesAnyKey(const std::optional<Const<Set<Key>>>& fixed_keys) {
    return fixed_keys.has_value() && !fixed_keys->Value().empty();
}

inline void ThrowIfFollowUnusable(const CandidateFollow& candidate_follow, const bool has_dynamic_candidates,
                                  const std::string& var_name) {
    const ScanFollow* scan = std::get_if<ScanFollow>(&candidate_follow);
    if (scan == nullptr) return;

    if (!has_dynamic_candidates) [[unlikely]] {
        throw raden::util::Exception(
            "走査による追随は動的候補集合の形態でのみ指定できます (他の形態は候補集合が変化せず、追随"
            "ノードを持ちません)。var_name = " +
            var_name);
    }
    if (scan->max_attempts == 0) [[unlikely]] {
        throw raden::util::Exception(
            "走査上限が 0 です。候補を 1 つも試せないため追随が必ず失敗します。var_name = " + var_name);
    }
}

template <raden::util::StrongIdType T, class S>
void ThrowIfOutOfElemSpace(const Set<T, S>& set, const KeySpace<T>& elem_space, const std::string& context) {
    if (!set.empty() && !elem_space.contains(set.back())) [[unlikely]] {
        throw raden::util::Exception("キー空間外の要素を含みます。" + context + " elem = " + set.back().ToString());
    }
}

inline void ThrowIfSizeRangeInvalid(const std::size_t min_size, const std::size_t max_size,
                                    const std::string& var_name) {
    if (!(min_size <= max_size)) [[unlikely]] {
        throw raden::util::Exception("サイズ範囲が不正です。var_name = " + var_name + " min_size = " +
                                         std::to_string(min_size) + " max_size = " + std::to_string(max_size));
    }
}

}  // namespace detail

}  // namespace raden::cbls

#endif  // RADEN_CBLS_DECISION_SPEC_H
