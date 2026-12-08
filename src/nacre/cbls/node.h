#ifndef NACRE_CBLS_NODE_H
#define NACRE_CBLS_NODE_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <ostream>
#include <string>
#include <string_view>
#include <vector>

#include "nacre/cbls/var_impl.h"
#include "nacre/util/exception.h"
#include "nacre/util/strong_id.h"

namespace nacre::cbls {

class ModelState;

struct NodeTag {};

using NodeId = nacre::util::StrongId<NodeTag>;

/** @brief 宣言順は実行の優先度を表さない。 */
enum class NodeType { Move, Repair, Choice, Constr, Invariant };

inline constexpr std::size_t kNodeTypeCount = 5;
static_assert(static_cast<std::size_t>(NodeType::Invariant) + 1 == kNodeTypeCount);

/** @brief 小文字識別子 ("move" / "repair" / "choice" / "constr" / "invariant") を返す。 */
inline constexpr std::string_view ToLowerString(NodeType type) noexcept {
    switch (type) {
        case NodeType::Move:
            return "move";
        case NodeType::Repair:
            return "repair";
        case NodeType::Choice:
            return "choice";
        case NodeType::Constr:
            return "constr";
        case NodeType::Invariant:
            return "invariant";
    }
    return "unknown";
}

inline std::ostream& operator<<(std::ostream& os, NodeType type) {
    switch (type) {
        case NodeType::Move:
            return os << "Move";
        case NodeType::Repair:
            return os << "Repair";
        case NodeType::Choice:
            return os << "Choice";
        case NodeType::Constr:
            return os << "Constr";
        case NodeType::Invariant:
            return os << "Invariant";
    }
    // MSVC C4715: switch が全 case で返しても、関数の末尾に return が要る
    return os << "Unknown";
}

namespace detail {

inline constexpr bool IsFollowerType(NodeType type) noexcept {
    return type == NodeType::Repair || type == NodeType::Choice;
}

inline constexpr bool IsProducerConflict(NodeType existing, NodeType incoming) noexcept {
    if (existing == NodeType::Move && incoming == NodeType::Move) return false;
    if (existing == NodeType::Move && IsFollowerType(incoming)) return false;
    if (IsFollowerType(existing) && incoming == NodeType::Move) return false;
    return true;
}

inline constexpr int TopoTieBreakRank(NodeType type) noexcept {
    switch (type) {
        case NodeType::Move:
            return 0;
        case NodeType::Constr:
            return 1;
        case NodeType::Repair:
            return 2;
        case NodeType::Choice:
            return 3;
        case NodeType::Invariant:
            return 4;
    }
    return 5;
}

}  // namespace detail

/**
 * @brief 選択 (Choice) ノードの 1 候補試行の結果。
 *
 * @note AppliedAndExhausted は「この候補を書き、かつ選べる候補はもう無い」という申告であり、choice point を
 *       閉じる。代替候補が残っているのに申告すると、その候補群は二度と試されない。伝播は成功し続けるため誤りは
 *       受理率の低下としてしか現れない。判断がつかない場合は Applied を返すこと (choice point が開いたままになる
 *       だけで、正しさは変わらない)。
 */
enum class ChoiceAttemptResult { Applied, AppliedAndExhausted, Rejected, Exhausted };

/** @brief 候補試行の結果が出力変数への書き込みを伴うかを返す。 */
inline constexpr bool IsCandidateApplied(ChoiceAttemptResult result) noexcept {
    switch (result) {
        case ChoiceAttemptResult::Applied:
        case ChoiceAttemptResult::AppliedAndExhausted:
            return true;
        case ChoiceAttemptResult::Rejected:
        case ChoiceAttemptResult::Exhausted:
            return false;
    }
    return false;
}

/**
 * @brief 選択ノードの 1 候補試行の型消去実行体。
 *
 * 第 2 引数 attempt_no は choice point を開くごとに 0 から単調に増える。関数は attempt_no 番目の候補を選び、
 * 出力変数へ適用する。
 */
using ChoiceAttemptFn = std::function<ChoiceAttemptResult(ModelState&, std::size_t)>;

/** @brief ノードの入力の購読を誰が張るか。 */
enum class InputWiring : std::uint8_t { Static, Descriptor };

/**
 * @brief 入出力変数と処理関数を保持するノード。
 * @invariant 入力変数 ID 群・出力変数 ID 群はいずれも未定義 ID を含まない (構築時に保証され、以降変更されない)。
 */
class Node {
   public:
    /**
     * @brief 入力の購読は実行機構が静的入力の全変数へ張る (InputWiring::Static)。
     * @throws nacre::util::Exception 入力または出力の変数 ID 群に未定義 ID が含まれる場合。
     */
    explicit Node(NodeType type, const std::vector<VarId>& input_var_ids, const std::vector<VarId>& output_var_ids,
                  std::function<bool(ModelState&)>&& func)
        : Node(type, input_var_ids, InputWiring::Static, output_var_ids, std::move(func)) {}

    /**
     * @brief ノードを構築する。
     * @param input_var_ids 静的入力。動的に購読する変数はこの中に限る。
     * @throws nacre::util::Exception 入力または出力の変数 ID 群に未定義 ID が含まれる場合。
     */
    explicit Node(NodeType type, const std::vector<VarId>& input_var_ids, const InputWiring input_wiring,
                  const std::vector<VarId>& output_var_ids, std::function<bool(ModelState&)>&& func)
        : func_(std::move(func)),
          type_(type),
          input_wiring_(input_wiring),
          input_var_ids_(input_var_ids),
          output_var_ids_(output_var_ids) {
        for (const VarId var_id : input_var_ids_) {
            if (var_id.IsUndefined()) [[unlikely]] {
                throw nacre::util::Exception("ノードの入力変数ID群に未定義IDが含まれています。");
            }
        }
        for (const VarId var_id : output_var_ids_) {
            if (var_id.IsUndefined()) [[unlikely]] {
                throw nacre::util::Exception("ノードの出力変数ID群に未定義IDが含まれています。");
            }
        }
    }

    NodeType GetNodeType() const noexcept { return type_; }

    InputWiring GetInputWiring() const noexcept { return input_wiring_; }

    const std::vector<VarId>& GetInputVarIds() const noexcept { return input_var_ids_; }

    const std::vector<VarId>& GetOutputVarIds() const noexcept { return output_var_ids_; }

    /**
     * @brief 処理関数を実行し、その戻り値を返す。
     * @throws std::bad_function_call 保持する処理関数が空 (null) の場合。
     * @throws ... 処理関数が送出する任意の例外をそのまま伝播する。
     */
    bool Execute(ModelState& model_state) const { return func_(model_state); }

   private:
    std::function<bool(ModelState&)> func_;
    NodeType type_{};
    InputWiring input_wiring_{};
    std::vector<VarId> input_var_ids_;
    std::vector<VarId> output_var_ids_;
};

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_NODE_H
