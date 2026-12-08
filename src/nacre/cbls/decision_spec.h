#ifndef NACRE_CBLS_DECISION_SPEC_H
#define NACRE_CBLS_DECISION_SPEC_H

#include <cstddef>
#include <limits>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "nacre/cbls/key_space.h"
#include "nacre/cbls/set.h"
#include "nacre/cbls/var.h"
#include "nacre/cbls/var_array.h"
#include "nacre/util/exception.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/strong_id.h"

namespace nacre::cbls {

/** @brief 候補集合がキー空間の全体であることを表す。 */
struct WholeKeySpace {};

/** @brief 候補集合の指定。既定構築はキー空間の全体を候補とする。 */
template <nacre::util::StrongIdType T>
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
template <nacre::util::StrongIdType Key>
struct FixedKeysMoveRules {
    std::optional<Const<Set<Key>>> fixed_keys{};
};

namespace detail {

template <nacre::util::StrongIdType Key>
nacre::util::IdVector<Key, bool> MakeMovableFlags(const ModelId model_id,
                                                      const std::optional<Const<Set<Key>>>& fixed_keys,
                                                      const std::size_t member_count, const std::string& array_label) {
    nacre::util::IdVector<Key, bool> is_movable(member_count, true);
    if (!fixed_keys.has_value()) return is_movable;
    CheckIssuer(Issuer::Of(fixed_keys->GetModelId()), model_id, "固定キーの集合", detail::IssuedKind::Const);
    for (const Key key : fixed_keys->Value()) {
        if (!(key.ToIndex() < member_count)) [[unlikely]] {
            throw nacre::util::Exception("固定キーが範囲外です。array_label = " + array_label + " key = " +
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

template <nacre::util::StrongIdType Key>
bool FixesAnyKey(const std::optional<Const<Set<Key>>>& fixed_keys) {
    return fixed_keys.has_value() && !fixed_keys->Value().empty();
}

inline void ThrowIfFollowUnusable(const CandidateFollow& candidate_follow, const bool has_dynamic_candidates,
                                  const std::string& var_name) {
    const ScanFollow* scan = std::get_if<ScanFollow>(&candidate_follow);
    if (scan == nullptr) return;

    if (!has_dynamic_candidates) [[unlikely]] {
        throw nacre::util::Exception(
            "走査による追随は動的候補集合の形態でのみ指定できます (他の形態は候補集合が変化せず、追随"
            "ノードを持ちません)。var_name = " +
            var_name);
    }
    if (scan->max_attempts == 0) [[unlikely]] {
        throw nacre::util::Exception(
            "走査上限が 0 です。候補を 1 つも試せないため追随が必ず失敗します。var_name = " + var_name);
    }
}

template <nacre::util::StrongIdType T, class S>
void ThrowIfOutOfElemSpace(const Set<T, S>& set, const KeySpace<T>& elem_space, const std::string& context) {
    if (!set.empty() && !elem_space.contains(set.back())) [[unlikely]] {
        throw nacre::util::Exception("キー空間外の要素を含みます。" + context + " elem = " + set.back().ToString());
    }
}

inline void ThrowIfSizeRangeInvalid(const std::size_t min_size, const std::size_t max_size,
                                    const std::string& var_name) {
    if (!(min_size <= max_size)) [[unlikely]] {
        throw nacre::util::Exception("サイズ範囲が不正です。var_name = " + var_name + " min_size = " +
                                         std::to_string(min_size) + " max_size = " + std::to_string(max_size));
    }
}

}  // namespace detail

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_DECISION_SPEC_H
