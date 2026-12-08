#ifndef RADEN_CBLS_ORDERED_MOVE_H
#define RADEN_CBLS_ORDERED_MOVE_H

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "raden/cbls/decision_spec.h"
#include "raden/cbls/definition.h"
#include "raden/cbls/detail/initial_value_violation.h"
#include "raden/cbls/detail/partition_array.h"
#include "raden/cbls/key_space.h"
#include "raden/cbls/model.h"
#include "raden/cbls/move_accept.h"
#include "raden/cbls/move_spec.h"
#include "raden/cbls/order_relations.h"
#include "raden/cbls/ordered_container.h"
#include "raden/cbls/ordered_op.h"
#include "raden/cbls/tuning.h"
#include "raden/cbls/var.h"
#include "raden/cbls/var_accessor.h"
#include "raden/cbls/var_impl.h"
#include "raden/cbls/var_ref.h"
#include "raden/cbls/work_handle.h"
#include "raden/cbls/work_ref.h"
#include "raden/definition.h"
#include "raden/util/epoch_flag_set.h"
#include "raden/util/exception.h"
#include "raden/util/id_vector.h"
#include "raden/util/random.h"
#include "raden/util/variant_visitor.h"

namespace raden::cbls {

namespace detail {

struct OrderRepairScratchAccess;

template <class T>
struct OrderedRepairNode {
    std::size_t pos;
    T key;
};

template <class T>
struct OrderedRepairScratch {
    raden::util::EpochFlagSet<T> mark;
    std::vector<T> stack;
    std::vector<OrderedRepairNode<T>> nodes;
    std::vector<T> segment;
    std::vector<std::size_t> identity_tag;
};

}  // namespace detail

/** @brief 並びの修復が使う作業領域。AddOrderRepairScratch が確保し、RepairOrderRelations へそのまま渡す。 */
template <class T>
class OrderRepairScratch {
   public:
    OrderRepairScratch() = default;

   private:
    friend struct detail::OrderRepairScratchAccess;

    explicit OrderRepairScratch(detail::OrderedRepairScratch<T> impl) : impl_(std::move(impl)) {}

    detail::OrderedRepairScratch<T> impl_;
};

namespace detail {

struct OrderRepairScratchAccess {
    template <class T>
    static OrderRepairScratch<T> Wrap(OrderedRepairScratch<T> impl) {
        return OrderRepairScratch<T>(std::move(impl));
    }
    template <class T>
    static OrderedRepairScratch<T>& Get(OrderRepairScratch<T>& scratch) noexcept {
        return scratch.impl_;
    }
    template <class T>
    static const OrderedRepairScratch<T>& Get(const OrderRepairScratch<T>& scratch) noexcept {
        return scratch.impl_;
    }
};

template <class T>
OrderedRepairScratch<T> BuildInitScratch(const OrderRelationsState<T>& state) {
    OrderedRepairScratch<T> init_scratch;
    if (state.is_dependency) {
        init_scratch.mark.Resize(state.size);
        init_scratch.stack.reserve(state.size);
        init_scratch.nodes.reserve(state.size);
        init_scratch.identity_tag.assign(state.size, 0);
    }
    return init_scratch;
}

template <OrderedContainer Container>
std::pair<std::size_t, std::size_t> AffectedWindow(const Container& order) {
    const AffectedIndexRange range = GetAffectedIndexRange(order.GetOperations());
    if constexpr (SequenceContainer<Container>) {
        if (order.empty()) return {1, 0};
        return {range.min_index, std::min(range.max_index, order.size() - 1)};
    } else {
        return {range.min_index, range.max_index};
    }
}

[[noreturn]] inline void ThrowVariableLengthOpNotRepairable() {
    throw raden::util::Exception(
        "要素を加える操作 (Insert 系) を含む操作列は並びの関係を修復できません。挿入する要素は関係を満たす位置へ"
        "置いてください。");
}

enum class RepairDirection { Left, Right };

template <class T, OrderedContainer Container>
void RepairMove(const T& target, Container& order, const OrderRelationsState<T>& state, OrderedRepairScratch<T>& sc,
                RepairDirection direction) {
    const raden::util::IdVector<T, std::vector<T>>& deps =
        direction == RepairDirection::Left ? state.preds : state.posts;
    const std::size_t target_pos = order.GetPosition(target);

    sc.mark.Clear();
    sc.stack.clear();
    sc.nodes.clear();

    auto violates = [direction, target_pos](std::size_t dep_pos) {
        return direction == RepairDirection::Left ? dep_pos > target_pos : dep_pos < target_pos;
    };

    sc.mark.Set(target);
    sc.stack.push_back(target);
    while (!sc.stack.empty()) {
        const T v = sc.stack.back();
        sc.stack.pop_back();
        for (const T& u : deps[v]) {
            if (sc.mark.Test(u)) continue;
            if constexpr (SequenceContainer<Container>) {
                if (!order.contains(u)) {
                    sc.mark.Set(u);
                    sc.stack.push_back(u);
                    continue;
                }
            }
            const std::size_t u_pos = order.GetPosition(u);
            if (!violates(u_pos)) continue;
            sc.mark.Set(u);
            sc.stack.push_back(u);
            sc.nodes.push_back(OrderedRepairNode<T>{u_pos, u});
        }
    }
    if (sc.nodes.empty()) return;

    std::sort(sc.nodes.begin(), sc.nodes.end(),
              [direction](const OrderedRepairNode<T>& a, const OrderedRepairNode<T>& b) {
                  return direction == RepairDirection::Left ? a.pos < b.pos : a.pos > b.pos;
              });
    for (const OrderedRepairNode<T>& node : sc.nodes) {
        const std::size_t u_pos = order.GetPosition(node.key);
        const std::size_t t_pos = order.GetPosition(target);
        if (direction == RepairDirection::Left ? u_pos > t_pos : u_pos < t_pos) order.Move(u_pos, t_pos);
    }
}

template <class T, OrderedContainer Container, class Hits>
bool AnyPresentDep(const Container& order, const raden::util::IdVector<T, std::vector<T>>& deps,
                   OrderedRepairScratch<T>& sc, const T elem, Hits hits) {
    if constexpr (SequenceContainer<Container>) {
        bool walking = false;
        for (const T& u : deps[elem]) {
            if (order.contains(u)) {
                if (hits(order.GetPosition(u))) return true;
                continue;
            }
            if (!walking) {
                sc.mark.Clear();
                sc.stack.clear();
                walking = true;
            }
            if (sc.mark.Test(u)) continue;
            sc.mark.Set(u);
            sc.stack.push_back(u);
        }
        if (!walking) return false;
        while (!sc.stack.empty()) {
            const T v = sc.stack.back();
            sc.stack.pop_back();
            for (const T& u : deps[v]) {
                if (sc.mark.Test(u)) continue;
                sc.mark.Set(u);
                if (order.contains(u)) {
                    if (hits(order.GetPosition(u))) return true;
                    continue;
                }
                sc.stack.push_back(u);
            }
        }
        return false;
    } else {
        for (const T& u : deps[elem]) {
            if (hits(order.GetPosition(u))) return true;
        }
        return false;
    }
}

template <class T, OrderedContainer Container>
void RepairWindowToFixpoint(Container& order, const OrderRelationsState<T>& state, OrderedRepairScratch<T>& sc) {
    [[maybe_unused]] std::size_t repair_count = 0;
    [[maybe_unused]] std::size_t repair_limit = state.edges.size();
    if constexpr (SequenceContainer<Container>) repair_limit = order.size() * (order.size() - 1) / 2;
    bool has_remaining = true;
    while (has_remaining) {
        has_remaining = false;
        const auto [lo, hi] = AffectedWindow(order);
        for (std::size_t p = lo; p <= hi; ++p) {
            const T elem = order[p];
            if (!AnyPresentDep(order, state.preds, sc, elem, [p](const std::size_t pos) { return pos > p; })) {
                continue;
            }
            if constexpr (raden::kIsDebug) {
                if (!(++repair_count <= repair_limit)) [[unlikely]] {
                    throw raden::util::Exception(
                        "前後関係の修復が収束しません (RepairMove の呼び出し回数が違反数の上限 " +
                        std::to_string(repair_limit) + " を超えました)。elem=" + elem.ToString());
                }
            }
            RepairMove(elem, order, state, sc, RepairDirection::Left);
            has_remaining = true;
        }
    }
}

template <class T, OrderedContainer Container>
void RepairReversedRange(Container& order, const OrderRelationsState<T>& state, OrderedRepairScratch<T>& sc,
                         const std::size_t start, const std::size_t end) {
    const std::size_t mid = (start + end) / 2;

    for (std::size_t p = mid + 1; p <= end; ++p) {
        const T elem = order[p];
        if (AnyPresentDep(order, state.posts, sc, elem, [p](const std::size_t pos) { return pos < p; })) {
            RepairMove(elem, order, state, sc, RepairDirection::Right);
        }
    }

    for (std::size_t p = (mid > start ? mid - 1 : start);; --p) {
        const T elem = order[p];
        if (AnyPresentDep(order, state.preds, sc, elem, [p](const std::size_t pos) { return pos > p; })) {
            RepairMove(elem, order, state, sc, RepairDirection::Left);
        }
        if (p == start) break;
    }

    RepairWindowToFixpoint(order, state, sc);
}

template <OrderedContainer Container>
bool IsRepairNetIdentity(const Container& order, std::vector<std::size_t>& tag) {
    using T = typename Container::value_type;
    const auto& ops = order.GetOperations();
    if (ops.empty()) return true;

    const auto [lo, hi] = AffectedWindow(order);
    const auto at = [&tag](std::size_t i) { return tag.begin() + static_cast<std::ptrdiff_t>(i); };

    for (std::size_t i = lo; i <= hi; ++i) tag[i] = i;

    for (const auto& operation : ops) {
        raden::util::VisitVariant(
            operation,
            [&](const MoveOp<T>& op) {
                if (op.src_index < op.dst_index) {
                    std::rotate(at(op.src_index), at(op.src_index + 1), at(op.dst_index + 1));
                } else {
                    std::rotate(at(op.dst_index), at(op.src_index), at(op.src_index + 1));
                }
            },
            [&](const SwapOp<T>& op) { std::swap(tag[op.pos1], tag[op.pos2]); },
            [&](const ReverseOp<T>& op) { std::reverse(at(op.start), at(op.end + 1)); },
            [&](const MoveRangeOp<T>& op) {
                if (op.src_index < op.dst_index) {
                    std::rotate(at(op.src_index), at(op.src_index + op.length), at(op.dst_index + op.length));
                } else {
                    std::rotate(at(op.dst_index), at(op.src_index), at(op.src_index + op.length));
                }
            },
            [](const auto&) { ThrowVariableLengthOpNotRepairable(); });
    }

    for (std::size_t i = lo; i <= hi; ++i) {
        if (tag[i] != i) return false;
    }
    return true;
}

template <class T>
struct OrderedMoveContext {
    std::shared_ptr<const OrderRelationsState<T>> relations;
    WorkHandle<OrderRepairScratch<T>> scratch;
    std::size_t fixed_prefix_len = 0;
    std::size_t size_bound = 0;
    std::shared_ptr<const std::vector<T>> fixed_prefix;
    bool order_unique = false;
};

template <class T, OrderedContainer Container>
void AuditFeasibleOnDrive([[maybe_unused]] const Container& order, [[maybe_unused]] const OrderedMoveContext<T>& ctx,
                          [[maybe_unused]] const char* node_name) noexcept(!raden::kIsDebug) {
    if constexpr (raden::kIsDebug) {
        if (!(ctx.fixed_prefix->size() <= order.size())) {
            throw raden::util::Exception(
                std::string("検出箇所=") + node_name +
                " の駆動時、並びが固定接頭辞より短くなっています (契約を通さない操作ノードが疑われます)。size = " +
                std::to_string(order.size()) + " fixed_prefix_len = " + std::to_string(ctx.fixed_prefix->size()));
        }
        for (std::size_t i = 0; i < ctx.fixed_prefix->size(); ++i) {
            if (order[i] != (*ctx.fixed_prefix)[i]) {
                throw raden::util::Exception(std::string("検出箇所=") + node_name +
                                                 " の駆動時、固定接頭辞が登録時の並びと一致しません "
                                                 "(契約を通さない操作ノードが疑われます)。position = " +
                                                 std::to_string(i) +
                                                 " expected = " + (*ctx.fixed_prefix)[i].ToString() +
                                                 " actual = " + order[i].ToString());
            }
        }
        const std::string context = std::string("検出箇所=") + node_name +
                                    " の駆動時 (契約を通さない操作ノードが"
                                    "疑われます)";
        if (!ctx.relations->is_dependency) return;
        ThrowIfPrecedenceViolated(order, *ctx.relations, context);
    }
}

template <OrderedContainer Container, class T>
bool HasMovableAtLeast([[maybe_unused]] const Container& current, [[maybe_unused]] const OrderedMoveContext<T>& ctx,
                       [[maybe_unused]] const std::size_t min_movable) noexcept {
    if constexpr (SequenceContainer<Container>) {
        return current.size() >= ctx.fixed_prefix_len + min_movable;
    } else {
        return true;
    }
}

}  // namespace detail

struct OrderedMoveKind {};

/**
 * @brief 操作の相手候補集合 S(A) の絞り方を表す候補源に共通の静的インタフェース。
 * @note 候補源は次の 5 点を提供する。
 * - `kLabelInfix`: ノード名 `<変数の型>_ordered_<infix><op>_move` の中置語。候補源ごとに異なる語を持つ
 * - `kPeekCount`: 候補源が操作ノードへ追加する覗き見入力の個数。述語へは追加分を落として転送する
 * - `Validate(ctx)`: 登録時の前検査 (操作を張るかの判定より前に走る)
 * - `MakePeek(model, var)`: 候補源が駆動時に読む覗き見入力の宣言 (操作を張るかの判定より後に走る)
 * - 抽選: 対源は `Draw(rng, current, ctx, input_refs, va, pos1, pos2)` で可動域内の相異なる 2 位置を、
 *   区間源は `DrawInterval(rng, current, ctx, input_refs, va, start, end)` で可動域内の区間 [start, end]
 *   を返す。引けなければ false
 * 任意で `kAlwaysDraws` を true で公開すると、抽選が必ず成立する (false を返さない) ことを表明する。
 * 表明した候補源は引き直しの要因に数えない。
 */
template <class S>
concept OrderedCandidateSource = requires {
    { S::kLabelInfix } -> std::convertible_to<std::string_view>;
    { S::kPeekCount } -> std::convertible_to<std::size_t>;
};

/** @brief 反転区間を直接引く候補源 (TwoOpt 専用)。 */
template <class S>
concept OrderedIntervalSource = OrderedCandidateSource<S> && requires(const S& s) {
    requires S::kDrawsInterval;
    { s.min_len } -> std::convertible_to<std::size_t>;
};

template <class S>
concept OrderedPairSource = OrderedCandidateSource<S> && !OrderedIntervalSource<S>;

template <class S>
inline constexpr bool kSourceAlwaysDraws = requires { requires S::kAlwaysDraws; };

/** @brief 位置対を可動域から一様に引く、Relocate / Swap / TwoOpt / OrOpt の既定の候補源。 */
struct UniformPairSource {
    static constexpr std::string_view kLabelInfix = "";
    static constexpr std::size_t kPeekCount = 0;
    static constexpr bool kAlwaysDraws = true;

    template <class T>
    void Validate(const detail::OrderedMoveContext<T>&) const noexcept {}

    template <OrderedContainer Container>
    PeekSpec<> MakePeek(Model&, Var<Container>) const noexcept {
        return Peek();
    }

    /**
     * @brief 可動域 [fixed_prefix_len, size) から相異なる 2 位置を一様に引く。
     * @complexity O(1)。
     */
    template <OrderedContainer Container, class T, class InputRefs>
    bool Draw(raden::util::RandomEngine& rng, const Container& current, const detail::OrderedMoveContext<T>& ctx,
              const InputRefs&, const VarAccessor&, std::size_t& pos1, std::size_t& pos2) const {
        const auto& [p1, p2] = rng.DrawTwoDistinctInts<std::size_t>(ctx.fixed_prefix_len, current.size() - 1);
        pos1 = p1;
        pos2 = p2;
        return true;
    }
};

/**
 * @brief 反転区間を長さ範囲から直接引く TwoOpt の候補源。
 * @note 区間長を [min_len, max_len] から一様に引いてから開始位置を一様に引く。上限は可動域の長さに丸められる。
 */
struct UniformRangeSource {
    static constexpr std::string_view kLabelInfix = "range_";
    static constexpr std::size_t kPeekCount = 0;
    static constexpr bool kDrawsInterval = true;
    static constexpr bool kAlwaysDraws = true;

    /** @brief 抽選する区間長の下限 (2 以上) */
    std::size_t min_len;
    /** @brief 抽選する区間長の上限 (inclusive)。nullopt で無制限 */
    std::optional<std::size_t> max_len;

    template <class T>
    void Validate(const detail::OrderedMoveContext<T>&) const noexcept {}

    template <OrderedContainer Container>
    PeekSpec<> MakePeek(Model&, Var<Container>) const noexcept {
        return Peek();
    }

    /**
     * @brief 可動域内の区間 [start, end] を引く。
     * @pre 可動域の長さが min_len 以上であること。
     * @complexity O(1)。
     */
    template <OrderedContainer Container, class T, class InputRefs>
    bool DrawInterval(raden::util::RandomEngine& rng, const Container& current,
                      const detail::OrderedMoveContext<T>& ctx, const InputRefs&, const VarAccessor&,
                      std::size_t& start, std::size_t& end) const {
        const std::size_t size = current.size();
        const std::size_t lo = ctx.fixed_prefix_len;
        const std::size_t len = rng.DrawInt<std::size_t>(min_len, std::min(max_len.value_or(size), size - lo));
        start = rng.DrawInt<std::size_t>(lo, size - len);
        end = start + len - 1;
        return true;
    }
};

/**
 * @brief 反転区間を長さ範囲から引く候補源を作る。`OrderedTwoOptMove(weight, UniformRange(2, 8))` の形で渡す。
 * @param max_len 抽選する区間長の上限 (inclusive)。nullopt で無制限。
 * @throws raden::util::Exception min_len が 2 未満、または max_len を超える場合。
 */
inline UniformRangeSource UniformRange(const std::size_t min_len,
                                       const std::optional<std::size_t> max_len = std::nullopt) {
    if (!(2 <= min_len && (!max_len.has_value() || min_len <= *max_len))) [[unlikely]] {
        throw raden::util::Exception("2-opt の区間長範囲が不正です。min_len = " + std::to_string(min_len) +
                                         " max_len = " + (max_len.has_value() ? std::to_string(*max_len) : "なし"));
    }
    return {min_len, max_len};
}

/**
 * @brief 並びの要素移動 (Relocate) 操作の記述子。
 * @tparam Source 位置対の候補源 (OrderedPairSource)。
 */
template <class Source, class Accept>
struct OrderedRelocateMoveSpec {
    using Kind = OrderedMoveKind;
    double weight;
    Source source;
    Accept accept;
};

/**
 * @brief 並びの要素交換 (Swap) 操作の記述子。
 * @tparam Source 位置対の候補源 (OrderedPairSource)。
 */
template <class Source, class Accept>
struct OrderedSwapMoveSpec {
    using Kind = OrderedMoveKind;
    double weight;
    Source source;
    Accept accept;
};

/**
 * @brief 並びの区間反転 (2-opt) 操作の記述子。
 * @tparam Source 候補源 (OrderedCandidateSource)。
 */
template <class Source, class Accept>
struct OrderedTwoOptMoveSpec {
    using Kind = OrderedMoveKind;
    double weight;
    Source source;
    Accept accept;
};

/**
 * @brief 並びの連続セグメント移動 (Or-opt) 操作の記述子。
 * @tparam Source 位置対の候補源 (OrderedPairSource)。
 */
template <class Source, class Accept>
struct OrderedOrOptMoveSpec {
    using Kind = OrderedMoveKind;
    double weight;
    Source source;
    std::size_t min_segment_len;
    std::size_t max_segment_len;
    Accept accept;
};

/**
 * @brief 並びの要素移動 (Relocate) 操作を記述する。位置対は可動域から一様に引く。
 * @note 位置対 (A, B) を引き、A を B の隣へ移動する (A が前方から来れば B の直後、後方から来れば B の直前)。
 *   前後関係がある場合は移動後に依存要素の修復を行う。隣接 2 要素の交換は (A, B) と (B, A) の 2 通りから
 *   作られるため、移動後の並びのうち隣接交換は他の 2 倍の確率で選ばれる。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 述語は
 *        `bool(const VarAccessor&, raden::util::RandomEngine& rng, const auto& peek_refs, const Container& order,
 *        std::size_t from, std::size_t to)` を満たすこと (Container は対象の変数の型)。
 *        order は操作適用前の状態で、位置が変わるのは区間 [min(from, to), max(from, to)] の要素 (回転)
 *        である。
 * @post 可動域の長さが 2 未満、または前後関係が順序を一意に確定させる場合は操作を張らない。
 * @post 張られた操作は、述語が棄却すれば `detail::kAcceptRetryLimit` 回まで選出を引き直し、採用できる選出を
 *       引けなければ操作をスキップする (false 返却)。述語が無ければ引き直さない。
 * @post 修復で並びが操作前と完全一致へ戻った場合は、引き直さずに操作をスキップする (false 返却)。
 * @complexity 張られた操作の 1 反復あたり O(d) (d は移動距離で n 以下、n は並びの長さ)。
 *   塊の列の記憶域では O(d) が O(B + log(n / B)) になる (B は塊の大きさの上限)。
 *   前後関係があれば、修復に O(動く依存要素の数 × n) が加わる。
 *   想定規模は並びの長さ n = 1〜10⁴ (典型 10²〜10³)、塊の列の記憶域では n = 10³〜10⁶ (典型 10⁴)、動く依存要素の数 0〜n
 * (典型は数件)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
    requires(!OrderedCandidateSource<Accept>)
OrderedRelocateMoveSpec<UniformPairSource, Accept> OrderedRelocateMove(const double weight, Accept accept = Accept{}) {
    return {weight, UniformPairSource{}, std::move(accept)};
}

/**
 * @brief 並びの要素移動 (Relocate) 操作を記述する。位置対の引き方を候補源で指定する。
 * @note 操作の内容は一様版と同じ。同じ変数へ一様版と併せて並べられ、ノード名は候補源ごとに異なる。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 述語の形は一様版と同じで、覗き見入力には候補源が
 *        追加する分は含まれない。
 * @post 可動域の長さが 2 未満、または前後関係が順序を一意に確定させる場合は操作を張らない。
 * @post 張られた操作は、候補源が位置対を引けなかった場合と述語が棄却した場合に `detail::kAcceptRetryLimit`
 *       回まで選出を引き直し、採用できる選出を引けなければ操作をスキップする (false 返却)。
 * @post 修復で並びが操作前と完全一致へ戻った場合は、引き直さずに操作をスキップする (false 返却)。
 * @complexity 張られた操作の 1 反復あたり、O(d) と候補源の抽選 1 回の費用 (d は移動距離で n 以下、
 *   n は並びの長さ)。塊の列の記憶域では O(d) が O(B + log(n / B)) になる (B は塊の大きさの上限)。
 *   前後関係があれば、修復に O(動く依存要素の数 × n) が加わる。
 *   想定規模は並びの長さ n = 1〜10⁴ (典型 10²〜10³)、塊の列の記憶域では n = 10³〜10⁶ (典型 10⁴)、動く依存要素の数 0〜n
 * (典型は数件)。
 */
template <OrderedPairSource Source, class Accept = AcceptSpec<detail::AcceptAll>>
OrderedRelocateMoveSpec<Source, Accept> OrderedRelocateMove(const double weight, Source source,
                                                            Accept accept = Accept{}) {
    return {weight, std::move(source), std::move(accept)};
}

/**
 * @brief 並びの要素交換 (Swap) 操作を記述する。位置対は可動域から一様に引く。
 * @note ランダムな 2 要素を交換し、交換後に依存要素の修復を行う。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 述語は
 *        `bool(const VarAccessor&, raden::util::RandomEngine& rng, const auto& peek_refs, const Container& order,
 *        std::size_t pos1, std::size_t pos2)` を満たすこと。
 *        order は操作適用前の状態で、位置が変わるのは pos1 と pos2 の 2 要素のみである。
 * @post 可動域の長さが 2 未満、または前後関係が順序を一意に確定させる場合は操作を張らない。
 * @post 張られた操作は、前後関係のあるペアを引いた場合と述語が棄却した場合に `detail::kAcceptRetryLimit` 回まで
 *       引き直し、採用できるペアを引けなかった場合、または修復で並びが元へ戻った場合に操作をスキップする
 *       (false 返却)。前後関係も述語も無ければ引き直さない。
 * @complexity 張られた操作の 1 反復あたり O(1)。塊の列の記憶域では O(log(n / B)) (B は塊の大きさの上限)。
 *   前後関係があれば、修復に O(動く依存要素の数 × n) が加わる (n は並びの長さ)。
 *   想定規模は並びの長さ n = 1〜10⁴ (典型 10²〜10³)、塊の列の記憶域では n = 10³〜10⁶ (典型 10⁴)、動く依存要素の数 0〜n
 * (典型は数件)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
    requires(!OrderedCandidateSource<Accept>)
OrderedSwapMoveSpec<UniformPairSource, Accept> OrderedSwapMove(const double weight, Accept accept = Accept{}) {
    return {weight, UniformPairSource{}, std::move(accept)};
}

/**
 * @brief 並びの要素交換 (Swap) 操作を記述する。位置対の引き方を候補源で指定する。
 * @note 操作の内容は一様版と同じ。同じ変数へ一様版と併せて並べられ、ノード名は候補源ごとに異なる。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 述語の形は一様版と同じで、覗き見入力には候補源が
 *        追加する分は含まれない。
 * @post 可動域の長さが 2 未満、または前後関係が順序を一意に確定させる場合は操作を張らない。
 * @post 張られた操作は、候補源が位置対を引けなかった場合、前後関係のあるペアを引いた場合、述語が棄却した
 *       場合に `detail::kAcceptRetryLimit` 回まで引き直し、採用できるペアを引けなかった場合、または修復で
 *       並びが元へ戻った場合に操作をスキップする (false 返却)。
 * @complexity 張られた操作の 1 反復あたり、O(1) と候補源の抽選 1 回の費用。塊の列の記憶域では O(1) が
 *   O(log(n / B)) になる (B は塊の大きさの上限)。
 *   前後関係があれば、修復に O(動く依存要素の数 × n) が加わる (n は並びの長さ)。
 *   想定規模は並びの長さ n = 1〜10⁴ (典型 10²〜10³)、塊の列の記憶域では n = 10³〜10⁶ (典型 10⁴)、動く依存要素の数 0〜n
 * (典型は数件)。
 */
template <OrderedPairSource Source, class Accept = AcceptSpec<detail::AcceptAll>>
OrderedSwapMoveSpec<Source, Accept> OrderedSwapMove(const double weight, Source source, Accept accept = Accept{}) {
    return {weight, std::move(source), std::move(accept)};
}

/**
 * @brief 並びの区間反転 (2-opt) 操作を記述する。反転区間は可動域から一様に引く。
 * @note 可動域から相異なる 2 位置を一様に引き、小さい方を s、大きい方を e として区間 [s, e] を反転する。
 *   可動域の先頭から始まる区間と末尾で終わる区間を含め、長さ 2 以上の全区間を等しい確率で引き、抽選の段で
 *   棄却しない。前後関係がある場合は反転後に依存要素の修復を行う。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 述語は
 *        `bool(const VarAccessor&, raden::util::RandomEngine& rng, const auto& peek_refs, const Container& order,
 *        std::size_t start, std::size_t end)` を満たすこと。
 *        order は操作適用前の状態で、位置が変わるのは区間 [start, end] の要素 (反転) である。
 * @post 可動域の長さが 2 未満、または前後関係が順序を一意に確定させる場合は操作を張らない。
 * @post 張られた操作は、述語があれば `detail::kAcceptRetryLimit` 回まで選出を引き直し、採用できる選出を
 *       引けなければ操作をスキップする (false 返却)。述語が無ければ引き直さない。
 * @post 修復で並びが操作前と完全一致へ戻った場合は、引き直さずに操作をスキップする (false 返却)。
 * @complexity 張られた操作の 1 反復あたり O(L) (L は反転区間長で n 以下、n は並びの長さ)。
 *   塊の列の記憶域では O(L + log(n / B)) (B は塊の大きさの上限)。
 *   前後関係があれば、修復に O(動いた区間の要素の依存の総数 + 動く依存要素の数 × n) が加わる。
 *   想定規模は並びの長さ n = 1〜10⁴ (典型 10²〜10³)、塊の列の記憶域では n = 10³〜10⁶ (典型 10⁴)、前後関係の辺数 E =
 * 0〜10⁵ (典型 n、依存の総数は 2E 以下)、 動く依存要素の数 0〜n (典型は数件)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
    requires(!OrderedCandidateSource<Accept>)
OrderedTwoOptMoveSpec<UniformPairSource, Accept> OrderedTwoOptMove(const double weight, Accept accept = Accept{}) {
    return {weight, UniformPairSource{}, std::move(accept)};
}

/**
 * @brief 並びの区間反転 (2-opt) 操作を記述する。候補源を指定する。
 * @note 相手候補集合を絞る対源 (距離近傍など) では、位置対 (A, B) を引き、両者の間の区間 [min + 1, max] を反転して
 *   A と B を結ぶ辺を新設する。A が B より後方にある場合に新設されるのは逆向きの辺 (B, A) であり、非対称
 *   行列ではその向きの距離になる。区間源 (UniformRange) では区間そのものを引いて反転し、可動域の一様の対源
 *   (UniformPairSource) では一様版と同じく引いた 2 位置の区間 [s, e] を反転する。同じ変数へ一様版と併せて
 *   並べられ、ノード名は候補源ごとに異なる。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param accept 述語の形は一様版と同じで、覗き見入力には候補源が
 *        追加する分は含まれない。
 * @post 相手候補集合を絞る対源では可動域の長さが 3 未満、可動域の一様の対源では 2 未満、区間源では区間長の
 *       下限未満、または前後関係が順序を一意に確定させる場合は操作を張らない。
 * @post 張られた操作は `detail::kAcceptRetryLimit` 回まで選出を引き直し (候補源が引けなかった場合、相手候補
 *       集合を絞る対源で隣接する位置対を引いた場合、述語による棄却)、採用できる選出を引けなければ操作を
 *       スキップする (false 返却)。区間源と可動域の一様の対源で述語が無ければ引き直さない。
 * @post 修復で並びが操作前と完全一致へ戻った場合は、引き直さずに操作をスキップする (false 返却)。
 * @complexity 張られた操作の 1 反復あたり、O(L) と候補源の抽選 1 回の費用 (L は反転区間長で n 以下、
 *   n は並びの長さ)。塊の列の記憶域では O(L) が O(L + log(n / B)) になる (B は塊の大きさの上限)。
 *   前後関係があれば、修復に O(動いた区間の要素の依存の総数 + 動く依存要素の数 × n) が加わる。
 *   想定規模は並びの長さ n = 1〜10⁴ (典型 10²〜10³)、塊の列の記憶域では n = 10³〜10⁶ (典型 10⁴)、前後関係の辺数 E =
 * 0〜10⁵ (典型 n、依存の総数は 2E 以下)、 動く依存要素の数 0〜n (典型は数件)。
 */
template <OrderedCandidateSource Source, class Accept = AcceptSpec<detail::AcceptAll>>
OrderedTwoOptMoveSpec<Source, Accept> OrderedTwoOptMove(const double weight, Source source, Accept accept = Accept{}) {
    return {weight, std::move(source), std::move(accept)};
}

/**
 * @brief 並びの連続セグメント移動 (Or-opt) 操作を記述する。位置対の引き方を候補源で指定する。
 * @note 位置対 (A, B) と長さ [min_segment_len, max_segment_len] を引き、A を先頭とする連続セグメントを B の隣へ
 *   一括移動する (B がセグメントより後方なら B の直後、前方なら B の直前)。上限は可動域の長さ - 1 に丸められる。
 *   前後関係がある場合は移動後にセグメント各要素の依存修復を行う。同じ変数へ一様版と併せて並べられ、ノード名は
 *   候補源ごとに異なる。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param max_segment_len 抽選するセグメント長の上限 (inclusive)。
 * @param accept 述語は
 *        `bool(const VarAccessor&, raden::util::RandomEngine& rng, const auto& peek_refs, const Container& order,
 *        std::size_t src, std::size_t len, std::size_t dst)` を
 *        満たすこと。order は操作適用前の状態で、移動対象は区間 [src, src + len) の要素、位置が変わるのは
 *        区間 [min(src, dst), max(src, dst) + len) の要素 (回転) である。dst は移動後のセグメント先頭位置。
 *        覗き見入力には候補源が追加する分は含まれない。
 * @post 可動域の長さが min_segment_len + 1 未満、または前後関係が順序を一意に確定させる場合は操作を張らない。
 * @post 可動域の一様の対源 (UniformPairSource) では、一様版と同じく述語が無ければ引き直さない。
 * @post 相手候補集合を絞る対源では、`detail::kAcceptRetryLimit` 回まで選出を引き直し (候補源が引けなかった
 *       場合、セグメントが末尾を越える、B がセグメント内、述語による棄却)、採用できる選出を引けなければ
 *       操作をスキップする (false 返却)。末尾越えと B がセグメント内の組は、述語が無くても引き直す。
 * @post 修復で並びが操作前と完全一致へ戻った場合は、引き直さずに操作をスキップする (false 返却)。
 * @throws raden::util::Exception min_segment_len が 2 未満、または max_segment_len を超える場合。
 * @complexity 張られた操作の 1 反復あたり、O(d + l) と候補源の抽選 1 回の費用 (d は移動距離、l は
 *   セグメント長で、いずれも n 以下。n は並びの長さ)。塊の列の記憶域では O(d + l) が O(l + B + log(n / B)) になる
 *   (B は塊の大きさの上限)。可動域の一様の対源では、長さの抽選に O(log (max_segment_len − min_segment_len + 1))
 *   が加わる。
 *   前後関係があれば、修復に O(動く依存要素の数 × n) が加わる。
 *   想定規模は並びの長さ n = 1〜10⁴ (典型 10²〜10³)、塊の列の記憶域では n = 10³〜10⁶ (典型 10⁴)、セグメント長 l =
 * 2〜max_segment_len (典型 2〜3)、 動く依存要素の数 0〜n (典型は数件)。
 */
template <OrderedPairSource Source, class Accept = AcceptSpec<detail::AcceptAll>>
OrderedOrOptMoveSpec<Source, Accept> OrderedOrOptMove(const double weight, Source source,
                                                      const std::size_t min_segment_len = kOrOptDefaultMinSegmentLen,
                                                      const std::size_t max_segment_len = kOrOptDefaultMaxSegmentLen,
                                                      Accept accept = Accept{}) {
    if (!(2 <= min_segment_len && min_segment_len <= max_segment_len)) [[unlikely]] {
        throw raden::util::Exception(
            "Or-opt のセグメント長範囲が不正です。min_segment_len = " + std::to_string(min_segment_len) +
            " max_segment_len = " + std::to_string(max_segment_len));
    }
    return {weight, std::move(source), min_segment_len, max_segment_len, std::move(accept)};
}

/**
 * @brief 並びの連続セグメント移動 (Or-opt) 操作を記述する。位置対は可動域から一様に引く。
 * @note 操作の内容と述語の形は候補源指定版と同じ。成り立つ手 (src, len, dst) を一様に選び、抽選の段で棄却しない。
 * @post 述語が無ければ引き直さない。述語が棄却すれば `detail::kAcceptRetryLimit` 回まで引き直し、採用できる
 *       選出を引けなければ操作をスキップする (false 返却)。
 * @post 修復で並びが操作前と完全一致へ戻った場合は、引き直さずに操作をスキップする (false 返却)。
 * @param weight 0 なら操作を張らない。負・NaN・±Inf は登録時に例外を送出する。
 * @param max_segment_len 抽選するセグメント長の上限 (inclusive)。
 * @throws raden::util::Exception min_segment_len が 2 未満、または max_segment_len を超える場合。
 * @complexity 張られた操作の 1 反復あたり O(d + l + log (max_segment_len − min_segment_len + 1)) (d は移動距離、
 *   l はセグメント長で、いずれも n 以下。n は並びの長さ。対数の項は長さの重み付きの抽選)。塊の列の記憶域では
 *   O(d + l) が O(l + B + log(n / B)) になる (B は塊の大きさの上限)。
 *   前後関係があれば、修復に O(動く依存要素の数 × n) が加わる。
 *   想定規模は並びの長さ n = 1〜10⁴ (典型 10²〜10³)、塊の列の記憶域では n = 10³〜10⁶ (典型 10⁴)、セグメント長 l =
 * 2〜max_segment_len (典型 2〜3)、 動く依存要素の数 0〜n (典型は数件)。
 */
template <class Accept = AcceptSpec<detail::AcceptAll>>
    requires(!OrderedCandidateSource<Accept>)
OrderedOrOptMoveSpec<UniformPairSource, Accept> OrderedOrOptMove(
    const double weight, const std::size_t min_segment_len = kOrOptDefaultMinSegmentLen,
    const std::size_t max_segment_len = kOrOptDefaultMaxSegmentLen, Accept accept = Accept{}) {
    return OrderedOrOptMove(weight, UniformPairSource{}, min_segment_len, max_segment_len, std::move(accept));
}

using StandardOrderedMoveSpec = MoveSpec<OrderedRelocateMoveSpec<UniformPairSource, AcceptSpec<detail::AcceptAll>>,
                                         OrderedSwapMoveSpec<UniformPairSource, AcceptSpec<detail::AcceptAll>>,
                                         OrderedTwoOptMoveSpec<UniformPairSource, AcceptSpec<detail::AcceptAll>>,
                                         OrderedOrOptMoveSpec<UniformPairSource, AcceptSpec<detail::AcceptAll>>>;

/**
 * @brief 標準ミックス (Relocate / Swap / TwoOpt / OrOpt) を指定した合計重みで記述する。
 * @note 標準配分は Relocate 0.40・Swap 0.40・OrOpt 0.19・TwoOpt 0.01。固有パラメータは既定値。
 * @param weight 束へ配る合計重み。標準配分にこの値を乗じた重みが各操作へ渡る。
 */
inline StandardOrderedMoveSpec StandardOrderedMoves(const double weight = 1.0) {
    return Moves(OrderedRelocateMove(weight * kOrderedStandardRelocateWeight),
                 OrderedSwapMove(weight * kOrderedStandardSwapWeight),
                 OrderedTwoOptMove(weight * kOrderedStandardTwoOptWeight),
                 OrderedOrOptMove(weight * kOrderedStandardOrOptWeight));
}

namespace detail {

template <class S>
inline constexpr bool kIsUniformPairSource = std::same_as<S, UniformPairSource>;

template <class T, OrderedContainer Container>
bool RepairOrderRelations(VarAccessor& var_accessor, const VarWriteRef<Container>& order_ref,
                          const OrderRelationsState<T>& state, const WorkRef<OrderRepairScratch<T>>& scratch_ref) {
    if (!state.is_dependency) return true;
    Container& order = var_accessor.MutateValue(order_ref);
    const std::size_t raw_op_count = order.GetOperations().size();
    if (raw_op_count == 0) return true;
    auto& sc = detail::OrderRepairScratchAccess::Get(var_accessor.MutateValue(scratch_ref));

    if constexpr (SequenceContainer<Container>) {
        bool has_erase = false;
        for (std::size_t i = 0; i < raw_op_count; ++i) {
            raden::util::VisitVariant(
                order.GetOperations()[i], [&](const EraseOp<T>&) { has_erase = true; },
                [&](const EraseRangeOp<T>&) { has_erase = true; },
                [](const InsertOp<T>&) { ThrowVariableLengthOpNotRepairable(); },
                [](const InsertRangeOp<T>&) { ThrowVariableLengthOpNotRepairable(); },
                [](const EraseInsertOp<T>&) { ThrowVariableLengthOpNotRepairable(); }, [](const auto&) {});
        }
        if (has_erase) {
            RepairWindowToFixpoint(order, state, sc);
            if constexpr (raden::kIsDebug) {
                ThrowIfPrecedenceViolated(order, state,
                                          "検出箇所=RepairOrderRelations の修復後 (修復の完全性が破れています)");
            }
            return true;
        }
    }

    for (std::size_t i = 0; i < raw_op_count; ++i) {
        const auto operation = order.GetOperations()[i];
        raden::util::VisitVariant(
            operation,
            [&](const MoveOp<T>& op) {
                if (op.src_index > op.dst_index) {
                    RepairMove(op.elem, order, state, sc, RepairDirection::Left);
                } else {
                    RepairMove(op.elem, order, state, sc, RepairDirection::Right);
                }
            },
            [&](const SwapOp<T>& op) {
                if (op.pos1 < op.pos2) {
                    RepairMove(op.elem1, order, state, sc, RepairDirection::Right);
                    RepairMove(op.elem2, order, state, sc, RepairDirection::Left);
                } else {
                    RepairMove(op.elem1, order, state, sc, RepairDirection::Left);
                    RepairMove(op.elem2, order, state, sc, RepairDirection::Right);
                }
            },
            [&](const ReverseOp<T>& op) { RepairReversedRange(order, state, sc, op.start, op.end); },
            [&](const MoveRangeOp<T>& op) {
                const auto segment_first = order.IteratorAt(op.dst_index);
                sc.segment.assign(segment_first, std::next(segment_first, static_cast<std::ptrdiff_t>(op.length)));
                for (const T& elem : sc.segment) {
                    if (op.src_index > op.dst_index) {
                        RepairMove(elem, order, state, sc, RepairDirection::Left);
                    } else {
                        RepairMove(elem, order, state, sc, RepairDirection::Right);
                    }
                }
            },
            [](const auto&) { ThrowVariableLengthOpNotRepairable(); });
    }

    if (raw_op_count > 1) {
        RepairWindowToFixpoint(order, state, sc);
    }

    if constexpr (raden::kIsDebug) {
        ThrowIfPrecedenceViolated(order, state, "検出箇所=RepairOrderRelations の修復後 (修復の完全性が破れています)");
    }

    const bool repaired = order.GetOperations().size() != raw_op_count;
    if ((repaired || raw_op_count > 1) && IsRepairNetIdentity(order, sc.identity_tag)) return false;
    return true;
}

inline constexpr std::size_t kOrderedPairMinMovable = 2;

template <OrderedCandidateSource Source>
std::size_t TwoOptMinMovable([[maybe_unused]] const Source& source) noexcept {
    if constexpr (OrderedIntervalSource<Source>) {
        return source.min_len;
    } else if constexpr (kIsUniformPairSource<Source>) {
        return 2;
    } else {
        return 3;
    }
}

inline std::size_t OrOptMinMovable(const std::size_t min_segment_len) noexcept { return min_segment_len + 1; }

constexpr std::uint64_t OrOptMoveCountPrefix(const std::uint64_t k) noexcept { return k * (k + 1) * (k + 2) / 3; }

inline std::size_t DrawOrOptSegmentLength(raden::util::RandomEngine& rng, const std::size_t movable,
                                          const std::size_t min_len, const std::size_t max_len) {
    const std::uint64_t top = OrOptMoveCountPrefix(movable - min_len);
    const std::uint64_t total = top - OrOptMoveCountPrefix(movable - max_len - 1);
    const std::uint64_t threshold = top - rng.DrawInt<std::uint64_t>(0, total - 1);
    std::size_t lo = min_len;
    std::size_t hi = max_len;
    while (lo < hi) {
        const std::size_t mid = lo + (hi - lo) / 2;
        if (OrOptMoveCountPrefix(movable - mid - 1) < threshold) {
            hi = mid;
        } else {
            lo = mid + 1;
        }
    }
    return lo;
}

template <class T>
bool CanReorder(const OrderedMoveContext<T>& ctx, const std::size_t min_movable) noexcept {
    return ctx.size_bound - ctx.fixed_prefix_len >= min_movable && !ctx.order_unique;
}

template <class Accept, OrderedContainer Container, class Source, class Pred, class InputRefs>
bool DriveOrderedRelocate(VarAccessor& var_accessor, raden::util::RandomEngine& rng, const InputRefs& input_refs,
                          const VarWriteRef<Container>& order_ref,
                          const WorkRef<OrderRepairScratch<typename Container::value_type>>& scratch_ref,
                          const OrderedMoveContext<typename Container::value_type>& ctx, const Source& source,
                          const Pred& pred, const char* label) {
    AuditFeasibleOnDrive(var_accessor.GetValue(order_ref), ctx, label);
    const Container& current = var_accessor.GetValue(order_ref);
    if (!HasMovableAtLeast(current, ctx, kOrderedPairMinMovable)) return false;

    std::size_t from0 = 0;
    std::size_t to0 = 0;
    bool found = false;
    constexpr std::size_t kAttempts = AttemptsFor<Accept>(!kSourceAlwaysDraws<Source>);
    for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
        std::size_t pos_a = 0;
        std::size_t pos_b = 0;
        if (!source.Draw(rng, current, ctx, input_refs, var_accessor, pos_a, pos_b)) continue;
        if constexpr (!IsAcceptAllV<Accept>) {
            if (!pred(var_accessor, rng, DropFront<Source::kPeekCount>(input_refs), current, pos_a, pos_b)) continue;
        }
        from0 = pos_a;
        to0 = pos_b;
        found = true;
        break;
    }
    if (!found) return false;

    Container& order = var_accessor.MutateValue(order_ref);
    order.Move(from0, to0);
    return RepairOrderRelations(var_accessor, order_ref, *ctx.relations, scratch_ref);
}

template <OrderedContainer Container, OrderedPairSource Source, class Accept>
void RegisterOrderedRelocateMove(Model& model, const Var<Container> var,
                                 const OrderedMoveContext<typename Container::value_type>& ctx,
                                 const std::string_view label_prefix, const double weight, Source source,
                                 Accept accept) {
    source.Validate(ctx);
    if (!detail::ShouldRegisterMove(weight) || !CanReorder(ctx, kOrderedPairMinMovable)) return;

    const std::string label = std::string(label_prefix) + std::string(Source::kLabelInfix) + "relocate_move";
    // 引数の評価順は不定なので、source をムーブする前に覗き見入力を作る
    const auto peek = ConcatPeek(source.MakePeek(model, var), accept.peek);
    model.AddMove(detail::LibraryLabel(label), weight, Track(), peek, Out(var), Work(ctx.scratch),

                  [ctx, source = std::move(source), pred = std::move(accept.pred), label](
                      VarAccessor& var_accessor, raden::util::RandomEngine& rng, const auto& input_var_refs,
                      const auto& output_var_refs, const auto& work_refs) -> bool {
                      const auto& [order_ref] = output_var_refs;
                      return DriveOrderedRelocate<Accept>(var_accessor, rng, input_var_refs, order_ref,
                                                          std::get<0>(work_refs), ctx, source, pred, label.c_str());
                  });
}

template <class Accept, OrderedContainer Container, class Source, class Pred, class InputRefs>
bool DriveOrderedSwap(VarAccessor& var_accessor, raden::util::RandomEngine& rng, const InputRefs& input_refs,
                      const VarWriteRef<Container>& order_ref,
                      const WorkRef<OrderRepairScratch<typename Container::value_type>>& scratch_ref,
                      const OrderedMoveContext<typename Container::value_type>& ctx, const Source& source,
                      const Pred& pred, const char* label) {
    using T = typename Container::value_type;
    AuditFeasibleOnDrive(var_accessor.GetValue(order_ref), ctx, label);
    const Container& current = var_accessor.GetValue(order_ref);
    if (!HasMovableAtLeast(current, ctx, kOrderedPairMinMovable)) return false;

    std::size_t pos1 = 0;
    std::size_t pos2 = 0;
    bool found = false;
    const std::size_t attempts = AttemptsFor<Accept>(!kSourceAlwaysDraws<Source> || ctx.relations->is_dependency);
    for (std::size_t attempt = 0; attempt < attempts; ++attempt) {
        std::size_t p1 = 0;
        std::size_t p2 = 0;
        if (!source.Draw(rng, current, ctx, input_refs, var_accessor, p1, p2)) continue;
        const T e1 = current[p1];
        const T e2 = current[p2];
        if (ctx.relations->Reaches(e1, e2) || ctx.relations->Reaches(e2, e1)) {
            continue;
        }
        if constexpr (!IsAcceptAllV<Accept>) {
            if (!pred(var_accessor, rng, DropFront<Source::kPeekCount>(input_refs), current, p1, p2)) continue;
        }
        pos1 = p1;
        pos2 = p2;
        found = true;
        break;
    }
    if (!found) return false;

    Container& order = var_accessor.MutateValue(order_ref);
    order.Swap(pos1, pos2);
    return RepairOrderRelations(var_accessor, order_ref, *ctx.relations, scratch_ref);
}

template <OrderedContainer Container, OrderedPairSource Source, class Accept>
void RegisterOrderedSwapMove(Model& model, const Var<Container> var,
                             const OrderedMoveContext<typename Container::value_type>& ctx,
                             const std::string_view label_prefix, const double weight, Source source, Accept accept) {
    source.Validate(ctx);
    if (!detail::ShouldRegisterMove(weight) || !CanReorder(ctx, kOrderedPairMinMovable)) return;

    const std::string label = std::string(label_prefix) + std::string(Source::kLabelInfix) + "swap_move";
    // 引数の評価順は不定なので、source をムーブする前に覗き見入力を作る
    const auto peek = ConcatPeek(source.MakePeek(model, var), accept.peek);
    model.AddMove(detail::LibraryLabel(label), weight, Track(), peek, Out(var), Work(ctx.scratch),

                  [ctx, source = std::move(source), pred = std::move(accept.pred), label](
                      VarAccessor& var_accessor, raden::util::RandomEngine& rng, const auto& input_var_refs,
                      const auto& output_var_refs, const auto& work_refs) -> bool {
                      const auto& [order_ref] = output_var_refs;
                      return DriveOrderedSwap<Accept>(var_accessor, rng, input_var_refs, order_ref,
                                                      std::get<0>(work_refs), ctx, source, pred, label.c_str());
                  });
}

template <class Accept, OrderedContainer Container, class Source, class Pred, class InputRefs>
bool DriveOrderedTwoOpt(VarAccessor& var_accessor, raden::util::RandomEngine& rng, const InputRefs& input_refs,
                        const VarWriteRef<Container>& order_ref,
                        const WorkRef<OrderRepairScratch<typename Container::value_type>>& scratch_ref,
                        const OrderedMoveContext<typename Container::value_type>& ctx, const Source& source,
                        const Pred& pred, const char* label) {
    AuditFeasibleOnDrive(var_accessor.GetValue(order_ref), ctx, label);
    const Container& current = var_accessor.GetValue(order_ref);
    if (!HasMovableAtLeast(current, ctx, TwoOptMinMovable(source))) return false;

    std::size_t start = 0;
    std::size_t end = 0;
    bool found = false;
    constexpr bool kRejectsAdjacent = !OrderedIntervalSource<Source> && !kIsUniformPairSource<Source>;
    constexpr std::size_t kAttempts = AttemptsFor<Accept>(!kSourceAlwaysDraws<Source> || kRejectsAdjacent);
    for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
        std::size_t s = 0;
        std::size_t e = 0;
        if constexpr (OrderedIntervalSource<Source>) {
            if (!source.DrawInterval(rng, current, ctx, input_refs, var_accessor, s, e)) continue;
        } else {
            std::size_t pos_a = 0;
            std::size_t pos_b = 0;
            if (!source.Draw(rng, current, ctx, input_refs, var_accessor, pos_a, pos_b)) continue;
            const std::size_t lo = std::min(pos_a, pos_b);
            const std::size_t hi = std::max(pos_a, pos_b);
            if constexpr (kIsUniformPairSource<Source>) {
                s = lo;
                e = hi;
            } else {
                if (hi - lo < 2) continue;
                s = lo + 1;
                e = hi;
            }
        }
        if constexpr (!IsAcceptAllV<Accept>) {
            if (!pred(var_accessor, rng, DropFront<Source::kPeekCount>(input_refs), current, s, e)) continue;
        }
        start = s;
        end = e;
        found = true;
        break;
    }
    if (!found) return false;

    Container& order = var_accessor.MutateValue(order_ref);
    order.Reverse(start, end);
    return RepairOrderRelations(var_accessor, order_ref, *ctx.relations, scratch_ref);
}

template <OrderedContainer Container, OrderedCandidateSource Source, class Accept>
void RegisterOrderedTwoOptMove(Model& model, const Var<Container> var,
                               const OrderedMoveContext<typename Container::value_type>& ctx,
                               const std::string_view label_prefix, const double weight, Source source, Accept accept) {
    source.Validate(ctx);
    if (!detail::ShouldRegisterMove(weight) || !CanReorder(ctx, TwoOptMinMovable(source))) return;

    const std::string label = std::string(label_prefix) + std::string(Source::kLabelInfix) + "two_opt_move";
    // 引数の評価順は不定なので、source をムーブする前に覗き見入力を作る
    const auto peek = ConcatPeek(source.MakePeek(model, var), accept.peek);
    model.AddMove(detail::LibraryLabel(label), weight, Track(), peek, Out(var), Work(ctx.scratch),

                  [ctx, source = std::move(source), pred = std::move(accept.pred), label](
                      VarAccessor& var_accessor, raden::util::RandomEngine& rng, const auto& input_var_refs,
                      const auto& output_var_refs, const auto& work_refs) -> bool {
                      const auto& [order_ref] = output_var_refs;
                      return DriveOrderedTwoOpt<Accept>(var_accessor, rng, input_var_refs, order_ref,
                                                        std::get<0>(work_refs), ctx, source, pred, label.c_str());
                  });
}

template <class Accept, OrderedContainer Container, class Source, class Pred, class InputRefs>
bool DriveOrderedOrOpt(VarAccessor& var_accessor, raden::util::RandomEngine& rng,
                       [[maybe_unused]] const InputRefs& input_refs, const VarWriteRef<Container>& order_ref,
                       const WorkRef<OrderRepairScratch<typename Container::value_type>>& scratch_ref,
                       const OrderedMoveContext<typename Container::value_type>& ctx,
                       [[maybe_unused]] const Source& source, const std::size_t min_segment_len,
                       const std::size_t max_segment_len, const Pred& pred, const char* label) {
    AuditFeasibleOnDrive(var_accessor.GetValue(order_ref), ctx, label);
    const Container& current = var_accessor.GetValue(order_ref);
    if (!HasMovableAtLeast(current, ctx, OrOptMinMovable(min_segment_len))) return false;
    const std::size_t movable = current.size() - ctx.fixed_prefix_len;
    const std::size_t max_len = std::min(max_segment_len, movable - 1);

    std::size_t len = 0;
    std::size_t src = 0;
    std::size_t dst = 0;
    bool found = false;
    constexpr std::size_t kAttempts = AttemptsFor<Accept>(!kIsUniformPairSource<Source>);
    for (std::size_t attempt = 0; attempt < kAttempts; ++attempt) {
        std::size_t l = 0;
        std::size_t pos_a = 0;
        std::size_t pos_b = 0;
        if constexpr (kIsUniformPairSource<Source>) {
            l = DrawOrOptSegmentLength(rng, movable, min_segment_len, max_len);
            pos_a = rng.DrawInt<std::size_t>(ctx.fixed_prefix_len, current.size() - l);
            pos_b = ctx.fixed_prefix_len + rng.DrawInt<std::size_t>(0, movable - l - 1);
            if (pos_b >= pos_a) pos_b += l;
        } else {
            l = rng.DrawInt<std::size_t>(min_segment_len, max_len);
            if (!source.Draw(rng, current, ctx, input_refs, var_accessor, pos_a, pos_b)) continue;
            if (pos_a + l > current.size()) continue;
            if (pos_b >= pos_a && pos_b < pos_a + l) continue;
        }
        const std::size_t d = (pos_b > pos_a) ? pos_b - l + 1 : pos_b;
        if constexpr (!IsAcceptAllV<Accept>) {
            if (!pred(var_accessor, rng, DropFront<Source::kPeekCount>(input_refs), current, pos_a, l, d)) continue;
        }
        len = l;
        src = pos_a;
        dst = d;
        found = true;
        break;
    }
    if (!found) return false;

    Container& order = var_accessor.MutateValue(order_ref);
    order.MoveRange(src, len, dst);
    return RepairOrderRelations(var_accessor, order_ref, *ctx.relations, scratch_ref);
}

template <OrderedContainer Container, OrderedPairSource Source, class Accept>
void RegisterOrderedOrOptMove(Model& model, const Var<Container> var,
                              const OrderedMoveContext<typename Container::value_type>& ctx,
                              const std::string_view label_prefix, const double weight, Source source,
                              const std::size_t min_segment_len, const std::size_t max_segment_len, Accept accept) {
    source.Validate(ctx);
    if (!detail::ShouldRegisterMove(weight) || !CanReorder(ctx, OrOptMinMovable(min_segment_len))) return;

    const std::string label = std::string(label_prefix) + std::string(Source::kLabelInfix) + "or_opt_move";
    // 引数の評価順は不定なので、source をムーブする前に覗き見入力を作る
    const auto peek = ConcatPeek(source.MakePeek(model, var), accept.peek);
    model.AddMove(detail::LibraryLabel(label), weight, Track(), peek, Out(var), Work(ctx.scratch),

                  [ctx, source = std::move(source), min_segment_len, max_segment_len, pred = std::move(accept.pred),
                   label](VarAccessor& var_accessor, raden::util::RandomEngine& rng, const auto& input_var_refs,
                          const auto& output_var_refs, const auto& work_refs) -> bool {
                      const auto& [order_ref] = output_var_refs;
                      return DriveOrderedOrOpt<Accept>(var_accessor, rng, input_var_refs, order_ref,
                                                       std::get<0>(work_refs), ctx, source, min_segment_len,
                                                       max_segment_len, pred, label.c_str());
                  });
}

template <OrderedContainer Container>
inline constexpr std::string_view kOrderedLabelPrefix =
    PermutationContainer<Container>   ? "permutation_ordered_"
    : PartitionArrayMember<Container> ? "partition_sequence_ordered_"
                                      : "sequence_ordered_";

template <class Source, class Accept>
struct MoveRegistrar<OrderedRelocateMoveSpec<Source, Accept>> {
    template <OrderedContainer Container>
    static void Register(Model& model, const Var<Container> var,
                         const OrderedMoveContext<typename Container::value_type>& ctx,
                         const OrderedRelocateMoveSpec<Source, Accept>& move) {
        RegisterOrderedRelocateMove(model, var, ctx, kOrderedLabelPrefix<Container>, move.weight, move.source,
                                    move.accept);
    }
};

template <class Source, class Accept>
struct MoveRegistrar<OrderedSwapMoveSpec<Source, Accept>> {
    template <OrderedContainer Container>
    static void Register(Model& model, const Var<Container> var,
                         const OrderedMoveContext<typename Container::value_type>& ctx,
                         const OrderedSwapMoveSpec<Source, Accept>& move) {
        RegisterOrderedSwapMove(model, var, ctx, kOrderedLabelPrefix<Container>, move.weight, move.source, move.accept);
    }
};

template <class Source, class Accept>
struct MoveRegistrar<OrderedTwoOptMoveSpec<Source, Accept>> {
    template <OrderedContainer Container>
    static void Register(Model& model, const Var<Container> var,
                         const OrderedMoveContext<typename Container::value_type>& ctx,
                         const OrderedTwoOptMoveSpec<Source, Accept>& move) {
        RegisterOrderedTwoOptMove(model, var, ctx, kOrderedLabelPrefix<Container>, move.weight, move.source,
                                  move.accept);
    }
};

template <class Source, class Accept>
struct MoveRegistrar<OrderedOrOptMoveSpec<Source, Accept>> {
    template <OrderedContainer Container>
    static void Register(Model& model, const Var<Container> var,
                         const OrderedMoveContext<typename Container::value_type>& ctx,
                         const OrderedOrOptMoveSpec<Source, Accept>& move) {
        RegisterOrderedOrOptMove(model, var, ctx, kOrderedLabelPrefix<Container>, move.weight, move.source,
                                 move.min_segment_len, move.max_segment_len, move.accept);
    }
};

template <class M>
struct OrderedMoveTraits;

template <class Source, class Accept>
struct OrderedMoveTraits<OrderedRelocateMoveSpec<Source, Accept>> {
    static constexpr std::string_view kOpName = "relocate_move";

    static std::size_t MinMovable(const OrderedRelocateMoveSpec<Source, Accept>&) noexcept {
        return kOrderedPairMinMovable;
    }

    template <OrderedContainer Container, class InputRefs>
    static bool Drive(const OrderedRelocateMoveSpec<Source, Accept>& move, VarAccessor& var_accessor,
                      raden::util::RandomEngine& rng, const InputRefs& input_refs,
                      const VarWriteRef<Container>& order_ref,
                      const WorkRef<OrderRepairScratch<typename Container::value_type>>& scratch_ref,
                      const OrderedMoveContext<typename Container::value_type>& ctx, const char* label) {
        return DriveOrderedRelocate<Accept>(var_accessor, rng, input_refs, order_ref, scratch_ref, ctx, move.source,
                                            move.accept.pred, label);
    }
};

template <class Source, class Accept>
struct OrderedMoveTraits<OrderedSwapMoveSpec<Source, Accept>> {
    static constexpr std::string_view kOpName = "swap_move";

    static std::size_t MinMovable(const OrderedSwapMoveSpec<Source, Accept>&) noexcept {
        return kOrderedPairMinMovable;
    }

    template <OrderedContainer Container, class InputRefs>
    static bool Drive(const OrderedSwapMoveSpec<Source, Accept>& move, VarAccessor& var_accessor,
                      raden::util::RandomEngine& rng, const InputRefs& input_refs,
                      const VarWriteRef<Container>& order_ref,
                      const WorkRef<OrderRepairScratch<typename Container::value_type>>& scratch_ref,
                      const OrderedMoveContext<typename Container::value_type>& ctx, const char* label) {
        return DriveOrderedSwap<Accept>(var_accessor, rng, input_refs, order_ref, scratch_ref, ctx, move.source,
                                        move.accept.pred, label);
    }
};

template <class Source, class Accept>
struct OrderedMoveTraits<OrderedTwoOptMoveSpec<Source, Accept>> {
    static constexpr std::string_view kOpName = "two_opt_move";

    static std::size_t MinMovable(const OrderedTwoOptMoveSpec<Source, Accept>& move) noexcept {
        return TwoOptMinMovable(move.source);
    }

    template <OrderedContainer Container, class InputRefs>
    static bool Drive(const OrderedTwoOptMoveSpec<Source, Accept>& move, VarAccessor& var_accessor,
                      raden::util::RandomEngine& rng, const InputRefs& input_refs,
                      const VarWriteRef<Container>& order_ref,
                      const WorkRef<OrderRepairScratch<typename Container::value_type>>& scratch_ref,
                      const OrderedMoveContext<typename Container::value_type>& ctx, const char* label) {
        return DriveOrderedTwoOpt<Accept>(var_accessor, rng, input_refs, order_ref, scratch_ref, ctx, move.source,
                                          move.accept.pred, label);
    }
};

template <class Source, class Accept>
struct OrderedMoveTraits<OrderedOrOptMoveSpec<Source, Accept>> {
    static constexpr std::string_view kOpName = "or_opt_move";

    static std::size_t MinMovable(const OrderedOrOptMoveSpec<Source, Accept>& move) noexcept {
        return OrOptMinMovable(move.min_segment_len);
    }

    template <OrderedContainer Container, class InputRefs>
    static bool Drive(const OrderedOrOptMoveSpec<Source, Accept>& move, VarAccessor& var_accessor,
                      raden::util::RandomEngine& rng, const InputRefs& input_refs,
                      const VarWriteRef<Container>& order_ref,
                      const WorkRef<OrderRepairScratch<typename Container::value_type>>& scratch_ref,
                      const OrderedMoveContext<typename Container::value_type>& ctx, const char* label) {
        return DriveOrderedOrOpt<Accept>(var_accessor, rng, input_refs, order_ref, scratch_ref, ctx, move.source,
                                         move.min_segment_len, move.max_segment_len, move.accept.pred, label);
    }
};

template <OrderedContainer Container, class M>
void ApplyOrderedMove(Model& model, const Var<Container> var,
                      const OrderedMoveContext<typename Container::value_type>& ctx, const M& move) {
    static_assert(kIsMoveOf<M, OrderedMoveKind>, "順序コンテナの操作記述子のみ指定できます。");
    MoveRegistrar<M>::Register(model, var, ctx, move);
}

template <OrderedContainer Container, class... M>
void ApplyOrderedMoves(Model& model, const Var<Container> var,
                       const OrderedMoveContext<typename Container::value_type>& ctx, const MoveSpec<M...>& moves) {
    std::apply([&](const M&... move) { (ApplyOrderedMove(model, var, ctx, move), ...); }, moves.tuple_);
}

struct AnyElemMayEnter {
    template <class T>
    bool operator()(const T) const noexcept {
        return true;
    }
};

template <class T, class MayEnter>
void ThrowIfMovableToFixedPrecedence(const std::vector<T>& elems, const std::vector<std::pair<T, T>>& edges,
                                     const std::size_t size, const std::size_t fixed_prefix_len,
                                     const MayEnter& may_enter) {
    if (fixed_prefix_len == 0) return;

    raden::util::IdVector<T, bool> is_fixed(size, false);
    for (std::size_t i = 0; i < fixed_prefix_len; ++i) is_fixed[elems[i]] = true;
    raden::util::IdVector<T, std::vector<T>> preds(size);
    for (const auto& [before, after] : edges) preds[after].push_back(before);

    raden::util::IdVector<T, bool> visited(size, false);
    std::vector<std::pair<T, T>> stack;
    for (std::size_t i = 0; i < fixed_prefix_len; ++i) {
        visited[elems[i]] = true;
        stack.emplace_back(elems[i], elems[i]);
    }
    while (!stack.empty()) {
        const auto [node, fixed] = stack.back();
        stack.pop_back();
        for (const T before : preds[node]) {
            if (visited[before]) continue;
            visited[before] = true;
            if (!is_fixed[before] && may_enter(before)) [[unlikely]] {
                throw raden::util::Exception(
                    "可動要素から固定接頭辞の要素への前後関係は指定できません (固定要素を後ろへ動かせない"
                    "ため充足できません)。before=" +
                    before.ToString() + " after=" + fixed.ToString());
            }
            stack.emplace_back(before, is_fixed[before] ? before : fixed);
        }
    }
}

template <class T>
void ThrowIfFixedPrefixViolatesPrecedence(const std::vector<T>& elems, const std::vector<std::pair<T, T>>& edges,
                                          const std::size_t size, const std::size_t fixed_prefix_len) {
    if (fixed_prefix_len < 2) return;

    raden::util::IdVector<T, std::size_t> position(size, static_cast<std::size_t>(-1));
    for (std::size_t i = 0; i < elems.size(); ++i) position[elems[i]] = i;
    for (const auto& [before, after] : edges) {
        if (position[before] >= fixed_prefix_len || position[after] >= fixed_prefix_len) continue;
        if (!(position[before] <= position[after])) [[unlikely]] {
            throw raden::util::Exception(
                "固定接頭辞の並びが前後関係を満たしていません (固定接頭辞は並べ替えられません)。before=" +
                before.ToString() + " (位置 " + std::to_string(position[before]) + ") after=" + after.ToString() +
                " (位置 " + std::to_string(position[after]) + ")");
        }
    }
}

template <OrderedContainer Container, class MayEnter = AnyElemMayEnter>
OrderedMoveContext<typename Container::value_type> BuildOrderedMoveContext(
    Model& model, const Var<Container> var, const OrderRelations<typename Container::value_type>& relations,
    const std::size_t fixed_prefix_len, const bool movable, const MayEnter& may_enter = MayEnter{}) {
    using T = typename Container::value_type;
    const std::shared_ptr<const OrderRelationsState<T>>& state = OrderRelationsAccess::Share(relations);
    ThrowIfRelationsFromAnotherModel(*state, model.GetModelId());

    const Container& value = detail::MoveOutputAccess::InitialValue(model, var);
    if constexpr (!kHasElemBound<Container>) {
        if (value.GetMaxElemCount() != state->size) [[unlikely]] {
            throw raden::util::Exception(
                "変数のキー空間のサイズが並びの関係のキー空間のサイズと一致しません。変数=" +
                std::to_string(value.GetMaxElemCount()) + " 関係=" + std::to_string(state->size));
        }
    }
    if (!(fixed_prefix_len <= value.size())) [[unlikely]] {
        throw raden::util::Exception(
            "固定接頭辞長が並びの長さを超えています。fixed_prefix_len=" + std::to_string(fixed_prefix_len) +
            " 並びの長さ=" + std::to_string(value.size()));
    }

    OrderedMoveContext<T> ctx;
    ctx.relations = state;
    ctx.fixed_prefix_len = fixed_prefix_len;

    if (state->is_dependency) {
        const std::vector<T> elems(value.begin(), value.end());

        ThrowIfMovableToFixedPrecedence(elems, state->edges, state->size, fixed_prefix_len, may_enter);

        ThrowIfFixedPrefixViolatesPrecedence(elems, state->edges, state->size, fixed_prefix_len);

        const TopologicalOrder<T> feasible = BuildTopologicalOrder(elems, state->edges, state->size, fixed_prefix_len);
        if (feasible.order != elems) {
            ThrowIfInitialValueViolatesRules(movable, model.GetName(var), "初期値の並びが前後関係を満たしません。");
        }

        ctx.order_unique = feasible.unique;
    }

    ctx.size_bound = value.size();
    ctx.fixed_prefix = std::make_shared<const std::vector<T>>(value.begin(), value.IteratorAt(fixed_prefix_len));
    return ctx;
}

template <raden::util::StrongIdType T>
OrderRelations<T> RelationsOrEmpty(Model& model, const std::optional<OrderRelations<T>>& relations) {
    return relations.has_value() ? *relations : OrderRelations<T>(model.GetKeySpace<T>());
}

template <OrderedContainer Container, MoveSpecType MovesT>
void AddOrderedMoves(Model& model, const Var<Container> var,
                     const OrderRelations<typename Container::value_type>& relations,
                     const std::size_t fixed_prefix_len, const MovesT& moves) {
    OrderedMoveContext<typename Container::value_type> ctx =
        BuildOrderedMoveContext(model, var, relations, fixed_prefix_len, true);
    ctx.scratch = model.AddWork<OrderRepairScratch<typename Container::value_type>>(
        detail::OrderRepairScratchAccess::Wrap(detail::BuildInitScratch(*ctx.relations)));
    ApplyOrderedMoves(model, var, ctx, moves);
}

}  // namespace detail

/**
 * @brief 並びの関係から、RepairOrderRelations に渡す修復スクラッチを確保する。
 * @note AddMove で直接書く独自操作の登録時に `Work(AddOrderRepairScratch(model, relations))` で宣言する。
 *   同じ関係を参照する複数の独自操作で共有してよい。
 * @return 前後関係が無い関係でも有効なハンドルを返す。
 * @throws raden::util::Exception relations が model 以外のモデルのキー空間から構築されている場合。
 * @complexity O(N) (N はキー空間のサイズ)。
 */
template <class T>
WorkHandle<OrderRepairScratch<T>> AddOrderRepairScratch(Model& model, const OrderRelations<T>& relations) {
    const detail::OrderRelationsState<T>& state = *detail::OrderRelationsAccess::Share(relations);
    detail::ThrowIfRelationsFromAnotherModel(state, model.GetModelId());
    return model.AddWork<OrderRepairScratch<T>>(
        detail::OrderRepairScratchAccess::Wrap(detail::BuildInitScratch(state)));
}

/**
 * @brief 変数への書き込み後、並びの関係に違反した要素を修復する。
 * @note AddMove で直接書く独自操作から、本トランザクションでの全生操作を書き終えた後に 1 回呼ぶ。
 *   戻り値はそのまま操作ノードの戻り値にしてよい。前後関係が無い関係では何もせず true を返す。
 * @param relations 対象の変数へ AddPermutationMoves / AddSequenceMoves の契約で渡したものと同じ関係。
 * @param scratch_ref relations から AddOrderRepairScratch で確保したスクラッチ。
 * @return 修復後の並びが操作前と完全一致に戻ったなら false、それ以外は true。
 * @pre 本トランザクションで対象の並びへ加えた生操作がすべて操作列に残っていること。
 * @throws raden::util::Exception 前後関係がある relations で、操作列が要素を加える操作 (Insert 系) を含む場合。
 * @throws raden::util::Exception 並びのキー空間のサイズ、またはスクラッチの寸法が relations と一致しない場合
 *   (Debug のみ)。
 * @complexity 種別ごとの修復に O(生操作数 × 修復対象の依存要素数 × Move)。生操作が 2 件以上、Reverse を含む、
 *   または Sequence で Erase 系を含む場合は、影響窓の不動点走査 (最悪 O(w² × 前方依存数の平均)) が加わる。
 *   修復が入ったか生操作が 2 件以上なら、恒等復帰の判定 O(w + 操作列の各操作の区間長の和) が加わる (w は
 *   修復の Move を含む操作列の影響窓の長さ)。前後関係が無い関係では O(1)。
 *   想定規模は並びの長さ n = 1〜10⁴ (典型 10²〜10³)、塊の列の記憶域では n = 10³〜10⁶ (典型 10⁴)、生操作数 1〜n
 * (典型は数件)、 修復対象の依存要素数 0〜n (典型は数件)、w = 1〜n (典型 数件)、前方依存数の平均は典型で数件。
 */
template <OrderedContainer Container, class T>
    requires std::same_as<typename Container::value_type, T>
bool RepairOrderRelations(VarAccessor& var_accessor, const VarWriteRef<Container>& order_ref,
                          const OrderRelations<T>& relations, const WorkRef<OrderRepairScratch<T>>& scratch_ref) {
    const detail::OrderRelationsState<T>& state = *detail::OrderRelationsAccess::Share(relations);
    if constexpr (raden::kIsDebug) {
        const detail::OrderedRepairScratch<T>& sc =
            detail::OrderRepairScratchAccess::Get(var_accessor.GetValue(scratch_ref));
        if (var_accessor.GetValue(order_ref).GetMaxElemCount() != state.size ||
            sc.mark.Size() != (state.is_dependency ? state.size : 0)) [[unlikely]] {
            throw raden::util::Exception(
                "修復に渡した並びまたはスクラッチが並びの関係と一致しません (別の関係から確保したスクラッチが"
                "疑われます)。");
        }
    }
    return detail::RepairOrderRelations(var_accessor, order_ref, state, scratch_ref);
}

}  // namespace raden::cbls

#endif  // RADEN_CBLS_ORDERED_MOVE_H
