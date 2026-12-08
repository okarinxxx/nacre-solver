#ifndef NACRE_CBLS_PROPAGATION_FRONTIER_H
#define NACRE_CBLS_PROPAGATION_FRONTIER_H

#include <cstddef>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "nacre/cbls/node.h"
#include "nacre/cbls/node_def_manager.h"
#include "nacre/cbls/node_runtime_manager.h"
#include "nacre/cbls/operation_manager.h"
#include "nacre/cbls/subscription_manager.h"
#include "nacre/cbls/tuning.h"
#include "nacre/cbls/var_impl.h"
#include "nacre/cbls/var_runtime_manager.h"
#include "nacre/definition.h"
#include "nacre/util/bit_queue.h"

namespace nacre::cbls {

class ModelState;

/**
 * @brief 伝播の未処理ノード集合と、そこへ挟んだしおり (choice point) を管理する。
 *
 * 伝播はトポロジカル順に未処理ノードを取り出して実行する。選択 (Choice) ノードは実行前に
 * しおりを挟み、下流のノード失敗を直近のしおりで受けて各層を開設時点まで巻き戻し、次の
 * 候補で再開する (バックトラック)。しおりが 1 つも無ければ失敗はそのまま呼び出し側へ返る。
 */
class PropagationFrontier {
   public:
    /** @brief 伝播の途中で記録した Move の契約の破れ 1 件。 */
    struct ContractViolation {
        NodeId node_id;
        std::string description;
    };

    PropagationFrontier(const PropagationFrontier&) = delete;
    PropagationFrontier& operator=(const PropagationFrontier&) = delete;
    PropagationFrontier(PropagationFrontier&&) = delete;
    PropagationFrontier& operator=(PropagationFrontier&&) = delete;
    ~PropagationFrontier() = default;

    /**
     * @brief 伝播 1 回ぶんの状態を初期化する。
     * @post 未処理ノード集合・全ログ・しおり・試行予算・契約の破れの記録が空になる。確保済み容量は保持する。
     */
    void Begin() {
        queue_.Clear();
        choice_points_.clear();
        queue_ops_.clear();
        trigger_ops_.clear();
        derived_op_log_.clear();
        contract_violations_.clear();
        attempt_count_ = 0;
    }

    /**
     * @brief 新たに書かれた変数のうち、正味の変化が残るものの購読者を未処理集合へ投入する。
     * @note 値が試行開始時へ戻ったスカラーと操作されなかった容器は下流を起こさない。
     * @param written_var_count_before 書き込みの直前の書かれた変数の数 (根の手なら 0)。
     * @complexity O(|増分区間の変数数| + |正味で変わった変数の購読者数|)。
     */
    void EnqueueNewChanges(std::size_t written_var_count_before) {
        const std::span<const VarId> written_var_ids = var_runtime_manager_.GetWrittenVarIds();
        for (std::size_t i = written_var_count_before; i < written_var_ids.size(); ++i) {
            const VarId var_id = written_var_ids[i];
            const SubscriptionManager::ChildNodeList& edges = subscription_manager_.GetChildNodes(var_id);
            if (edges.empty() || !var_runtime_manager_.HasTrialChange(var_id)) continue;
            EnqueueChildNodes(edges);
        }
    }

    /**
     * @brief 未処理集合からトポロジカル順で最も早いノードを取り出す。
     * @return 取り出せたら true。未処理集合が空なら false。
     * @complexity O(1 + 走査するブロック数) (未処理集合の検索位置から次のノードまでを、トポロジカル順の 4096 個を
     *   1 ブロックとして走査する。投入のある語の範囲の最大の語より後ろは探さないので、次のノードが無ければ O(1))。
     *   検索位置を巻き戻さない伝播では、取り出しの列全体で O(投入のある語の範囲のブロック数 + 取り出し数)。
     *   想定規模はノード数 n = 10²〜10⁵ (典型 10³〜10⁴)。
     */
    bool PopNode(NodeId& node_id_out) {
        std::size_t topo_no = 0;
        if (!queue_.Pop(topo_no)) return false;
        node_id_out = topo_node_id_order_[topo_no];
        if (IsOpen()) queue_ops_.emplace_back(QueueOpType::Pop, node_id_out);
        return true;
    }

    /**
     * @brief しおりを挟み、最初に適用できる候補まで進める。
     * @param attempt_fn しおりが閉じるまで生きること (本器はアドレスを保持し、Backtrack で次の候補を試すときに呼ぶ)。
     * @return true: いずれかの候補を適用した。false: 候補が尽きたか試行予算を使い切った。
     * @post 候補を適用できなかったとき、または最終候補を適用したときは、しおりを閉じている。以後の失敗は外側の
     *       しおりが受ける。
     */
    bool OpenChoicePoint(ModelState& model_state, NodeId node_id, const ChoiceAttemptFn& attempt_fn) {
        choice_points_.emplace_back(node_id, std::size_t{0}, Mark(node_id), &attempt_fn);
        UpdateCheckpointFloor();
        const CandidateOutcome outcome = TryNextCandidate(model_state);
        if (outcome != CandidateOutcome::Resumed) CloseChoicePoint();
        return outcome != CandidateOutcome::Failed;
    }

    /**
     * @brief 失敗を直近のしおりで受け、次の候補で伝播を再開する。候補が尽きたしおりは巻き戻して閉じ、外側の
     *        しおりで受け直す。
     * @return true: いずれかのしおりで再開できた。false: 全てのしおりが尽きた (伝播失敗)。
     * @complexity バックトラック 1 回あたり O(|開設以後の変更| + |巻き戻すキュー操作|)。
     */
    bool Backtrack(ModelState& model_state) {
        while (!choice_points_.empty()) {
            RollbackToTop();
            const CandidateOutcome outcome = TryNextCandidate(model_state);
            if (outcome == CandidateOutcome::Failed) {
                CloseChoicePoint();
                continue;
            }
            if (outcome == CandidateOutcome::ResumedAndClosed) CloseChoicePoint();
            return true;
        }
        return false;
    }

    /** @brief 派生操作を巻き戻し用の登録順ログへ記録する。しおりが開いていなければ何もしない。 */
    void RecordDerivedOperation(NodeId node_id) {
        if (IsOpen()) derived_op_log_.push_back(node_id);
    }

    /**
     * @brief Move の契約の破れを記録する。記録より前に挟んだしおりへ巻き戻すと、記録は捨てられる。
     * @param description 契約が返した説明 (無ければ空)。
     */
    void RecordContractViolation(NodeId node_id, std::string description) {
        contract_violations_.emplace_back(node_id, std::move(description));
    }

    /** @brief 今の伝播で記録し、巻き戻しで捨てられずに残った契約の破れを、記録の順に返す。 */
    std::span<const ContractViolation> GetContractViolations() const noexcept { return contract_violations_; }

   private:
    enum class QueueOpType { Push, Pop };

    struct QueueOperation {
        QueueOpType type;
        NodeId node_id;
    };

    struct LayerMarks {
        std::size_t written_var_count;
        std::size_t subscription_op_count;
        std::size_t derived_op_count;
        std::size_t queue_op_count;
        std::size_t trigger_op_count;
        std::size_t contract_violation_count;
        std::size_t resume_topo_no;
    };

    struct ChoicePoint {
        NodeId node_id;
        std::size_t attempt_no;
        LayerMarks marks;
        const ChoiceAttemptFn* attempt_fn;
    };

    enum class CandidateOutcome { Resumed, ResumedAndClosed, Failed };

    PropagationFrontier(const NodeDefManager& node_def_manager, VarRuntimeManager& var_runtime_manager,
                        SubscriptionManager& subscription_manager, NodeRuntimeManager& node_runtime_manager,
                        OperationManager& operation_history_manager)
        : node_def_manager_(node_def_manager),
          topo_node_id_order_(node_def_manager.GetTopoNodeIdOrder()),
          var_runtime_manager_(var_runtime_manager),
          subscription_manager_(subscription_manager),
          node_runtime_manager_(node_runtime_manager),
          operation_history_manager_(operation_history_manager) {
        queue_.Resize(node_def_manager.GetNodes().size());
    }

    friend class ModelState;

    void EnqueueChildNodes(const SubscriptionManager::ChildNodeList& edges) {
        const bool is_open = IsOpen();
        for (const NodeSlot& edge : edges) {
            const NodeId child_node_id = edge.GetNodeId();
            const InputSlot slot = edge.GetSlot();
            if (slot != kNoInputSlot) {
                node_runtime_manager_.AddTrigger(child_node_id, slot);
                if (is_open) trigger_ops_.push_back(child_node_id);
            }
            if (queue_.TryPush(node_def_manager_.GetTopoOrderNo(child_node_id))) {
                if (is_open) queue_ops_.emplace_back(QueueOpType::Push, child_node_id);
            }
        }
    }

    bool IsOpen() const noexcept { return !choice_points_.empty(); }

    LayerMarks Mark(NodeId node_id) const {
        return LayerMarks{var_runtime_manager_.GetWrittenVarIds().size(),
                          subscription_manager_.GetOperationCount(),
                          derived_op_log_.size(),
                          queue_ops_.size(),
                          trigger_ops_.size(),
                          contract_violations_.size(),
                          node_def_manager_.GetTopoOrderNo(node_id) + 1};
    }

    void RollbackToTop() {
        const auto [written_var_count, subscription_op_count, derived_op_count, queue_op_count, trigger_op_count,
                    contract_violation_count, resume_topo_no] = choice_points_.back().marks;

        var_runtime_manager_.RollbackTo(written_var_count);
        subscription_manager_.RollbackTo(subscription_op_count);
        while (derived_op_log_.size() > derived_op_count) {
            operation_history_manager_.PopDerivedOperation(derived_op_log_.back());
            derived_op_log_.pop_back();
        }
        while (trigger_ops_.size() > trigger_op_count) {
            node_runtime_manager_.PopTrigger(trigger_ops_.back());
            trigger_ops_.pop_back();
        }
        contract_violations_.erase(contract_violations_.begin() + static_cast<std::ptrdiff_t>(contract_violation_count),
                                   contract_violations_.end());
        queue_.RewindTo(resume_topo_no);
        while (queue_ops_.size() > queue_op_count) {
            const QueueOperation queue_op = queue_ops_.back();
            queue_ops_.pop_back();
            const std::size_t topo_no = node_def_manager_.GetTopoOrderNo(queue_op.node_id);
            if (queue_op.type == QueueOpType::Pop) {
                queue_.Push(topo_no);
            } else {
                queue_.Remove(topo_no);
            }
        }
        UpdateCheckpointFloor();
    }

    void CloseChoicePoint() {
        choice_points_.pop_back();
        if (choice_points_.empty()) {
            queue_ops_.clear();
            trigger_ops_.clear();
        }
        UpdateCheckpointFloor();
    }

    void UpdateCheckpointFloor() {
        if (choice_points_.empty()) {
            var_runtime_manager_.ClearCheckpointFloor();
        } else {
            var_runtime_manager_.SetCheckpointFloor(choice_points_.back().marks.written_var_count);
        }
    }

    CandidateOutcome TryNextCandidate(ModelState& model_state) {
        ChoicePoint& choice_point = choice_points_.back();
        while (attempt_count_ < detail::kChoiceAttemptBudget) {
            ++attempt_count_;
            const std::size_t written_var_count_before = var_runtime_manager_.GetWrittenVarIds().size();
            switch (node_runtime_manager_.ExecuteChoiceAttempt(model_state, choice_point.node_id,
                                                               *choice_point.attempt_fn, choice_point.attempt_no++)) {
                case ChoiceAttemptResult::Applied:
                    EnqueueNewChanges(written_var_count_before);
                    return CandidateOutcome::Resumed;
                case ChoiceAttemptResult::AppliedAndExhausted:
                    EnqueueNewChanges(written_var_count_before);
                    return CandidateOutcome::ResumedAndClosed;
                case ChoiceAttemptResult::Rejected:
                    continue;
                case ChoiceAttemptResult::Exhausted:
                    return CandidateOutcome::Failed;
            }
        }
        return CandidateOutcome::Failed;
    }

    const NodeDefManager& node_def_manager_;
    const std::vector<NodeId>& topo_node_id_order_;
    VarRuntimeManager& var_runtime_manager_;
    SubscriptionManager& subscription_manager_;
    NodeRuntimeManager& node_runtime_manager_;
    OperationManager& operation_history_manager_;
    nacre::util::BitQueue queue_;
    std::vector<ChoicePoint> choice_points_;
    std::vector<QueueOperation> queue_ops_;
    std::vector<NodeId> trigger_ops_;
    std::vector<NodeId> derived_op_log_;
    std::vector<ContractViolation> contract_violations_;
    std::size_t attempt_count_ = 0;
};

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_PROPAGATION_FRONTIER_H
