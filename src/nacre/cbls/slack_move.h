#ifndef NACRE_CBLS_SLACK_MOVE_H
#define NACRE_CBLS_SLACK_MOVE_H

#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <memory>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/cbls/decision_spec.h"
#include "nacre/cbls/definition.h"
#include "nacre/cbls/model.h"
#include "nacre/cbls/move_spec.h"
#include "nacre/cbls/tuning.h"
#include "nacre/cbls/var.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/cbls/var_impl.h"
#include "nacre/cbls/var_ref.h"
#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/random.h"
#include "nacre/util/strong_id.h"

namespace nacre::cbls {

namespace detail {

template <class T>
    requires std::is_integral_v<T>
T CorrectIntegralSlack(const T violation, const T current_slack, const double alpha) noexcept(!nacre::kIsDebug) {
    using U = std::make_unsigned_t<T>;
    const U abs_violation =
        violation < T{0} ? static_cast<U>(U{0} - static_cast<U>(violation)) : static_cast<U>(violation);
    const double magnitude = std::ceil(alpha * static_cast<double>(abs_violation));
    const U step = magnitude >= static_cast<double>(abs_violation) ? abs_violation
                   : magnitude < 1.0                               ? U{1}
                                                                   : static_cast<U>(magnitude);
    if (violation > T{0}) {
        if constexpr (nacre::kIsDebug) {
            const bool overflow = current_slack >= T{0} &&
                                  static_cast<U>(std::numeric_limits<T>::max()) - static_cast<U>(current_slack) < step;
            if (overflow) [[unlikely]] {
                throw nacre::util::Exception(
                    "MoveSlack の是正で T の表現範囲を超過しました (オーバーフロー)。violation=" +
                    std::to_string(violation) + " current_slack=" + std::to_string(current_slack));
            }
        }
        if (current_slack < T{0} && static_cast<U>(U{0} - static_cast<U>(current_slack)) >= step) return T{0};
        return static_cast<T>(static_cast<U>(current_slack) + step);
    }
    if (current_slack <= T{0} || static_cast<U>(current_slack) <= step) return T{0};
    return static_cast<T>(static_cast<U>(current_slack) - step);
}

template <class T>
    requires std::is_integral_v<T>
T ShrinkIntegralSlack(const T current_slack, const double alpha) noexcept {
    if (current_slack <= T{0}) return T{0};
    const double shrunk = alpha * static_cast<double>(current_slack);
    if (shrunk >= static_cast<double>(current_slack)) return current_slack;
    return static_cast<T>(shrunk);
}

template <class T>
T ComputeSlackCandidate(const T violation, const T current_slack, const double alpha) noexcept(!nacre::kIsDebug) {
    if constexpr (std::is_integral_v<T>) {
        if (violation != T{0}) return CorrectIntegralSlack(violation, current_slack, alpha);
        if (current_slack != T{0}) return ShrinkIntegralSlack(current_slack, alpha);
        return current_slack;
    } else {
        T new_slack;
        if (violation != T{0}) {
            new_slack = current_slack + static_cast<T>(alpha * violation);
        } else if (current_slack != T{0}) {
            new_slack = static_cast<T>(alpha * current_slack);
        } else {
            return current_slack;
        }
        return new_slack < T{0} ? T{0} : new_slack;
    }
}

template <class T>
bool MoveSlack(VarAccessor& var_accessor, nacre::util::RandomEngine& rng, const VarReadRef<T>& violation_ref,
               const VarWriteRef<T>& slack_ref) {
    const T violation = var_accessor.GetValue(violation_ref);
    const T current_slack = var_accessor.GetValue(slack_ref);

    const double alpha = 1.0 - rng.DrawReal(0.0, 1.0);

    const T new_slack = ComputeSlackCandidate(violation, current_slack, alpha);
    if (new_slack == current_slack) {
        return false;
    }

    var_accessor.SetValue(slack_ref, new_slack);
    return true;
}

}  // namespace detail

/** @brief スラックの操作記述子の種別。 */
struct SlackMoveKind {};

/** @brief スラックの Random Proportional Correction (RPC) 操作の記述子。 */
struct SlackRpcMoveSpec {
    using Kind = SlackMoveKind;
    double weight;
};

/**
 * @brief スラックの Random Proportional Correction (RPC) 操作を記述する。
 * @param weight 操作選択重み。0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @return 生成された記述子。
 * @post 1 反復で乱数係数 alpha in (0, 1] を引き、違反量 v が 0 でなければスラック s を s + alpha × v へ (整数型は
 *       是正量を [1, |v|] に収める)、v が 0 で s が 0 でなければ alpha × s へ (整数型は切り捨て) 動かし、負の候補は
 *       0 にする。値が変わるときだけ書き込む。
 * @throws nacre::util::Exception (Debug 限定) 整数型で是正の結果が型の上限を超える場合 (駆動時)。
 * @complexity 張られた操作の 1 反復あたり O(1)。想定規模は配列の大きさ N = 1〜10⁵ (典型 10³)。
 */
inline SlackRpcMoveSpec SlackRpcMove(const double weight) { return {weight}; }

/** @brief 標準ミックス (Rpc) の型。 */
using StandardSlackMoveSpec = MoveSpec<SlackRpcMoveSpec>;

/**
 * @brief 標準ミックス (Rpc) を指定した合計重みで記述する。
 * @param weight 束へ配る合計重み。
 * @return 記述子を並べた MoveSpec。
 */
inline StandardSlackMoveSpec StandardSlackMoves(const double weight = 1.0) {
    return Moves(SlackRpcMove(weight * kSlackStandardRpcWeight));
}

namespace detail {

template <nacre::util::StrongIdType Key, class T>
struct SlackArrayContext {
    nacre::util::IdVector<Key, Var<T>> slack_vars;
    nacre::util::IdVector<Key, Var<T>> violation_vars;
    nacre::util::IdVector<Key, bool> is_movable;
};

template <class T>
void RegisterSlackRpcMove(Model& model, const Var<T> slack_var, const Var<T> violation_var, const double weight) {
    if (!detail::ShouldRegisterMove(weight)) return;

    model.AddMove(detail::LibraryLabel("slack_rpc_move"), weight, Track(), Peek(violation_var), Out(slack_var), Work(),

                  [](VarAccessor& var_accessor, nacre::util::RandomEngine& rng, const auto& input_var_refs,
                     const auto& output_var_refs, const auto&) -> bool {
                      const auto& [violation_ref] = input_var_refs;
                      const auto& [slack_ref] = output_var_refs;
                      return MoveSlack(var_accessor, rng, violation_ref, slack_ref);
                  });
}

template <nacre::util::StrongIdType Key, class T>
void RegisterSlackRpcMoves(Model& model, const SlackArrayContext<Key, T>& array, const double weight) {
    if (!detail::ShouldRegisterMove(weight)) return;

    std::vector<Key> drawable;
    drawable.reserve(array.slack_vars.size());
    for (const auto key : array.slack_vars.GetKeys()) {
        if (array.is_movable[key]) drawable.push_back(key);
    }
    if (drawable.empty()) return;

    model.AddMove(detail::LibraryLabel("slack_rpc_move"), weight, Track(), Peek(array.violation_vars),
                  Out(array.slack_vars), Work(),

                  [keys = std::make_shared<const std::vector<Key>>(std::move(drawable))](
                      VarAccessor& var_accessor, nacre::util::RandomEngine& rng, const auto& input_var_refs,
                      const auto& output_var_refs, const auto&) -> bool {
                      const auto& [violation_refs] = input_var_refs;
                      const auto& [slack_refs] = output_var_refs;

                      const Key key = (*keys)[rng.DrawInt<std::size_t>(0, keys->size() - 1)];
                      return MoveSlack(var_accessor, rng, violation_refs[key], slack_refs[key]);
                  });
}

template <>
struct MoveRegistrar<SlackRpcMoveSpec> {
    template <class T>
    static void Register(Model& model, const Var<T> slack_var, const Var<T> violation_var,
                         const SlackRpcMoveSpec& move) {
        RegisterSlackRpcMove(model, slack_var, violation_var, move.weight);
    }

    template <nacre::util::StrongIdType Key, class T>
    static void Register(Model& model, const SlackArrayContext<Key, T>& array, const SlackRpcMoveSpec& move) {
        RegisterSlackRpcMoves(model, array, move.weight);
    }
};

template <class T, class... M>
void ApplySlackMoves(Model& model, const Var<T> slack_var, const Var<T> violation_var, const MoveSpec<M...>& moves) {
    static_assert((kIsMoveOf<M, SlackMoveKind> && ...), "スラックの決定変数にはスラックの操作記述子のみ指定できます。");
    std::apply([&](const M&... move) { (MoveRegistrar<M>::Register(model, slack_var, violation_var, move), ...); },
               moves.tuple_);
}

template <nacre::util::StrongIdType Key, class T, class... M>
void ApplySlackArrayMoves(Model& model, const SlackArrayContext<Key, T>& array, const MoveSpec<M...>& moves) {
    static_assert((kIsMoveOf<M, SlackMoveKind> && ...), "スラックの決定変数にはスラックの操作記述子のみ指定できます。");
    std::apply([&](const M&... move) { (MoveRegistrar<M>::Register(model, array, move), ...); }, moves.tuple_);
}

}  // namespace detail

/**
 * @brief Model::AddDecisionVar で宣言済みのスラック変数へ操作を張る。
 * @tparam T 符号付き算術型。
 * @tparam MovesT MoveSpec 型。
 * @param model 操作ノードを登録するモデル。
 * @param slack_var 対象のスラック変数。
 * @param violation_var 制約違反量を表す変数。
 * @param moves 張る操作の集合。既定は標準ミックス。
 * @post moves の指定に従い "slack_rpc_move" 操作ノードが登録される。
 * @throws nacre::util::Exception moves の記述子の weight が負・NaN・±Inf の場合 (登録時、常時検査)。
 * @throws nacre::util::Exception `model.AddMove` の登録失敗 (透過)。
 * @note 同じ変数へは 1 度だけ呼ぶ (複数回の呼び出しは非推奨)。
 */
template <class T, MoveSpecType MovesT = StandardSlackMoveSpec>
void AddSlackMoves(Model& model, const Var<T> slack_var, const Var<T> violation_var,
                   const MovesT& moves = StandardSlackMoves()) {
    static_assert(std::is_arithmetic_v<T> && std::is_signed_v<T>,
                  "AddSlackMoves の T は符号付き算術型である必要があります。");
    detail::ApplySlackMoves(model, slack_var, violation_var, moves);
}

/**
 * @brief 宣言済みのスラック変数配列へ群の操作を張る。
 *
 * 記述子 1 つにつき束全体へノードが 1 つ張られ、駆動時に可動メンバーを一様に引いてからそのメンバーの
 * 違反量で RPC を適用する。moves の weight はそのまま群ノードの重みになり、メンバー数では割らない。
 * 初期値は契約と照合しない。
 * @tparam Key StrongIdType を満たすキー型。
 * @tparam T 符号付き算術型。
 * @tparam MovesT MoveSpec 型。
 * @param model 操作ノードを登録するモデル。
 * @param slack_vars メンバーのスラック変数群。
 * @param violation_vars メンバーごとの制約違反量の変数群。slack_vars と同じキーで対応する。
 * @param rules 配列の契約 (操作を張らないキー)。省略 (`{}`) は全メンバー可動。
 * @param moves 張る操作の集合。既定は標準ミックス。
 * @post moves の指定に従い "slack_rpc_move" 群操作ノードが登録される。可動メンバーが 1 つも無い場合
 *   (空の配列を含む) は何も登録しない。
 * @throws nacre::util::Exception moves の記述子の weight が負・NaN・±Inf の場合 (登録時、常時検査)。
 * @throws nacre::util::Exception rules の定数の欄 (fixed_keys) が未発行か、model 以外のモデルで発行された場合
 * (登録時)。
 * @throws nacre::util::Exception slack_vars か violation_vars の発行元が model と違う場合 (未発行の配列を含む)、
 *   slack_vars と violation_vars の要素数が一致しない場合、rules.fixed_keys がメンバーの範囲外のキーを含む場合、
 *   または `model.AddMove` の登録失敗 (透過)。
 * @complexity O(メンバー数 + |fixed_keys|)。
 * @note 同じ変数へは 1 度だけ呼ぶ (複数回の呼び出しは非推奨)。
 */
template <nacre::util::StrongIdType Key, class T, MoveSpecType MovesT = StandardSlackMoveSpec>
void AddSlackMoves(Model& model, const VarArray<Key, T>& slack_vars, const VarArray<Key, T>& violation_vars,
                   const FixedKeysMoveRules<Key>& rules = {}, const MovesT& moves = StandardSlackMoves()) {
    static_assert(std::is_arithmetic_v<T> && std::is_signed_v<T>,
                  "AddSlackMoves の T は符号付き算術型である必要があります。");
    model.CheckHandleModelId(slack_vars);
    model.CheckHandleModelId(violation_vars);
    if (slack_vars.size() != violation_vars.size()) [[unlikely]] {
        throw nacre::util::Exception(
            "スラックと制約違反量のメンバー数が一致しません。スラック=" + std::to_string(slack_vars.size()) +
            " 違反量=" + std::to_string(violation_vars.size()));
    }

    detail::SlackArrayContext<Key, T> array;
    array.slack_vars = detail::VarsOf(slack_vars);
    array.violation_vars = detail::VarsOf(violation_vars);
    array.is_movable = detail::MakeMovableFlags(model.GetModelId(), rules.fixed_keys, slack_vars.size(),
                                                detail::FirstMemberLabel(model, slack_vars));
    detail::CheckMoveSpecWeights(moves);
    if (slack_vars.empty()) return;
    detail::ApplySlackArrayMoves(model, array, moves);
}

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_SLACK_MOVE_H
