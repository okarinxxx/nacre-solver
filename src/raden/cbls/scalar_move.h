#ifndef RADEN_CBLS_SCALAR_MOVE_H
#define RADEN_CBLS_SCALAR_MOVE_H

#include <algorithm>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "raden/cbls/decision_spec.h"
#include "raden/cbls/definition.h"
#include "raden/cbls/detail/initial_value_violation.h"
#include "raden/cbls/model.h"
#include "raden/cbls/move_accept.h"
#include "raden/cbls/move_spec.h"
#include "raden/cbls/tuning.h"
#include "raden/cbls/var.h"
#include "raden/cbls/var_accessor.h"
#include "raden/cbls/var_impl.h"
#include "raden/cbls/var_ref.h"
#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/id_vector.h"
#include "raden/util/random.h"
#include "raden/util/strong_id.h"

namespace raden::cbls {

/**
 * @brief スカラーの操作が扱う値型。算術領域のスカラー型 (CblsScalar) のうち区間で動かせるもの (bool 以外)。
 * @tparam T 判定対象の型。
 */
template <class T>
concept ScalarMoveValue = CblsScalar<T> && !std::same_as<T, bool>;

/**
 * @brief スカラー変数へ張る操作の契約。値が閉区間 [lo, hi] に収まることを Move 群が保証する。
 * @note 登録時に初期値が区間に収まることを検査する。lo == hi なら操作を張らない (初期値はその点であること)。
 * @tparam T スカラーの値型。
 */
template <ScalarMoveValue T>
struct ScalarMoveRules {
    /** @brief 区間の下端 (inclusive) */
    T lo;
    /** @brief 区間の上端 (inclusive) */
    T hi;

    /**
     * @brief 区間 [lo, hi] の契約を作る。端の値は値型 T の値で渡す (型を変える値は受けない)。
     * @tparam U 端の値の型 (T そのもの)。
     * @param lo_value 区間の下端 (inclusive)。
     * @param hi_value 区間の上端 (inclusive)。
     */
    template <class U>
        requires std::same_as<U, T>
    constexpr ScalarMoveRules(const U lo_value, const U hi_value) noexcept : lo(lo_value), hi(hi_value) {}
};

template <ScalarMoveValue T>
ScalarMoveRules(T, T) -> ScalarMoveRules<T>;

/**
 * @brief スカラーの配列へ張る操作の契約。メンバーごとの区間と、操作を張らないキー。
 * @tparam Key StrongIdType を満たすキー型。
 * @tparam T スカラーの値型。
 */
template <raden::util::StrongIdType Key, ScalarMoveValue T>
struct ScalarArrayMoveRules {
    /** @brief メンバーごとの契約 */
    raden::util::IdVector<Key, ScalarMoveRules<T>> members;
    /** @brief 操作を張らないキー */
    std::optional<Const<Set<Key>>> fixed_keys{};
};

/** @brief スカラーの操作種別。 */
struct ScalarMoveKind {};

/**
 * @brief 区間から一様に引き直す (Redraw) 操作の記述子。
 * @tparam Accept AcceptSpec 型。
 */
template <class Accept>
struct ScalarRedrawMoveSpec {
    using Kind = ScalarMoveKind;
    double weight;
    Accept accept;
};

/**
 * @brief 現在値の近傍から引く (Step) 操作の記述子。
 * @tparam Step 歩幅の型。張る変数の値型と同じ型を与える (型を変える歩幅は受けない)。
 * @tparam Accept AcceptSpec 型。
 */
template <class Step, class Accept>
struct ScalarStepMoveSpec {
    using Kind = ScalarMoveKind;
    double weight;
    /** @brief 現在値からの最大歩幅 */
    Step max_step;
    Accept accept;
};

/**
 * @brief 区間から一様に引き直す (Redraw) 操作を記述する。
 * @note 契約の区間から現在値と異なる値を一様に引く。整数は現在値を除いた値から等確率で、実数は区間 [lo, hi)
 *   から一様に引く。
 * @tparam Accept AcceptSpec 型。
 * @param weight 操作選択重み。0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 採用可否述語。既定はフィルタなし。述語は
 *        `bool(const VarAccessor&, raden::util::RandomEngine& rng, const auto& peek_refs, T old_value, T
 * new_value)` を満たすこと。
 * @return 生成された記述子。
 * @post 契約の区間が 1 点 (lo == hi) の場合は操作を張らない。
 * @post 述語を与えた場合、張られた操作は `detail::kAcceptRetryLimit` 回まで引き直し、採用できる値を
 *       引けなければ操作をスキップする (false 返却)。
 * @complexity 張られた操作の 1 反復あたり O(1)。想定規模は配列の大きさ N = 1〜10⁵ (典型 10³)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
ScalarRedrawMoveSpec<Accept> ScalarRedrawMove(const double weight, Accept accept = Accept{}) {
    return {weight, std::move(accept)};
}

/**
 * @brief 現在値の近傍から引く (Step) 操作を記述する。
 * @note 現在値 x を中心とする窓 [x - max_step, x + max_step] を契約の区間で切り詰め、その中から現在値と異なる
 *   値を一様に引く。整数は x ± [1, max_step] の値から等確率で、実数は窓から一様に引く。
 * @tparam Step 歩幅の型。張る変数の値型と同じ型を与える (登録時に静的に検査する。型を変える歩幅は受けない)。
 * @tparam Accept AcceptSpec 型。
 * @param weight 操作選択重み。0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param max_step 現在値からの最大歩幅。正の有限値であること。
 * @param accept 採用可否述語。既定はフィルタなし。述語の形は ScalarRedrawMove と同じ。
 * @return 生成された記述子。
 * @post 契約の区間が 1 点 (lo == hi) の場合は操作を張らない。
 * @post 述語を与えた場合、張られた操作は `detail::kAcceptRetryLimit` 回まで引き直し、採用できる値を
 *       引けなければ操作をスキップする (false 返却)。実数の窓が丸めで現在値の 1 点に潰れた場合もスキップする。
 * @throws raden::util::Exception max_step が正の有限値でない場合。
 * @complexity 張られた操作の 1 反復あたり O(1)。想定規模は配列の大きさ N = 1〜10⁵ (典型 10³)。
 */
template <class Step, class Accept = AcceptSpec<detail::AcceptAll>>
    requires(std::is_arithmetic_v<Step> && !std::is_same_v<Step, bool>)
ScalarStepMoveSpec<Step, Accept> ScalarStepMove(const double weight, const Step max_step, Accept accept = Accept{}) {
    if (!(max_step > Step{0}) || (std::is_floating_point_v<Step> && !std::isfinite(max_step))) [[unlikely]] {
        throw raden::util::Exception("Step の歩幅は正の有限値である必要があります。max_step = " +
                                         std::to_string(max_step));
    }
    return {weight, max_step, std::move(accept)};
}

/** @brief 標準ミックス (Redraw) の型。生成関数の既定引数に用いる。 */
using StandardScalarMoveSpec = MoveSpec<ScalarRedrawMoveSpec<AcceptSpec<detail::AcceptAll>>>;

/**
 * @brief 標準ミックス (Redraw) を指定した合計重みで記述する。
 * @note Step を含まない。
 * @param weight 束へ配る合計重み。既定は 1.0。
 * @return 記述子を並べた MoveSpec。
 */
inline StandardScalarMoveSpec StandardScalarMoves(const double weight = 1.0) {
    return Moves(ScalarRedrawMove(weight * kScalarStandardRedrawWeight));
}

/** @brief bool の操作種別。 */
struct ScalarFlipMoveKind {};

/**
 * @brief bool の決定変数を反転する (Flip) 操作の記述子。
 * @tparam Accept AcceptSpec 型。
 */
template <class Accept>
struct ScalarFlipMoveSpec {
    using Kind = ScalarFlipMoveKind;
    double weight;
    Accept accept;
};

/**
 * @brief bool の決定変数を反転する (Flip) 操作を記述する。
 * @tparam Accept AcceptSpec 型。
 * @param weight 操作選択重み。0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 採用可否述語。既定はフィルタなし。述語は
 *        `bool(const VarAccessor&, raden::util::RandomEngine& rng, const auto& peek_refs, bool old_value, bool
 * new_value)` を満たすこと。
 * @return 生成された記述子。
 * @post 述語が棄却すれば引き直さず操作をスキップする (false 返却)。
 * @complexity 張られた操作の 1 反復あたり O(1)。想定規模は配列の大きさ N = 1〜10⁵ (典型 10³)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
ScalarFlipMoveSpec<Accept> ScalarFlipMove(const double weight, Accept accept = Accept{}) {
    return {weight, std::move(accept)};
}

/** @brief bool の標準ミックス (Flip) の型。生成関数の既定引数に用いる。 */
using StandardFlipMoveSpec = MoveSpec<ScalarFlipMoveSpec<AcceptSpec<detail::AcceptAll>>>;

/**
 * @brief bool の標準ミックス (Flip) を指定した重みで記述する。
 * @param weight 操作選択重み。既定は 1.0。
 * @return 記述子を並べた MoveSpec。
 */
inline StandardFlipMoveSpec StandardFlipMoves(const double weight = 1.0) { return Moves(ScalarFlipMove(weight)); }

namespace detail {

template <ScalarMoveValue T>
void ValidateScalarRules(const ScalarMoveRules<T>& rules, const std::string& var_name) {
    if constexpr (std::is_floating_point_v<T>) {
        if (!std::isfinite(rules.lo) || !std::isfinite(rules.hi)) [[unlikely]] {
            throw raden::util::Exception("契約の区間の端点が有限ではありません。var_name = " + var_name +
                                             " lo = " + std::to_string(rules.lo) + " hi = " + std::to_string(rules.hi));
        }
    }
    if (!(rules.lo <= rules.hi)) [[unlikely]] {
        throw raden::util::Exception("契約の区間が空です (lo > hi)。var_name = " + var_name +
                                         " lo = " + std::to_string(rules.lo) + " hi = " + std::to_string(rules.hi));
    }
    if constexpr (std::is_integral_v<T>) {
        const std::uint64_t width = static_cast<std::uint64_t>(rules.hi) - static_cast<std::uint64_t>(rules.lo);
        if (width == std::numeric_limits<std::uint64_t>::max()) [[unlikely]] {
            throw raden::util::Exception("契約の区間が値型の全域です。区間を狭めてください。var_name = " +
                                             var_name);
        }
    }
}

template <ScalarMoveValue T>
void ResolveScalarRules(Model& model, const Var<T> var, const ScalarMoveRules<T>& rules, const bool movable) {
    const T value = detail::MoveOutputAccess::InitialValue(model, var);
    const std::string var_name = model.GetName(var);
    ValidateScalarRules(rules, var_name);

    const T conformed = std::clamp(value, rules.lo, rules.hi);
    std::string detail;
    if (conformed != value) {
        detail = "value = " + std::to_string(value) + " -> " + std::to_string(conformed) + " (区間 [" +
                 std::to_string(rules.lo) + ", " + std::to_string(rules.hi) + "])";
    }
    ThrowIfInitialValueViolatesRules(movable, var_name, detail);
}

template <ScalarMoveValue T>
void AddScalarRulesContract(Model& model, const Var<T> var, const ScalarMoveRules<T>& rules) {
    model.AddMoveContract(detail::LibraryLabel("scalar_moves"), In(var),
                          [rules](const VarAccessor& va, const auto& inputs) -> std::string {
                              const auto& [ref] = inputs;
                              const T value = va.GetValue(ref);
                              if (value >= rules.lo && value <= rules.hi) return {};
                              return "value = " + std::to_string(value) + " が区間 [" + std::to_string(rules.lo) +
                                     ", " + std::to_string(rules.hi) + "] の外です。";
                          });
}

template <std::integral T>
T DrawIntervalIntExcluding(raden::util::RandomEngine& rng, const T lo, const T hi, const T current) {
    const std::uint64_t width = static_cast<std::uint64_t>(hi) - static_cast<std::uint64_t>(lo);
    const std::uint64_t excluded = static_cast<std::uint64_t>(current) - static_cast<std::uint64_t>(lo);
    const std::uint64_t rank = rng.DrawIndexExcluding(static_cast<std::size_t>(width + 1), excluded);
    return static_cast<T>(static_cast<std::uint64_t>(lo) + rank);
}

template <ScalarMoveValue T>
T DrawScalarRedraw(raden::util::RandomEngine& rng, const ScalarMoveRules<T>& rules, const T current) {
    if constexpr (std::is_integral_v<T>) {
        return DrawIntervalIntExcluding(rng, rules.lo, rules.hi, current);
    } else {
        return static_cast<T>(rng.DrawReal(static_cast<double>(rules.lo), static_cast<double>(rules.hi)));
    }
}

template <ScalarMoveValue T>
T DrawScalarStep(raden::util::RandomEngine& rng, const ScalarMoveRules<T>& rules, const T max_step,
                 const T current) {
    if constexpr (std::is_integral_v<T>) {
        const std::uint64_t step = static_cast<std::uint64_t>(max_step);
        const std::uint64_t below = static_cast<std::uint64_t>(current) - static_cast<std::uint64_t>(rules.lo);
        const std::uint64_t above = static_cast<std::uint64_t>(rules.hi) - static_cast<std::uint64_t>(current);
        const T w_lo = below >= step ? static_cast<T>(current - max_step) : rules.lo;
        const T w_hi = above >= step ? static_cast<T>(current + max_step) : rules.hi;
        return DrawIntervalIntExcluding(rng, w_lo, w_hi, current);
    } else {
        const T w_lo = std::max(rules.lo, current - max_step);
        const T w_hi = std::min(rules.hi, current + max_step);
        if (w_lo == w_hi) return current;
        return static_cast<T>(rng.DrawReal(static_cast<double>(w_lo), static_cast<double>(w_hi)));
    }
}

template <ScalarMoveValue T, class Accept, class Draw, class InputRefs>
bool ApplyScalarDraw(VarAccessor& var_accessor, raden::util::RandomEngine& rng, const InputRefs& input_var_refs,
                     const VarWriteRef<T>& ref, const ScalarMoveRules<T>& rules, const Draw& draw,
                     const typename Accept::PredType& pred) {
    const T old_value = var_accessor.GetValue(ref);

    constexpr std::size_t kAttempts = AttemptsFor<Accept>();
    for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
        const T new_value = draw(rng, rules, old_value);
        if (new_value == old_value) continue;
        if constexpr (!IsAcceptAllV<Accept>) {
            if (!pred(var_accessor, rng, input_var_refs, old_value, new_value)) continue;
        }
        var_accessor.SetValue(ref, new_value);
        return true;
    }
    return false;
}

template <raden::util::StrongIdType Key, ScalarMoveValue T>
struct ScalarArrayContext {
    raden::util::IdVector<Key, Var<T>> vars;
    raden::util::IdVector<Key, ScalarMoveRules<T>> rules;
    raden::util::IdVector<Key, bool> is_movable;
};

template <raden::util::StrongIdType Key, ScalarMoveValue T>
std::vector<Key> CollectDrawableScalarKeys(const ScalarArrayContext<Key, T>& array) {
    std::vector<Key> drawable;
    drawable.reserve(array.vars.size());
    for (const auto key : array.vars.GetKeys()) {
        if (array.is_movable[key] && array.rules[key].lo < array.rules[key].hi) drawable.push_back(key);
    }
    return drawable;
}

template <ScalarMoveValue T, class Step>
T StepOfValueType(const Step max_step) noexcept {
    static_assert(detail::SameUnwrappedValueType<Step, T>,
                  "Step の歩幅の型は変数の値型と同じ型を与える必要があります。std::int64_t{1} や 0.5 のように"
                  "変数の値型の値で書くか、static_cast で変数の値型にしてから渡してください。");
    return max_step;
}

template <ScalarMoveValue T, class Accept, class Draw>
void RegisterScalarMove(Model& model, const Var<T> var, const ScalarMoveRules<T>& rules, const char* node_name,
                        const double weight, Accept accept, Draw draw) {
    if (!detail::ShouldRegisterMove(weight) || !(rules.lo < rules.hi)) return;

    model.AddMove(detail::LibraryLabel(node_name), weight, Track(), accept.peek, Out(var), Work(),

                  [rules, draw = std::move(draw), pred = std::move(accept.pred)](
                      VarAccessor& var_accessor, raden::util::RandomEngine& rng, const auto& input_var_refs,
                      const auto& output_var_refs, const auto&) -> bool {
                      const auto& [ref] = output_var_refs;
                      return ApplyScalarDraw<T, Accept>(var_accessor, rng, input_var_refs, ref, rules, draw, pred);
                  });
}

template <raden::util::StrongIdType Key, ScalarMoveValue T, class Accept, class Draw>
void RegisterScalarArrayMove(Model& model, const ScalarArrayContext<Key, T>& array, const char* node_name,
                             const double weight, Accept accept, Draw draw) {
    if (!detail::ShouldRegisterMove(weight)) return;
    std::vector<Key> drawable = CollectDrawableScalarKeys(array);
    if (drawable.empty()) return;

    model.AddMove(
        detail::LibraryLabel(node_name), weight, Track(), accept.peek, Out(array.vars), Work(),

        [keys = std::make_shared<const std::vector<Key>>(std::move(drawable)),
         rules = std::make_shared<const raden::util::IdVector<Key, ScalarMoveRules<T>>>(array.rules),
         draw = std::move(draw),
         pred = std::move(accept.pred)](VarAccessor& var_accessor, raden::util::RandomEngine& rng,
                                        const auto& input_var_refs, const auto& output_var_refs, const auto&) -> bool {
            const auto& [refs] = output_var_refs;
            const Key key = (*keys)[rng.DrawInt<std::size_t>(0, keys->size() - 1)];
            const ScalarMoveRules<T>& member = (*rules)[key];
            return ApplyScalarDraw<T, Accept>(var_accessor, rng, input_var_refs, refs[key], member, draw, pred);
        });
}

template <class Accept>
struct MoveRegistrar<ScalarRedrawMoveSpec<Accept>> {
    template <ScalarMoveValue T>
    static void Register(Model& model, const Var<T> var, const ScalarMoveRules<T>& rules,
                         const ScalarRedrawMoveSpec<Accept>& move) {
        RegisterScalarMove(model, var, rules, "scalar_redraw_move", move.weight, move.accept,
                           [](raden::util::RandomEngine& rng, const ScalarMoveRules<T>& r, const T current) {
                               return DrawScalarRedraw(rng, r, current);
                           });
    }

    template <raden::util::StrongIdType Key, ScalarMoveValue T>
    static void Register(Model& model, const ScalarArrayContext<Key, T>& array,
                         const ScalarRedrawMoveSpec<Accept>& move) {
        RegisterScalarArrayMove(model, array, "scalar_redraw_move", move.weight, move.accept,
                                [](raden::util::RandomEngine& rng, const ScalarMoveRules<T>& r, const T current) {
                                    return DrawScalarRedraw(rng, r, current);
                                });
    }
};

template <class Step, class Accept>
struct MoveRegistrar<ScalarStepMoveSpec<Step, Accept>> {
    template <ScalarMoveValue T>
    static void Register(Model& model, const Var<T> var, const ScalarMoveRules<T>& rules,
                         const ScalarStepMoveSpec<Step, Accept>& move) {
        RegisterScalarMove(model, var, rules, "scalar_step_move", move.weight, move.accept,
                           [max_step = StepOfValueType<T>(move.max_step)](
                               raden::util::RandomEngine& rng, const ScalarMoveRules<T>& r, const T current) {
                               return DrawScalarStep(rng, r, max_step, current);
                           });
    }

    template <raden::util::StrongIdType Key, ScalarMoveValue T>
    static void Register(Model& model, const ScalarArrayContext<Key, T>& array,
                         const ScalarStepMoveSpec<Step, Accept>& move) {
        RegisterScalarArrayMove(model, array, "scalar_step_move", move.weight, move.accept,
                                [max_step = StepOfValueType<T>(move.max_step)](
                                    raden::util::RandomEngine& rng, const ScalarMoveRules<T>& r, const T current) {
                                    return DrawScalarStep(rng, r, max_step, current);
                                });
    }
};

template <ScalarMoveValue T, class... M>
void ApplyScalarMoves(Model& model, const Var<T> var, const ScalarMoveRules<T>& rules, const MoveSpec<M...>& moves) {
    static_assert((kIsMoveOf<M, ScalarMoveKind> && ...),
                  "スカラーの決定変数にはスカラーの操作記述子のみ指定できます。");
    std::apply([&](const M&... move) { (MoveRegistrar<M>::Register(model, var, rules, move), ...); }, moves.tuple_);
}

template <raden::util::StrongIdType Key, ScalarMoveValue T, class... M>
void ApplyScalarArrayMoves(Model& model, const ScalarArrayContext<Key, T>& array, const MoveSpec<M...>& moves) {
    static_assert((kIsMoveOf<M, ScalarMoveKind> && ...),
                  "スカラーの決定変数にはスカラーの操作記述子のみ指定できます。");
    std::apply([&](const M&... move) { (MoveRegistrar<M>::Register(model, array, move), ...); }, moves.tuple_);
}

template <class Accept, class InputRefs>
bool ApplyScalarFlip(VarAccessor& var_accessor, raden::util::RandomEngine& rng, const InputRefs& input_var_refs,
                     const VarWriteRef<bool>& ref, const typename Accept::PredType& pred) {
    const bool old_value = var_accessor.GetValue(ref);
    const bool new_value = !old_value;
    if constexpr (!IsAcceptAllV<Accept>) {
        if (!pred(var_accessor, rng, input_var_refs, old_value, new_value)) return false;
    }
    var_accessor.SetValue(ref, new_value);
    return true;
}

template <raden::util::StrongIdType Key>
struct ScalarFlipArrayContext {
    raden::util::IdVector<Key, Var<bool>> vars;
    raden::util::IdVector<Key, bool> is_movable;
};

template <class Accept>
struct MoveRegistrar<ScalarFlipMoveSpec<Accept>> {
    static void Register(Model& model, const Var<bool> var, const ScalarFlipMoveSpec<Accept>& move) {
        if (!detail::ShouldRegisterMove(move.weight)) return;

        model.AddMove(
            detail::LibraryLabel("scalar_flip_move"), move.weight, Track(), move.accept.peek, Out(var), Work(),

            [pred = move.accept.pred](VarAccessor& var_accessor, raden::util::RandomEngine& rng,
                                      const auto& input_var_refs, const auto& output_var_refs, const auto&) -> bool {
                const auto& [ref] = output_var_refs;
                return ApplyScalarFlip<Accept>(var_accessor, rng, input_var_refs, ref, pred);
            });
    }

    template <raden::util::StrongIdType Key>
    static void Register(Model& model, const ScalarFlipArrayContext<Key>& array,
                         const ScalarFlipMoveSpec<Accept>& move) {
        if (!detail::ShouldRegisterMove(move.weight)) return;
        std::vector<Key> drawable;
        drawable.reserve(array.vars.size());
        for (const auto key : array.vars.GetKeys()) {
            if (array.is_movable[key]) drawable.push_back(key);
        }
        if (drawable.empty()) return;

        model.AddMove(detail::LibraryLabel("scalar_flip_move"), move.weight, Track(), move.accept.peek, Out(array.vars),
                      Work(),

                      [keys = std::make_shared<const std::vector<Key>>(std::move(drawable)), pred = move.accept.pred](
                          VarAccessor& var_accessor, raden::util::RandomEngine& rng, const auto& input_var_refs,
                          const auto& output_var_refs, const auto&) -> bool {
                          const auto& [refs] = output_var_refs;
                          const Key key = (*keys)[rng.DrawInt<std::size_t>(0, keys->size() - 1)];
                          return ApplyScalarFlip<Accept>(var_accessor, rng, input_var_refs, refs[key], pred);
                      });
    }
};

template <class Target, class... M>
void ApplyScalarFlipMoves(Model& model, const Target& target, const MoveSpec<M...>& moves) {
    static_assert((kIsMoveOf<M, ScalarFlipMoveKind> && ...),
                  "bool の決定変数には Flip の操作記述子 (ScalarFlipMove) のみ指定できます。");
    std::apply([&](const M&... move) { (MoveRegistrar<M>::Register(model, target, move), ...); }, moves.tuple_);
}

}  // namespace detail

/**
 * @brief 宣言済みのスカラー変数へ操作を張る。
 * @tparam T スカラーの値型 (ScalarMoveValue: bool を除く整数・浮動小数)。
 * @tparam MovesT MoveSpec 型。
 * @param model 操作ノードを登録するモデル。
 * @param var 対象のスカラー変数。
 * @param rules 契約 (閉区間)。
 * @param moves 張る操作の集合。既定は標準ミックス。
 * @post moves の指定に従い "scalar_redraw_move" / "scalar_step_move" 操作ノードが登録される。契約の区間が
 *   1 点の場合は登録しない。
 * @throws raden::util::Exception moves の記述子の weight が負・NaN・±Inf の場合 (登録時、常時検査)。
 * @throws raden::util::Exception 契約が不正な場合、初期値が NaN の場合、初期値が区間の外にある場合、または
 *   `model.AddMove` の登録失敗 (透過)。
 * @pre var は Model::AddDecisionVar で宣言済みであること。
 * @note 初期値の検査は moves が空でも行う。
 * @note 同じ変数へは 1 度だけ呼ぶ (複数回の呼び出しは非推奨)。
 * @note Debug では、規則を Move の契約 "scalar_moves"
 *   (`Model::AddMoveContract`) として張る。同じ変数を書く別の Move が契約を破れば、その手の後で
 *   破った Move を名指して送出する。
 */
template <ScalarMoveValue T, MoveSpecType MovesT = StandardScalarMoveSpec>
void AddScalarMoves(Model& model, const Var<T> var, const ScalarMoveRules<T>& rules,
                    const MovesT& moves = StandardScalarMoves()) {
    detail::ResolveScalarRules(model, var, rules, true);
    detail::AddScalarRulesContract(model, var, rules);
    detail::ApplyScalarMoves(model, var, rules, moves);
}

/**
 * @brief 宣言済みのスカラー変数配列へ群の操作を張る。キーごとに独立したスカラーの決定を束ねる。
 * @note 操作ノードは記述子 1 つにつき束全体へ 1 つ張られ、駆動時に可動メンバーを一様に引いてからそのメンバーの
 *   契約で抽選する。moves の weight はそのまま束の重みになり、束の選出頻度はメンバー数に依存しない。
 *   固定キーと、区間が 1 点のメンバーは抽選対象に入らない。契約の検査はメンバーごとに単一版と同じ。
 * @tparam Key StrongIdType を満たすキー型。
 * @tparam T スカラーの値型 (ScalarMoveValue: bool を除く整数・浮動小数)。
 * @tparam MovesT MoveSpec 型。
 * @param model 操作ノードを登録するモデル。
 * @param vars メンバーの変数群。
 * @param rules メンバーごとの契約と、操作を張らないキー。
 * @param moves 配列全体へ張る操作の集合。既定は標準ミックス。
 * @post moves の指定に従い "scalar_redraw_move" / "scalar_step_move" 群操作ノードが登録される。抽選対象の
 *   メンバーが 1 つも無い場合 (空の配列を含む) は何も登録しない。
 * @throws raden::util::Exception moves の記述子の weight が負・NaN・±Inf の場合 (登録時、常時検査)。
 * @throws raden::util::Exception rules の定数の欄 (fixed_keys) が未発行か、model 以外のモデルで発行された場合
 * (登録時)。
 * @throws raden::util::Exception vars の発行元が model と違う場合 (未発行の配列を含む)、vars と rules.members の
 *   要素数が一致しない場合、rules.fixed_keys がメンバーの範囲外のキーを含む場合、または各メンバーの契約の検査に
 *   失敗した場合 (透過)。
 * @complexity O(メンバー数 + |fixed_keys|)。
 * @note 同じ変数へは 1 度だけ呼ぶ (複数回の呼び出しは非推奨)。
 * @note Debug では、可動メンバーごとに規則を Move の契約 "scalar_moves"
 *   (`Model::AddMoveContract`) として張る。同じ変数を書く別の Move が契約を破れば、その手の後で
 *   破った Move を名指して送出する。
 */
template <raden::util::StrongIdType Key, ScalarMoveValue T, MoveSpecType MovesT = StandardScalarMoveSpec>
void AddScalarMoves(Model& model, const VarArray<Key, T>& vars, const ScalarArrayMoveRules<Key, T>& rules,
                    const MovesT& moves = StandardScalarMoves()) {
    model.CheckHandleModelId(vars);
    if (vars.size() != rules.members.size()) [[unlikely]] {
        throw raden::util::Exception("変数と契約のメンバー数が一致しません。変数=" + std::to_string(vars.size()) +
                                         " 契約=" + std::to_string(rules.members.size()));
    }

    detail::ScalarArrayContext<Key, T> array;
    array.vars = detail::VarsOf(vars);
    array.rules = rules.members;
    array.is_movable = detail::MakeMovableFlags(model.GetModelId(), rules.fixed_keys, vars.size(),
                                                detail::FirstMemberLabel(model, vars));
    detail::CheckMoveSpecWeights(moves);
    if (vars.empty()) return;
    for (const auto key : vars.GetKeys()) {
        detail::ResolveScalarRules(model, vars[key], rules.members[key], array.is_movable[key]);
        if (array.is_movable[key]) detail::AddScalarRulesContract(model, vars[key], rules.members[key]);
    }
    detail::ApplyScalarArrayMoves(model, array, moves);
}

/**
 * @brief 宣言済みの bool の決定変数へ Flip の操作を張る。
 * @tparam MovesT MoveSpec 型。
 * @param model 操作ノードを登録するモデル。
 * @param var 対象の bool 変数。
 * @param moves 張る操作の集合。既定は標準ミックス (Flip)。
 * @post moves の指定に従い "scalar_flip_move" 操作ノードが登録される。
 * @throws raden::util::Exception moves の記述子の weight が負・NaN・±Inf の場合 (登録時、常時検査)。
 * @throws raden::util::Exception `model.AddMove` の登録失敗 (透過)。
 * @note 同じ変数へは 1 度だけ呼ぶ (複数回の呼び出しは非推奨)。
 */
template <MoveSpecType MovesT = StandardFlipMoveSpec>
void AddScalarMoves(Model& model, const Var<bool> var, const MovesT& moves = StandardFlipMoves()) {
    detail::ApplyScalarFlipMoves(model, var, moves);
}

/**
 * @brief 宣言済みの bool の決定変数配列へ群の Flip 操作を張る。
 * @note 操作ノードは記述子 1 つにつき束全体へ 1 つ張られ、駆動時に可動メンバーを一様に引いて反転する。
 *   moves の weight はそのまま束の重みになり、束の選出頻度はメンバー数に依存しない。
 * @tparam Key StrongIdType を満たすキー型。
 * @tparam MovesT MoveSpec 型。
 * @param model 操作ノードを登録するモデル。
 * @param vars メンバーの変数群。
 * @param rules 配列の契約 (操作を張らないキー)。省略 (`{}`) は全メンバー可動。
 * @param moves 配列全体へ張る操作の集合。既定は標準ミックス (Flip)。
 * @post moves の指定に従い "scalar_flip_move" 群操作ノードが登録される。抽選対象のメンバーが 1 つも無い場合
 *   (空の配列を含む) は何も登録しない。
 * @throws raden::util::Exception moves の記述子の weight が負・NaN・±Inf の場合 (登録時、常時検査)。
 * @throws raden::util::Exception rules の定数の欄 (fixed_keys) が未発行か、model 以外のモデルで発行された場合
 * (登録時)。
 * @throws raden::util::Exception vars の発行元が model と違う場合 (未発行の配列を含む)、または rules.fixed_keys が
 *   メンバーの範囲外のキーを含む場合。
 * @complexity O(メンバー数 + |fixed_keys|)。
 * @note 同じ変数へは 1 度だけ呼ぶ (複数回の呼び出しは非推奨)。
 */
template <raden::util::StrongIdType Key, MoveSpecType MovesT = StandardFlipMoveSpec>
void AddScalarMoves(Model& model, const VarArray<Key, bool>& vars, const FixedKeysMoveRules<Key>& rules = {},
                    const MovesT& moves = StandardFlipMoves()) {
    model.CheckHandleModelId(vars);
    detail::ScalarFlipArrayContext<Key> array;
    array.vars = detail::VarsOf(vars);
    array.is_movable = detail::MakeMovableFlags(model.GetModelId(), rules.fixed_keys, vars.size(),
                                                detail::FirstMemberLabel(model, vars));
    detail::CheckMoveSpecWeights(moves);
    if (vars.empty()) return;
    detail::ApplyScalarFlipMoves(model, array, moves);
}

}  // namespace raden::cbls

#endif  // RADEN_CBLS_SCALAR_MOVE_H
