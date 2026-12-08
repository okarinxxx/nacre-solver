#ifndef NACRE_CBLS_DEFINITION_H
#define NACRE_CBLS_DEFINITION_H

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <type_traits>
#include <utility>

#include "nacre/util/strong_id.h"
#include "nacre/util/traits.h"

namespace nacre::cbls {

/**
 * @brief 求解結果の終了ステータス。None は未定義、Optimal は求解の完了、InFeasible は初期解か最良解に制約違反がある、
 *        TimeLimit は制限時間への到達、TrialLimit は近傍操作の試行回数の上限への到達 (近傍が構造的に実行不能である
 *        可能性が高い)、UserLimit は利用者の終了条件への到達。
 */
enum class Status { None, Optimal, InFeasible, TimeLimit, TrialLimit, UserLimit };

/** @brief 終了ステータスの日本語の表示名を返す。 */
constexpr std::string_view StatusToString(Status status) {
    switch (status) {
        case Status::Optimal:
            return "求解完了";
        case Status::InFeasible:
            return "実行不可能";
        case Status::TimeLimit:
            return "制限時間到達";
        case Status::TrialLimit:
            return "近傍試行上限到達";
        case Status::UserLimit:
            return "ユーザー終了条件";
        case Status::None:
            return "未定義";
    }
    return "未定義";
}

/** @brief 変数の初期値が持つ意味を表す種別。Decision は初期解、Derived は初期伝播で上書きされる仮値。 */
enum class VarKind : std::uint8_t {
    Decision,
    Derived,
};

/** @brief 伝播が出力をどう構築するかを表すモード。丸ごと代入 (VarAccessor::RebuildValue) は Full でのみ許される。 */
enum class PropagationMode {
    Full,
    Incremental,
};

struct ModelIdTag {};

using ModelId = nacre::util::StrongId<ModelIdTag>;

namespace detail {

class Issuer {
   public:
    static constexpr std::size_t kInternalIndex = std::numeric_limits<std::size_t>::max() - 1;

    Issuer() = delete;

    static constexpr Issuer Internal() noexcept { return Issuer(ModelId(kInternalIndex)); }

    static constexpr Issuer Of(const ModelId model_id) noexcept { return Issuer(model_id); }

    bool IsInternal() const noexcept { return model_id_.ToIndex() == kInternalIndex; }
    bool IsUnissued() const noexcept { return model_id_.IsUndefined(); }
    bool IsIssued() const noexcept { return !IsInternal() && !IsUnissued(); }

    ModelId GetModelId() const noexcept { return IsIssued() ? model_id_ : ModelId::Undefined(); }

    friend bool operator==(const Issuer&, const Issuer&) noexcept = default;

   private:
    constexpr explicit Issuer(const ModelId model_id) noexcept : model_id_(model_id) {}

    ModelId model_id_;
};
static_assert(sizeof(Issuer) == sizeof(ModelId),
              "発行元の印は ModelId と同じ大きさで持つ (葉とポリシーを太らせない)。");

}  // namespace detail

template <class T>
concept CblsScalar = (std::integral<T> && !nacre::util::CharacterType<T>) || std::floating_point<T>;

template <class T>
concept CblsVarType = !std::is_arithmetic_v<T> || CblsScalar<T>;

template <class T>
concept CblsConstType = CblsVarType<T> && std::is_default_constructible_v<T> && std::is_copy_constructible_v<T> &&
                        std::is_copy_assignable_v<T>;

template <class U, class T>
concept CblsRebuildableFrom = std::same_as<std::remove_cvref_t<U>, T>;

template <class U, class T>
concept CblsSettableFrom =
    CblsRebuildableFrom<U, T> ||
    (nacre::util::IsOptionalV<T> && (std::same_as<std::remove_cvref_t<U>, std::nullopt_t> ||
                                         std::same_as<std::remove_cvref_t<U>, nacre::util::UnwrapOptionalT<T>>));

namespace detail {

template <class L, class R>
concept SameUnwrappedValueType = std::same_as<nacre::util::UnwrapOptionalT<std::remove_cvref_t<L>>,
                                              nacre::util::UnwrapOptionalT<std::remove_cvref_t<R>>>;

template <class T, class U>
    requires CblsSettableFrom<U, T>
T MakeSettable(const U& value) {
    if constexpr (std::same_as<std::remove_cvref_t<U>, T>) {
        return value;
    } else if constexpr (std::same_as<std::remove_cvref_t<U>, std::nullopt_t>) {
        return T{};
    } else {
        return T(std::in_place, value);
    }
}

}  // namespace detail

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_DEFINITION_H
