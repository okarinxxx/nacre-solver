#ifndef RADEN_CBLS_NODE_RUNTIME_MANAGER_H
#define RADEN_CBLS_NODE_RUNTIME_MANAGER_H

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <string>
#include <vector>

#include "raden/cbls/detail/compile_phase.h"
#include "raden/cbls/input_slot.h"
#include "raden/cbls/model_definition.h"
#include "raden/cbls/node.h"
#include "raden/cbls/solve_metrics.h"
#include "raden/cbls/trigger_list.h"
#include "raden/definition.h"
#include "raden/util/epoch_flag_set.h"
#include "raden/util/exception.h"
#include "raden/util/id_vector.h"

namespace raden::cbls {

enum class TrialOutcome {
    kOk,
    kRejected,
    kRedrawExhausted,
};

/**
 * @brief ノードの実行状態・統計・プロファイリングを管理する。
 * @invariant GetNodeStats() の行数は構築時の ModelDefinition のノード数と一致し、構築後に変わらない。
 * @invariant GetNodeStats() の各列は、ResetStats で 0 に戻すほかは単調に増える累積値であり、Commit / Rollback で
 *            戻らない。
 * @invariant BeginPropagation から Commit / Rollback までが 1 つのトランザクションである。
 * @note スレッド安全性: 外部同期が必要。
 */
class NodeRuntimeManager {
   public:
    /**
     * @brief model_definition を参照で保持する。
     * @pre model_definition が本オブジェクトより長く生きること。
     * @throws raden::util::Exception モデル定義がコンパイルされていない場合。
     */
    explicit NodeRuntimeManager(const ModelDefinition& model_definition) : model_definition_(model_definition) {
        detail::ThrowIfUncompiled(model_definition_.IsCompiled(), __func__);

        const std::size_t node_size = model_definition_.GetNodeDefManager().GetNodes().size();

        triggers_.resize(node_size);
        node_triggered_.Resize(node_size);
        node_stats_.resize(node_size);
    }

    NodeRuntimeManager(const NodeRuntimeManager&) = delete;
    NodeRuntimeManager& operator=(const NodeRuntimeManager&) = delete;
    NodeRuntimeManager(NodeRuntimeManager&&) = delete;
    NodeRuntimeManager& operator=(NodeRuntimeManager&&) = delete;

    /**
     * @brief 試行を開始する。
     * @pre トランザクション外であること。
     * @post トランザクション中になる。
     * @throws raden::util::Exception トランザクション中に呼ばれた場合 (Debug 限定)。
     */
    void BeginPropagation() noexcept(!raden::kIsDebug) {
        CheckOutOfTransaction(__func__);
        ClearTrialVar();
        in_transaction_ = true;
    }

    /**
     * @brief 変更を受理する。
     * @pre トランザクション中であること。
     * @post トランザクション外になる。
     * @throws raden::util::Exception トランザクション外で呼ばれた場合 (Debug 限定)。
     */
    void Commit() noexcept(!raden::kIsDebug) {
        CheckInTransaction(__func__);
        ClearTrialVar();
        in_transaction_ = false;
    }

    /**
     * @brief 変更を破棄する。
     * @pre トランザクション中であること。
     * @post トランザクション外になる。
     * @throws raden::util::Exception トランザクション外で呼ばれた場合 (Debug 限定)。
     */
    void Rollback() noexcept(!raden::kIsDebug) {
        CheckInTransaction(__func__);
        ClearTrialVar();
        in_transaction_ = false;
    }

    /**
     * @brief ノードを起こした購読辺のスロットをトリガ列へ積む。
     * @pre トランザクション中であること。
     * @pre この試行で当該ノードのトリガ列に slot が載っていないこと。
     * @post 当該ノードのトリガ列の末尾に slot が加わる。この試行 (BeginPropagation / Commit / Rollback で区切る) で
     *       初めて積むなら、前の試行の列を捨ててから加える。
     * @throws raden::util::Exception トランザクション外で呼ばれた場合、またはこの試行で当該ノードのトリガ列に
     *         slot が載っている場合 (Debug 限定)。
     * @complexity O(1) 償却 (Debug はトリガ列の長さに比例)。
     */
    void AddTrigger(NodeId node_id, InputSlot slot) {
        CheckInTransaction(__func__);
        if (!node_triggered_.Test(node_id)) {
            node_triggered_.Set(node_id);
            triggers_[node_id].clear();
        }
        if constexpr (raden::kIsDebug) {
            if (std::ranges::find(triggers_[node_id], slot) != triggers_[node_id].end()) [[unlikely]] {
                throw raden::util::Exception(
                    "1 試行のトリガ列に同じスロットを 2 度積みました。node_id=" + std::to_string(node_id.ToIndex()) +
                    " channel=" + std::to_string(slot.Channel()) + " index=" + std::to_string(slot.Index()) +
                    "。同じスロットへ 2 つの変数を申告していないか確かめてください。");
            }
        }
        triggers_[node_id].push_back(slot);
    }

    /**
     * @brief トリガ列の末尾 1 件を取り消す。
     * @pre トランザクション中で、当該ノードのトリガ列が空でないこと。
     * @throws raden::util::Exception トランザクション外またはトリガ列が空の場合 (Debug 限定)。
     */
    void PopTrigger(NodeId node_id) noexcept(!raden::kIsDebug) {
        CheckInTransaction(__func__);
        if constexpr (raden::kIsDebug) {
            if (!node_triggered_.Test(node_id) || triggers_[node_id].empty()) [[unlikely]] {
                throw raden::util::Exception("取り消すトリガがありません。");
            }
        }
        triggers_[node_id].pop_back();
    }

    /**
     * @brief この試行でノードを起こした購読辺のスロットの列 (トリガ列) を返す。
     * @return この試行で起こされていなければ空。返す列は次の試行クリア
     *         (BeginPropagation / Commit / Rollback) または当該ノードへの再登録まで有効。要素は `AddTrigger` で積んだ
     *         順に並ぶ。同じ変数から届く複数のスロットが積まれる順は保証されない (同じ値の状態で同じ変数が書かれても、
     *         それまでの試行と巻き戻しの履歴で変わりうる)。
     * @pre トランザクション中であること。
     * @throws raden::util::Exception トランザクション外で呼ばれた場合 (Debug 限定)。
     */
    TriggerList GetTriggers(NodeId node_id) const noexcept(!raden::kIsDebug) {
        CheckInTransaction(__func__);
        if (!node_triggered_.Test(node_id)) {
            return TriggerList(kEmptyTriggers_, &scratch_);
        }
        return TriggerList(triggers_[node_id], &scratch_);
    }

    /**
     * @brief ノードを実行して結果を記録し、処理関数の戻り値を返す。
     * @pre トランザクション中であること。
     * @post 当該ノードの統計の `execution_count` が 1 増え、戻り値が true なら `pass_count` も 1 増える。
     *       プロファイリング有効時は `execution_time` に実行時間を加える。
     * @throws raden::util::Exception トランザクション外で呼ばれた場合 (Debug 限定)。
     * @complexity O(ノード処理関数のコスト) + 記録 O(1)。
     */
    bool Execute(ModelState& model_state, NodeId node_id) {
        CheckInTransaction(__func__);
        const Node& node = model_definition_.GetNodeDefManager().GetNode(node_id);
        NodeStats& stats = node_stats_[node_id];
        if (profiling_) [[unlikely]] {
            const auto start = std::chrono::steady_clock::now();
            const bool result = node.Execute(model_state);
            stats.execution_time += std::chrono::steady_clock::now() - start;
            RecordExecution(stats, result);
            return result;
        }
        const bool result = node.Execute(model_state);
        RecordExecution(stats, result);
        return result;
    }

    /**
     * @brief 選択 (Choice) ノードの 1 候補試行を実行して結果を記録し、試行の結果を返す。
     * @pre トランザクション中であること。
     * @post 当該ノードの統計の `execution_count` が 1 増え、候補を適用した (Applied / AppliedAndExhausted) なら
     *       `pass_count` も 1 増える。プロファイリング有効時は `execution_time` に実行時間を加える。
     * @throws raden::util::Exception トランザクション外で呼ばれた場合 (Debug 限定)。
     * @complexity O(候補試行のコスト) + 記録 O(1)。
     */
    ChoiceAttemptResult ExecuteChoiceAttempt(ModelState& model_state, NodeId node_id, const ChoiceAttemptFn& attempt_fn,
                                             std::size_t attempt_no) {
        CheckInTransaction(__func__);
        NodeStats& stats = node_stats_[node_id];
        if (profiling_) [[unlikely]] {
            const auto start = std::chrono::steady_clock::now();
            const ChoiceAttemptResult result = attempt_fn(model_state, attempt_no);
            stats.execution_time += std::chrono::steady_clock::now() - start;
            RecordExecution(stats, IsCandidateApplied(result));
            return result;
        }
        const ChoiceAttemptResult result = attempt_fn(model_state, attempt_no);
        RecordExecution(stats, IsCandidateApplied(result));
        return result;
    }

    /**
     * @brief ノードが試行のルートに選ばれたことを記録する。
     * @post 当該ノードの統計の `selection_count` が 1 増える。
     * @complexity O(1)。
     */
    void RecordSelection(NodeId node_id) noexcept(!raden::kIsDebug) { ++node_stats_[node_id].selection_count; }

    /**
     * @brief ルートに選ばれた試行が、ルートの実行と伝播をともに通ったことを記録する。
     * @post 当該ノードの統計の `trial_success_count` が 1 増える。
     * @complexity O(1)。
     */
    void RecordTrialSuccess(NodeId node_id) noexcept(!raden::kIsDebug) {
        ++node_stats_[node_id].trial_success_count;
    }

    /**
     * @brief ルートに選ばれた試行が通らなかったことを、その手の行に記録する。
     * @param executed ルートの実行が通ったか (false が引き直し切れ)。
     * @post executed が false なら当該ノードの統計の `redraw_exhausted_count` が 1 増える。true (伝播で棄却) なら
     *       どの列も変わらない。
     * @complexity O(1)。
     */
    void RecordTrialFailure(NodeId node_id, bool executed) noexcept(!raden::kIsDebug) {
        node_stats_[node_id].redraw_exhausted_count += !executed;
    }

    /**
     * @brief 1 試行の時間を、その手の行の結果ごとの列に積む。
     * @param elapsed 手の選出から、通れば伝播の終わり、通らなければ巻き戻しの終わりまでの時間。
     * @post outcome が `kOk` なら `trial_time_ok`、`kRejected` なら `trial_time_rejected`、`kRedrawExhausted` なら
     *       `trial_time_redraw_exhausted` に elapsed を加える。
     * @complexity O(1)。
     * @note プロファイリングの設定に関わらず積む。
     */
    void RecordTrialTime(NodeId node_id, TrialOutcome outcome,
                         std::chrono::nanoseconds elapsed) noexcept(!raden::kIsDebug) {
        NodeStats& stats = node_stats_[node_id];
        switch (outcome) {
            case TrialOutcome::kOk:
                stats.trial_time_ok += elapsed;
                return;
            case TrialOutcome::kRejected:
                stats.trial_time_rejected += elapsed;
                return;
            case TrialOutcome::kRedrawExhausted:
                stats.trial_time_redraw_exhausted += elapsed;
                return;
        }
    }

    /**
     * @brief ノードごとの累積統計を返す。受理と降下の列は数えないので 0 である。
     * @note 初期化 (全構築) の実行は数えない。
     */
    const raden::util::IdVector<NodeId, NodeStats>& GetNodeStats() const noexcept { return node_stats_; }

    /**
     * @brief ノードごとの累積統計を全列 0 に戻す。
     * @post `GetNodeStats()` の全行の全列が 0 になる。行数とプロファイリングの設定は変わらない。
     * @complexity O(ノード数)。
     */
    void ResetStats() noexcept { std::fill(node_stats_.begin(), node_stats_.end(), NodeStats{}); }

    bool IsProfiling() const noexcept { return profiling_; }

    void SetProfiling(bool enabled) noexcept { profiling_ = enabled; }

   private:
    static void RecordExecution(NodeStats& stats, bool passed) noexcept {
        ++stats.execution_count;
        stats.pass_count += passed;
    }

    void ClearTrialVar() noexcept { node_triggered_.Clear(); }

    void CheckOutOfTransaction(const char* func_name) const noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            if (in_transaction_) [[unlikely]] {
                throw raden::util::Exception("トランザクション中のため、関数(" + std::string(func_name) +
                                                 ")を実行できません。");
            }
        }
    }

    void CheckInTransaction(const char* func_name) const noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            if (!in_transaction_) [[unlikely]] {
                throw raden::util::Exception("トランザクション外のため、関数(" + std::string(func_name) +
                                                 ")を実行できません。");
            }
        }
    }

    const ModelDefinition& model_definition_;
    bool in_transaction_ = false;
    raden::util::IdVector<NodeId, std::vector<InputSlot>> triggers_;
    raden::util::EpochFlagSet<NodeId> node_triggered_;
    mutable detail::DistinctIndexScratch scratch_;
    raden::util::IdVector<NodeId, NodeStats> node_stats_;
    bool profiling_ = false;

    static inline const std::vector<InputSlot> kEmptyTriggers_{};
};

}  // namespace raden::cbls

#endif  // RADEN_CBLS_NODE_RUNTIME_MANAGER_H
