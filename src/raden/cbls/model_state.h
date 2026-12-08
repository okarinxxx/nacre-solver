#ifndef RADEN_CBLS_MODEL_STATE_H
#define RADEN_CBLS_MODEL_STATE_H

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

#include "raden/cbls/infeasibility_report.h"
#include "raden/cbls/model_definition.h"
#include "raden/cbls/move_spec.h"
#include "raden/cbls/node_runtime_manager.h"
#include "raden/cbls/operation_manager.h"
#include "raden/cbls/propagation_frontier.h"
#include "raden/cbls/solution.h"
#include "raden/cbls/subscription_manager.h"
#include "raden/cbls/trigger_list.h"
#include "raden/cbls/tuning.h"
#include "raden/cbls/var_accessor.h"
#include "raden/cbls/var_impl.h"
#include "raden/cbls/var_runtime_manager.h"
#include "raden/cbls/work_runtime_manager.h"
#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/random.h"
#include "raden/util/traits.h"

namespace raden {
namespace testing {
class TestAccessor;
}
namespace cbls {

/**
 * @brief モデルの実行時状態を管理するクラス。Create() で生成し、近傍操作 (Move) とトポロジカル伝播を実行する。
 * @pre 生成に渡したモデル定義は所有せずに参照するので、本インスタンスより長く生存すること。
 * @note 並列実行時は別インスタンスを生成すること。
 * @note スレッド安全性: 外部同期必要。const メソッドの並列呼び出しのみ可。
 */
class ModelState {
   public:
    ModelState(const ModelState&) = delete;
    ModelState& operator=(const ModelState&) = delete;
    ModelState(ModelState&&) = delete;
    ModelState& operator=(ModelState&&) = delete;

    ~ModelState() = default;

    /**
     * @brief ModelState を生成し初期伝播を実行する。
     * @return 初期伝播に失敗した場合は nullptr。
     * @post 戻り値が非 nullptr の場合、操作履歴・操作計画は空であり初期伝播は Commit 済み。
     * @throws raden::util::Exception model_definition がコンパイルされていない場合。
     * @throws raden::util::Exception (Debug 限定) 初期伝播を終えた状態で Move の契約 (`Model::AddMoveContract`) が
     *         破れている場合。
     */
    static std::unique_ptr<ModelState> Create(const ModelDefinition& model_definition) {
        return CreateImpl(model_definition, nullptr);
    }

    /**
     * @brief ModelState を生成し初期伝播を実行する。失敗したときは最初に失敗したノードの報告を返す。
     * @param[out] failure_out 初期伝播に失敗したとき報告を入れる。成功したときは nullopt にする。
     * @return 初期伝播に失敗した場合は nullptr。
     * @post 戻り値が非 nullptr の場合、操作履歴・操作計画は空であり初期伝播は Commit 済み。
     * @throws raden::util::Exception model_definition がコンパイルされていない場合。
     * @throws raden::util::Exception (Debug 限定) 初期伝播を終えた状態で Move の契約 (`Model::AddMoveContract`) が
     *         破れている場合。
     */
    static std::unique_ptr<ModelState> Create(const ModelDefinition& model_definition,
                                              std::optional<InfeasibilityReport>& failure_out) {
        return CreateImpl(model_definition, &failure_out);
    }

    void SetRandomSeed(std::uint64_t seed) { rng_.Seed(seed); }

    raden::util::RandomEngine& GetRng() { return rng_; }

    const VarRuntimeManager& GetVarRuntimeManager() const noexcept { return var_runtime_manager_; }

    VarRuntimeManager& GetVarRuntimeManager() { return var_runtime_manager_; }

    const NodeRuntimeManager& GetNodeRuntimeManager() const noexcept { return node_runtime_manager_; }

    NodeRuntimeManager& GetNodeRuntimeManager() { return node_runtime_manager_; }

    const SubscriptionManager& GetSubscriptionManager() const noexcept { return subscription_manager_; }

    SubscriptionManager& GetSubscriptionManager() noexcept { return subscription_manager_; }

    const VarAccessor& GetVarAccessor() const noexcept { return var_accessor_; }

    VarAccessor& GetVarAccessor() { return var_accessor_; }

    PropagationMode GetPropagationMode() const noexcept { return var_runtime_manager_.GetPropagationMode(); }

    const OperationManager& GetOperationHistoryManager() const noexcept { return operation_history_manager_; }

    OperationManager& GetOperationHistoryManager() { return operation_history_manager_; }

    /**
     * @brief 操作履歴を記録するかを設定する。既定は記録する。
     */
    void SetOperationHistoryRecording(bool enabled) noexcept { record_operation_history_ = enabled; }

    bool IsOperationHistoryRecording() const noexcept { return record_operation_history_; }

    /**
     * @brief 派生ノードの操作を操作履歴と巻き戻し用の登録順ログの双方へ記録する。var_id に正味の変化が無ければ何も
     *        記録しない。
     */
    void RecordDerivedOperation(NodeId node_id, VarId var_id) {
        const bool recorded = operation_history_manager_.AddDerivedOperation(
            node_id, var_id, [&](detail::RecordedOperationBytes& out, detail::OperationHashes* hashes_out) {
                return var_runtime_manager_.AppendOperationRecord(var_id, out, hashes_out);
            });
        if (recorded) frontier_.RecordDerivedOperation(node_id);
    }

    /**
     * @brief Move の契約の破れを記録する。契約のノードが呼ぶ。伝播が成功して終わったとき、Debug で送出に変わる。
     * @param description 契約が返した説明 (無ければ空)。
     */
    void RecordContractViolation(NodeId node_id, std::string description) {
        frontier_.RecordContractViolation(node_id, std::move(description));
    }

    /**
     * @brief 選択ノードの 1 候補試行の実行体を返す。
     * @throws raden::util::Exception (Debug 限定) node_id が選択ノードでない場合。
     */
    const ChoiceAttemptFn& GetChoiceAttemptFn(NodeId node_id) const {
        return model_definition_.GetNodeDefManager().GetChoiceAttemptFn(node_id);
    }

    /**
     * @brief 再現中の操作計画を返す。
     * @return `Move(const OperationManager&)` の呼び出しの間は、渡された計画への const 参照。それ以外は空の操作計画
     *         (`IsEmpty()` が true) への const 参照。
     */
    const OperationManager& GetOperationPlanManager() const noexcept { return *operation_plan_manager_; }

    /**
     * @brief 目的変数の現在値を返す。
     * @throws raden::util::Exception 目的変数が未設定の場合。
     */
    Objective GetObjective() const { return var_runtime_manager_.GetObjective(); }

    /**
     * @brief ルートノードをランダム選出し近傍操作を実行する。
     * @return true: 近傍操作と伝播に成功。false: 全試行が失敗。
     * @pre 操作履歴が空で、再現中でないこと。
     * @post true の場合、操作履歴にルート操作が記録される。false の場合、最後の試行は Rollback され状態は変更前に戻る。
     * @post true の場合、トランザクションは開いたまま返る。呼び出し側が `Commit()` か `Rollback()` で閉じる。
     * @post true の場合、操作履歴の派生操作は、伝播の最後に残った書き込みのものだけである (選択ノードのバックトラックで
     *       巻き戻した候補の書き込みは残らない)。
     * @post 1 回の試行 (ルートの選出・実行・伝播) ごとに、選んだ手の行の求解統計へ、選出を `selection_count` に、
     *       通った試行を `trial_success_count` に、ルートの実行が失敗した試行 (引き直し切れ) を
     *       `redraw_exhausted_count` に数える。プロファイリングが有効なら、1 試行の時間 (選出から、通れば伝播の終わり、
     *       通らなければ巻き戻しの終わりまで) を結果ごとの列 (`trial_time_ok`・`trial_time_rejected`・
     *       `trial_time_redraw_exhausted`) に積む。
     * @throws raden::util::Exception (Debug 限定) 操作履歴が残存しているか再現中の場合。
     * @throws raden::util::Exception (Debug 限定) 伝播を終えた状態で Move の契約 (`Model::AddMoveContract`)
     *         が破れた場合。文言は手を打った Move と破れた契約の名前を含む。状態は Rollback してから送出する。
     * @complexity 成功するまで O(選出 + 伝播) の試行を繰り返す。最悪 trial_count_limit 回で打ち切る。
     *   想定規模はノード数 = 10²〜10⁵ (典型 10³〜10⁴)、1 試行の発火ノード数 = 1〜ノード数 (典型 10〜10²)。
     */
    [[nodiscard]] bool Move(std::size_t trial_count_limit) {
        if constexpr (raden::kIsDebug) {
            if (!operation_history_manager_.IsEmpty() || !operation_plan_manager_->IsEmpty()) [[unlikely]] {
                throw raden::util::Exception("前回の操作履歴または操作計画情報が残存しているため、関数" +
                                                 std::string(__func__) + "を実行できません。");
            }
        }

        if (node_runtime_manager_.IsProfiling()) [[unlikely]] {
            return MoveProfiled(trial_count_limit);
        }

        const NodeDefManager& node_def_manager = model_definition_.GetNodeDefManager();
        for (std::size_t trial = 0; trial < trial_count_limit; ++trial) {
            BeginIncrementalPropagation();

            const NodeId root_node_id = node_def_manager.SelectRootNodeId(rng_);
            node_runtime_manager_.RecordSelection(root_node_id);
            const bool executed = node_runtime_manager_.Execute(*this, root_node_id);
            if (executed && Propagate()) {
                ThrowIfContractViolated(root_node_id);
                node_runtime_manager_.RecordTrialSuccess(root_node_id);
                return true;
            }

            Rollback();
            node_runtime_manager_.RecordTrialFailure(root_node_id, executed);
        }
        return false;
    }

    /**
     * @brief 指定された操作計画に基づき近傍操作を再現する。同じ計画を複数の状態へ順に、または並列に再現してよい。
     * @return true: 再現と伝播に成功。false: 実行に失敗。
     * @pre 操作履歴が空で、再現中でないこと。
     * @pre operation_plan_manager はルート操作を保持していること (HasRootOperation())。
     * @pre operation_plan_manager は操作履歴の記録を止めた試行の履歴でないこと。その履歴はルートノード ID だけを持ち、
     *      変数の変化を再現できない。Release では未検査で、渡すと変数を変えずに true を返す。
     * @post true の場合、操作履歴にルート操作が記録される。false の場合、Rollback され状態は変更前に戻る。
     * @post true の場合、トランザクションは開いたまま返る。呼び出し側が `Commit()` か `Rollback()` で閉じる。
     * @post 別の状態の操作履歴を計画として渡すと、その状態と同じ変数の変化が起き、本状態は同じ解の全構築と一致する。
     *       Move・Repair・Choice の関数は呼ばずに記録を当て、Constr と Invariant は通常どおり実行する。
     * @post 求解統計の試行の列 (`selection_count`・`trial_success_count`・`redraw_exhausted_count`・`trial_time_*`)
     *       には記録せず、起動したノードの実行の列は数える。
     * @post 戻った後 (失敗・例外で抜けた後も) は operation_plan_manager を参照せず、`GetOperationPlanManager()` は
     *       空の操作計画を返す。
     * @throws raden::util::Exception (Debug 限定) 操作履歴が残存しているか再現中の場合。
     *         操作計画が未定義の場合。操作計画が操作履歴の記録を止めた試行の履歴の場合。操作計画のモデル ID が本状態の
     *         モデルと異なる場合。伝播を終えた状態で Move の契約が破れた場合 (Rollback してから送出する)。
     * @complexity O(操作計画の件数 + |影響を受けたノード| + |影響を受けた変数|)。
     *   想定規模はノード数 = 10²〜10⁵ (典型 10³〜10⁴)、発火ノード数 = 1〜ノード数 (典型 10〜10²)。
     */
    [[nodiscard]] bool Move(const OperationManager& operation_plan_manager) {
        if constexpr (raden::kIsDebug) {
            if (!operation_history_manager_.IsEmpty() || operation_plan_manager_ != &empty_plan_manager_) [[unlikely]] {
                throw raden::util::Exception("前回の操作履歴が残存しているか再現中のため、関数" +
                                                 std::string(__func__) + "を実行できません。");
            }
            if (!operation_plan_manager.HasRootOperation()) [[unlikely]] {
                throw raden::util::Exception("操作計画情報が定義されていないため、関数" + std::string(__func__) +
                                                 "を実行できません。");
            }
            if (!operation_plan_manager.AreOperationsRecorded()) [[unlikely]] {
                throw raden::util::Exception(
                    "操作計画が操作履歴の記録を止めた試行のもので変数の変化を持たないため、関数" +
                    std::string(__func__) + "を実行できません。");
            }
            if (operation_plan_manager.GetModelId() != model_definition_.GetModelId()) [[unlikely]] {
                throw raden::util::Exception("操作計画のモデルIDが異なるため、関数" + std::string(__func__) +
                                                 "を実行できません。");
            }
        }

        struct PlanBinding {
            ModelState& state;
            PlanBinding& operator=(PlanBinding&&) = delete;
            ~PlanBinding() { state.operation_plan_manager_ = &state.empty_plan_manager_; }
        };
        operation_plan_manager_ = &operation_plan_manager;
        const PlanBinding binding{*this};

        BeginIncrementalPropagation();

        const NodeId root_node_id = operation_plan_manager.GetRootNodeId();

        if (node_runtime_manager_.Execute(*this, root_node_id) && Propagate()) {
            ThrowIfContractViolated(root_node_id);
            return true;
        }

        Rollback();
        return false;
    }

    /**
     * @brief 全ランタイムマネージャの状態を確定する。
     * @pre トランザクション中であること (`Move` が true を返し、まだ `Commit()` / `Rollback()` していないこと)。
     * @post 操作履歴はクリアされる。
     * @throws raden::util::Exception トランザクション外の場合 (Debug 限定)。
     * @complexity O(書かれた変数の数 + 購読の変更の記録数 + 操作履歴の件数 + 派生操作を記録したノードの数)。
     *   想定規模は書かれた変数の数 = 1〜10⁵ (典型 10〜10²、発火ノードの出力)。
     */
    void Commit() {
        var_runtime_manager_.Commit();
        node_runtime_manager_.Commit();
        subscription_manager_.Commit();
        operation_history_manager_.ClearOperations();
    }

    /**
     * @brief 全ランタイムマネージャの状態を元に戻す。
     * @pre トランザクション中であること (`Move` が true を返し、まだ `Commit()` / `Rollback()` していないこと)。
     * @post 操作履歴はクリアされる。
     * @post 変数の値と購読の辺の多重集合が、トランザクション開始時点へ戻る (動的グラフは辺の集合、選択の器は位置ごとの
     *       所属が戻る)。購読の辺・選択の器の所属の列・動的グラフの隣接のリストの並びは戻さない。このため、その並びの
     *       順 (トリガ列の順) に浮動小数を足し込むノードの値の下位ビットは、同じ解でも、本状態で試して巻き戻した手の
     *       履歴に依りうる。
     * @throws raden::util::Exception トランザクション外の場合 (Debug 限定)。
     * @complexity O(書かれた変数の数 + Σ min(変数の購読数, ノードの購読数) + 操作履歴の件数
     *   + 派生操作を記録したノードの数)。Σ は取り消す購読の変更について取る。
     *   想定規模は書かれた変数の数 = 1〜10⁵ (典型 10〜10²、発火ノードの出力)。
     */
    void Rollback() {
        var_runtime_manager_.Rollback();
        node_runtime_manager_.Rollback();
        subscription_manager_.Rollback();
        operation_history_manager_.ClearOperations();
    }

    /**
     * @brief 可変決定変数のみから解を生成する。
     * @throws raden::util::Exception 目的変数が未設定の場合。
     */
    Solution CreateSolution() const {
        return var_runtime_manager_.CreateSolution(model_definition_.GetModelId(),
                                                   model_definition_.GetNodeDefManager().GetMutableDecisionVarIds());
    }

    /**
     * @brief 既存の解へ値を上書きする。解の各変数の容量が値に足りれば、ヒープを確保しない。
     * @throws raden::util::Exception モデル ID が一致しない場合。
     * @complexity O(S) (S は可変決定変数の値の大きさの総和。変数ごとに値を丸ごと写す)。
     */
    void ExportSolutionTo(Solution& dst) const {
        if (model_definition_.GetModelId() != dst.GetModelId()) [[unlikely]] {
            throw raden::util::Exception("解のモデルIDが一致しないため、解へエクスポートできません。");
        }
        var_runtime_manager_.ExportSolutionTo(dst);
    }

    /**
     * @brief 外部解をモデルへ反映し再初期化する。
     * @return true: 再初期化成功。false: 再初期化失敗 (制約違反等)。
     * @post false を返したときは、状態を呼ぶ前の解に戻してから返る。可変決定変数は呼ぶ前の値に戻り、派生変数と購読は
     *       その値から全構築し直す (差分で積んだ浮動小数の値とは丸め誤差だけ違いうる)。そのまま `Move` も
     *       `ImportSolution` も続けられる。
     * @post Repair と Choice のノードのユーザー関数は再実行されず、Solution に保存された出力値がそのまま採用される。
     *       乱数と Repair のワーク変数は変わらない。
     * @throws raden::util::Exception モデル ID が一致しない場合。トランザクション中 (`Move` の成功の後、`Commit` か
     *         `Rollback` の前) の場合。どちらも状態を変えずに送出する。
     * @throws raden::util::Exception (Debug 限定) 取り込んだ解が Move の契約を破っている場合。例外は Fail-Fast で
     *         透過させ、状態を呼ぶ前の解に戻さない (ノードの関数が送出した例外も同じ)。
     * @throws raden::util::Exception 取り込みに失敗した後、呼ぶ前の解からの全構築も失敗した場合。ノードの関数が
     *         入力の値だけで結果を決めないときに起きる。状態は整合しないまま残る。
     * @complexity O(S + 全構築) (S は可変決定変数の値の大きさの総和。呼ぶ前の解を写す)。失敗したときは全構築をもう
     *   1 回行う。
     */
    [[nodiscard]] bool ImportSolution(const Solution& sol) { return ImportSolutionImpl(sol, nullptr); }

    /**
     * @brief 外部解をモデルへ反映し再初期化する。失敗したときは最初に失敗したノードの報告を返す。
     * @param[out] failure_out 再初期化に失敗したとき報告を入れる。成功したときは nullopt にする。
     * @return true: 再初期化成功。false: 再初期化失敗 (制約違反等)。
     * @post false を返したときは、状態を呼ぶ前の解に戻してから返る。可変決定変数は呼ぶ前の値に戻り、派生変数と購読は
     *       その値から全構築し直す (差分で積んだ浮動小数の値とは丸め誤差だけ違いうる)。そのまま `Move` も
     *       `ImportSolution` も続けられる。
     * @post Repair と Choice のノードのユーザー関数は再実行されず、Solution に保存された出力値がそのまま採用される。
     *       乱数と Repair のワーク変数は変わらない。
     * @throws raden::util::Exception モデル ID が一致しない場合。トランザクション中 (`Move` の成功の後、`Commit` か
     *         `Rollback` の前) の場合。どちらも状態を変えずに送出する。
     * @throws raden::util::Exception (Debug 限定) 取り込んだ解が Move の契約を破っている場合。例外は Fail-Fast で
     *         透過させ、状態を呼ぶ前の解に戻さない (ノードの関数が送出した例外も同じ)。
     * @throws raden::util::Exception 取り込みに失敗した後、呼ぶ前の解からの全構築も失敗した場合。ノードの関数が
     *         入力の値だけで結果を決めないときに起きる。状態は整合しないまま残る。
     * @complexity O(S + 全構築) (S は可変決定変数の値の大きさの総和。呼ぶ前の解を写す)。失敗したときは全構築をもう
     *   1 回行う。
     */
    [[nodiscard]] bool ImportSolution(const Solution& sol, std::optional<InfeasibilityReport>& failure_out) {
        return ImportSolutionImpl(sol, &failure_out);
    }

   private:
    [[nodiscard]] bool MoveProfiled(std::size_t trial_count_limit) {
        const NodeDefManager& node_def_manager = model_definition_.GetNodeDefManager();
        for (std::size_t trial = 0; trial < trial_count_limit; ++trial) {
            const auto start = std::chrono::steady_clock::now();
            BeginIncrementalPropagation();

            const NodeId root_node_id = node_def_manager.SelectRootNodeId(rng_);
            node_runtime_manager_.RecordSelection(root_node_id);
            const bool executed = node_runtime_manager_.Execute(*this, root_node_id);
            if (executed && Propagate()) {
                ThrowIfContractViolated(root_node_id);
                node_runtime_manager_.RecordTrialSuccess(root_node_id);
                node_runtime_manager_.RecordTrialTime(root_node_id, TrialOutcome::kOk,
                                                      std::chrono::steady_clock::now() - start);
                return true;
            }

            Rollback();
            node_runtime_manager_.RecordTrialFailure(root_node_id, executed);
            const TrialOutcome outcome = executed ? TrialOutcome::kRejected : TrialOutcome::kRedrawExhausted;
            node_runtime_manager_.RecordTrialTime(root_node_id, outcome, std::chrono::steady_clock::now() - start);
        }
        return false;
    }

    static std::unique_ptr<ModelState> CreateImpl(const ModelDefinition& model_definition,
                                                  std::optional<InfeasibilityReport>* failure_out) {
        std::unique_ptr<ModelState> ms(new ModelState(model_definition));
        if (!ms->InitializeFromScratch(failure_out)) {
            return nullptr;
        }
        return ms;
    }

    [[nodiscard]] bool ImportSolutionImpl(const Solution& sol, std::optional<InfeasibilityReport>* failure_out) {
        if (model_definition_.GetModelId() != sol.GetModelId()) [[unlikely]] {
            throw raden::util::Exception("解のモデルIDが一致しないため、解をインポートできません。");
        }
        const Solution prior = CreateSolution();
        var_runtime_manager_.ImportSolutionFrom(sol);
        if (InitializeAfterImport(failure_out)) return true;

        var_runtime_manager_.ImportSolutionFrom(prior);
        if (!InitializeAfterImport(nullptr)) [[unlikely]] {
            throw raden::util::Exception(
                "解の取り込みに失敗した後、取り込む前の解から状態を作り直せませんでした。ノードの関数が入力の値だけで"
                "結果を決めていません。");
        }
        return false;
    }

    friend class ::raden::testing::TestAccessor;

    explicit ModelState(const ModelDefinition& model_definition)
        : model_definition_(model_definition),
          var_runtime_manager_(model_definition_),
          work_runtime_manager_(model_definition_),
          node_runtime_manager_(model_definition_),
          subscription_manager_(model_definition.GetVarDefManager().GetInitialVars().size(),
                                model_definition.GetNodeDefManager().GetNodes().size()),
          var_accessor_(var_runtime_manager_, work_runtime_manager_),
          operation_history_manager_(model_definition.GetModelId()),
          empty_plan_manager_(model_definition.GetModelId()),
          frontier_(model_definition.GetNodeDefManager(), var_runtime_manager_, subscription_manager_,
                    node_runtime_manager_, operation_history_manager_) {
        const NodeDefManager& node_def_manager = model_definition_.GetNodeDefManager();

        const auto& nodes = node_def_manager.GetNodes();
        for (const auto node_id : nodes.GetKeys()) {
            const Node& node = nodes[node_id];
            if (node.GetInputWiring() == InputWiring::Descriptor) {
                subscription_manager_.DeclareStaticInputs(node_id, node.GetInputVarIds());
            } else {
                subscription_manager_.InitializeSubscriptions(node_id, node.GetInputVarIds());
            }
        }
    }

    void BeginFullPropagation() {
        var_runtime_manager_.BeginFullPropagation();
        node_runtime_manager_.BeginPropagation();
    }

    void BeginIncrementalPropagation() {
        var_runtime_manager_.BeginIncrementalPropagation();
        node_runtime_manager_.BeginPropagation();
    }

    template <bool IncludeFollower>
    [[nodiscard]] bool RunInitializeNodes(std::optional<InfeasibilityReport>* failure_out) {
        if (failure_out != nullptr) {
            failure_out->reset();
        }
        BeginFullPropagation();
        frontier_.Begin();

        const NodeDefManager& node_def_manager = model_definition_.GetNodeDefManager();
        for (const NodeId node_id : node_def_manager.GetTopoNodeIdOrder()) {
            const Node& node = node_def_manager.GetNode(node_id);
            const NodeType type = node.GetNodeType();

            if (type == NodeType::Move) {
                continue;
            }
            if constexpr (!IncludeFollower) {
                if (detail::IsFollowerType(type)) {
                    continue;
                }
            }

            if (!node.Execute(*this)) {
                if (failure_out != nullptr) {
                    *failure_out = BuildFailureReport(node_id);
                }
                Rollback();
                return false;
            }
        }

        ThrowIfContractViolated(std::nullopt);
        Commit();
        return true;
    }

    void ThrowIfContractViolated(const std::optional<NodeId> root_node_id) {
        if constexpr (raden::kIsDebug) {
            const std::span<const PropagationFrontier::ContractViolation> violations =
                frontier_.GetContractViolations();
            if (violations.empty()) [[likely]] {
                return;
            }
            std::string message = DescribeContractViolation(violations.front(), root_node_id);
            if (violations.size() > 1) {
                message += std::format("\nほかに破れた契約: {} 件", violations.size() - 1);
            }
            Rollback();
            throw raden::util::Exception(message);
        }
    }

    std::string DescribeContractViolation(const PropagationFrontier::ContractViolation& violation,
                                          const std::optional<NodeId> root_node_id) {
        const NodeDefManager& node_def_manager = model_definition_.GetNodeDefManager();
        const std::string& contract_name = node_def_manager.GetNodeName(violation.node_id);
        std::string out = root_node_id.has_value()
                              ? std::format("契約 \"{}\" が Move \"{}\" の手の後で破れました", contract_name,
                                            node_def_manager.GetNodeName(*root_node_id))
                              : std::format("初期解が契約 \"{}\" を満たしません", contract_name);
        if (!violation.description.empty()) {
            out += ": " + violation.description;
        }
        if (const ViolatedKeysFn* violated_keys_fn = node_def_manager.TryGetViolatedKeysFn(violation.node_id)) {
            detail::AppendReportList(out, "違反したキー", CollectViolatedKeys(*violated_keys_fn),
                                     detail::FormatViolatedKey);
        } else {
            std::vector<VarSnapshot> inputs;
            for (const VarId var_id : node_def_manager.GetNode(violation.node_id).GetInputVarIds()) {
                inputs.push_back(SnapshotVar(var_id));
            }
            detail::AppendReportList(out, "入力", inputs, detail::FormatVarSnapshot);
        }
        return out;
    }

    VarSnapshot SnapshotVar(const VarId var_id) const {
        const VarDefManager& var_def_manager = model_definition_.GetVarDefManager();
        return VarSnapshot{var_id, var_def_manager.GetName(var_id), var_def_manager.GetVarKind(var_id),
                           var_runtime_manager_.DescribeValue(var_id)};
    }

    std::vector<ViolatedKey> CollectViolatedKeys(const ViolatedKeysFn& violated_keys_fn) {
        std::vector<ViolatedKey> keys;
        for (detail::ViolatedKeyRecord& record : violated_keys_fn(*this)) {
            std::vector<VarSnapshot> elements;
            elements.reserve(record.element_var_ids.size());
            for (const VarId var_id : record.element_var_ids) {
                elements.push_back(SnapshotVar(var_id));
            }
            keys.push_back(ViolatedKey{record.index, std::move(record.key), std::move(elements)});
        }
        return keys;
    }

    InfeasibilityReport BuildFailureReport(const NodeId failed_node_id) {
        const NodeDefManager& node_def_manager = model_definition_.GetNodeDefManager();
        const auto snapshot_node = [&](const NodeId node_id) {
            const Node& node = node_def_manager.GetNode(node_id);
            return NodeSnapshot{node_id, node.GetNodeType(), node_def_manager.GetNodeName(node_id),
                                node.GetInputVarIds(), node.GetOutputVarIds()};
        };
        const Node& failed_node = node_def_manager.GetNode(failed_node_id);

        InfeasibilityReport report;
        report.failed_node = snapshot_node(failed_node_id);

        if (const ViolatedKeysFn* violated_keys_fn = node_def_manager.TryGetViolatedKeysFn(failed_node_id)) {
            report.violated_keys = CollectViolatedKeys(*violated_keys_fn);
        }

        for (const VarId var_id : failed_node.GetInputVarIds()) {
            report.inputs.push_back(SnapshotVar(var_id));
        }

        std::unordered_set<VarId> provenance_var_ids;
        std::unordered_set<NodeId> provenance_node_ids;
        std::vector<VarId> pending(failed_node.GetInputVarIds());
        while (!pending.empty()) {
            const VarId var_id = pending.back();
            pending.pop_back();
            if (!provenance_var_ids.insert(var_id).second) {
                continue;
            }
            for (const NodeId producer_id : node_def_manager.GetVarProducerNodeIds(var_id)) {
                const Node& producer = node_def_manager.GetNode(producer_id);
                if (producer.GetNodeType() == NodeType::Move || !provenance_node_ids.insert(producer_id).second) {
                    continue;
                }
                pending.insert(pending.end(), producer.GetInputVarIds().begin(), producer.GetInputVarIds().end());
            }
        }

        std::vector<VarId> source_var_ids;
        for (const VarId var_id : provenance_var_ids) {
            const detail::NodeIdRange producer_ids = node_def_manager.GetVarProducerNodeIds(var_id);
            const bool has_producer = std::ranges::any_of(
                producer_ids, [&](const NodeId producer_id) { return provenance_node_ids.contains(producer_id); });
            if (!has_producer) {
                source_var_ids.push_back(var_id);
            }
        }
        std::ranges::sort(source_var_ids);
        for (const VarId var_id : source_var_ids) {
            report.provenance_vars.push_back(SnapshotVar(var_id));
        }
        for (const NodeId node_id : node_def_manager.GetTopoNodeIdOrder()) {
            if (!provenance_node_ids.contains(node_id)) {
                continue;
            }
            report.provenance_nodes.push_back(snapshot_node(node_id));
            for (const VarId var_id : node_def_manager.GetNode(node_id).GetOutputVarIds()) {
                if (provenance_var_ids.contains(var_id)) {
                    report.provenance_vars.push_back(SnapshotVar(var_id));
                }
            }
        }
        return report;
    }

    [[nodiscard]] bool InitializeFromScratch(std::optional<InfeasibilityReport>* failure_out) {
        return RunInitializeNodes<true>(failure_out);
    }

    [[nodiscard]] bool InitializeAfterImport(std::optional<InfeasibilityReport>* failure_out) {
        return RunInitializeNodes<false>(failure_out);
    }

    bool Propagate() {
        const NodeDefManager& node_def_manager = model_definition_.GetNodeDefManager();
        const bool plan_mode = operation_plan_manager_->HasRootOperation();
        frontier_.Begin();
        frontier_.EnqueueNewChanges(0);
        NodeId node_id;
        while (frontier_.PopNode(node_id)) {
            const std::size_t written_before = var_runtime_manager_.GetWrittenVarIds().size();
            const ChoiceAttemptFn* choice_attempt_fn =
                plan_mode ? nullptr : node_def_manager.TryGetChoiceAttemptFn(node_id);
            const bool node_ok = choice_attempt_fn != nullptr
                                     ? frontier_.OpenChoicePoint(*this, node_id, *choice_attempt_fn)
                                     : node_runtime_manager_.Execute(*this, node_id);
            if (!node_ok && !frontier_.Backtrack(*this)) return false;
            if (choice_attempt_fn == nullptr && node_ok) frontier_.EnqueueNewChanges(written_before);
        }
        return true;
    }

    const ModelDefinition& model_definition_;
    raden::util::RandomEngine rng_{0};
    VarRuntimeManager var_runtime_manager_;
    WorkRuntimeManager work_runtime_manager_;
    NodeRuntimeManager node_runtime_manager_;
    SubscriptionManager subscription_manager_;
    VarAccessor var_accessor_;
    OperationManager operation_history_manager_;
    OperationManager empty_plan_manager_;
    const OperationManager* operation_plan_manager_ = &empty_plan_manager_;
    PropagationFrontier frontier_;
    bool record_operation_history_ = true;
};

namespace detail {

inline void ImportSolutionOrThrow(ModelState& model_state, const Solution& sol, const std::string_view message) {
    std::optional<InfeasibilityReport> failure;
    if (!model_state.ImportSolution(sol, failure)) [[unlikely]] {
        throw raden::util::Exception(std::string(message) + "\n" + FormatInfeasibilityReport(*failure));
    }
}

inline void RecordRootOperations(ModelState& model_state, NodeId node_id, std::size_t written_var_count_before) {
    OperationManager& history_mgr = model_state.GetOperationHistoryManager();
    history_mgr.SetRootNodeId(node_id);
    if (!model_state.IsOperationHistoryRecording()) {
        history_mgr.MarkOperationsUnrecorded();
        return;
    }
    VarRuntimeManager& vrm = model_state.GetVarRuntimeManager();
    const std::span<const VarId> written_var_ids = vrm.GetWrittenVarIds();
    for (std::size_t i = written_var_count_before; i < written_var_ids.size(); ++i) {
        const VarId var_id = written_var_ids[i];
        history_mgr.AddRootOperation(var_id,
                                     [&](detail::RecordedOperationBytes& out, detail::OperationHashes* hashes_out) {
                                         return vrm.AppendOperationRecord(var_id, out, hashes_out);
                                     });
    }
}

inline void RecordDerivedOperations(ModelState& model_state, NodeId node_id, std::size_t written_var_count_before) {
    if (!model_state.IsOperationHistoryRecording()) return;
    OperationManager& history_mgr = model_state.GetOperationHistoryManager();
    if (!history_mgr.HasRootOperation()) return;
    VarRuntimeManager& vrm = model_state.GetVarRuntimeManager();
    const std::span<const VarId> written_var_ids = vrm.GetWrittenVarIds();
    for (std::size_t i = written_var_count_before; i < written_var_ids.size(); ++i) {
        model_state.RecordDerivedOperation(node_id, written_var_ids[i]);
    }
}

inline bool ReplayDerivedOperations(ModelState& model_state, NodeId node_id) {
    const OperationManager& plan_mgr = model_state.GetOperationPlanManager();
    const auto* derived_ops = plan_mgr.TryGetDerivedOperations(node_id);
    if (derived_ops) {
        VarRuntimeManager& vrm = model_state.GetVarRuntimeManager();
        const std::size_t written_var_count_before = vrm.GetWrittenVarIds().size();
        for (const OperationManager::RecordedOperation& op : *derived_ops) {
            vrm.ReplayOperation(op.var_id, plan_mgr.GetRecord(op));
        }
        RecordDerivedOperations(model_state, node_id, written_var_count_before);
    }
    return true;
}

inline bool RunChoiceToFirstApplied(ModelState& model_state, const ChoiceAttemptFn& attempt_fn) {
    for (std::size_t attempt_no = 0; attempt_no < kChoiceAttemptBudget; ++attempt_no) {
        switch (attempt_fn(model_state, attempt_no)) {
            case ChoiceAttemptResult::Applied:
            case ChoiceAttemptResult::AppliedAndExhausted:
                return true;
            case ChoiceAttemptResult::Rejected:
                continue;
            case ChoiceAttemptResult::Exhausted:
                return false;
        }
    }
    return false;
}

}  // namespace detail

template <class F, class... TrackVar, class... PeekVar, class... OutputVar, class... WorkVar>
NodeHandle<NodeType::Move> NodeDefManager::AddMoveNode(Label label, double selection_weight,
                                                       const TrackSpec<TrackVar...>& track_vars,
                                                       const PeekSpec<PeekVar...>& peek_vars,
                                                       const OutSpec<OutputVar...>& output_vars,
                                                       const WorkSpec<WorkVar...>& work_vars, F&& func) {
    static_assert((IsVarLikeV<TrackVar> && ...),
                  "モデルに登録された変数以外を関数の追跡入力変数に取ることはできません。"
                  "容器の葉や選択の記述子は置けません (張り替える記述子は Invariant だけ)。容器の葉を読む Invariant "
                  "を定義し、その出力変数を置いてください。");
    static_assert((IsVarLikeV<PeekVar> && ...),
                  "モデルに登録された変数以外を関数の覗き見入力変数に取ることはできません。"
                  "容器の葉や選択の記述子は置けません (張り替える記述子は Invariant だけ)。容器の葉を読む Invariant "
                  "を定義し、その出力変数を置いてください。");
    detail::CheckMoveSelectionWeight(selection_weight);
    auto output_var_ids = CheckOperationOutputs<NodeType::Move>(output_vars, __func__);
    auto track_var_ids = detail::VarUtility::CollectVarIds(track_vars);
    auto peek_var_ids = detail::VarUtility::CollectVarIds(peek_vars);
    ThrowIfMoveReadsOwnOutput(track_var_ids, peek_var_ids, output_var_ids);

    auto work_refs = detail::WorkRefUtility::TransformHandleToRef(work_vars.tuple_);

    NodeHandle<NodeType::Move> handle = AddOperationNodeImpl<NodeType::Move>(
        selection_weight, {}, output_var_ids,
        std::tuple_cat(detail::VarRefUtility::TransformVarToRef<VarReadRef>(track_vars),
                       detail::VarRefUtility::TransformVarToRef<VarReadRef>(peek_vars)),
        detail::VarRefUtility::TransformVarToRef<VarWriteRef>(output_vars),
        [work_refs, f = std::forward<F>(func)](VarAccessor& var_accessor, raden::util::RandomEngine& rng,
                                               const auto& input_refs, const auto& output_refs) -> bool {
            return f(var_accessor, rng, input_refs, output_refs, std::as_const(work_refs));
        },
        label, std::move(track_var_ids), std::move(peek_var_ids));

    MarkProducerVarIds(output_var_ids, NodeType::Move);
    return handle;
}

template <class F, class... InputVar, class... OutputVar, class... WorkVar>
NodeHandle<NodeType::Repair> NodeDefManager::AddRepairNode(Label label, const InSpec<InputVar...>& input_vars,
                                                           const OutSpec<OutputVar...>& output_vars,
                                                           const WorkSpec<WorkVar...>& work_vars, F&& func) {
    static_assert((IsVarLikeV<InputVar> && ...),
                  "モデルに登録された変数以外を関数の入力変数に取ることはできません。"
                  "容器の葉や選択の記述子は置けません (張り替える記述子は Invariant だけ)。容器の葉を読む Invariant "
                  "を定義し、その出力変数を置いてください。");
    auto output_var_ids = CheckOperationOutputs<NodeType::Repair>(output_vars, __func__);

    auto work_refs = detail::WorkRefUtility::TransformHandleToRef(work_vars.tuple_);

    NodeHandle<NodeType::Repair> handle = AddOperationNodeImpl<NodeType::Repair>(
        0.0, detail::VarUtility::CollectVarIds(input_vars), output_var_ids,
        detail::VarRefUtility::TransformVarToRef<VarReadRef>(input_vars),
        detail::VarRefUtility::TransformVarToRef<VarWriteRef>(output_vars),
        [work_refs, f = std::forward<F>(func)](VarAccessor& var_accessor, raden::util::RandomEngine& rng,
                                               const auto& input_refs, const auto& output_refs) -> bool {
            return f(var_accessor, rng, input_refs, output_refs, std::as_const(work_refs));
        },
        label);

    MarkProducerVarIds(output_var_ids, NodeType::Repair);
    RecordSingleProducerNodeIds(output_var_ids, handle.GetNodeId());
    return handle;
}

template <class Func, class... InputVar, class... OutputVar, class... WorkVar>
NodeHandle<NodeType::Choice> NodeDefManager::AddChoiceNode(Label label, const InSpec<InputVar...>& input_vars,
                                                           const OutSpec<OutputVar...>& output_vars,
                                                           const WorkSpec<WorkVar...>& work_vars, Func&& func) {
    static_assert((IsVarLikeV<InputVar> && ...),
                  "モデルに登録された変数以外を関数の入力変数に取ることはできません。"
                  "容器の葉や選択の記述子は置けません (張り替える記述子は Invariant だけ)。容器の葉を読む Invariant "
                  "を定義し、その出力変数を置いてください。");
    auto output_var_ids = CheckOperationOutputs<NodeType::Choice>(output_vars, __func__);

    auto work_refs = detail::WorkRefUtility::TransformHandleToRef(work_vars.tuple_);
    auto input_refs = detail::VarRefUtility::TransformVarToRef<VarReadRef>(input_vars);
    auto output_refs = detail::VarRefUtility::TransformVarToRef<VarWriteRef>(output_vars);

    const NodeId node_id = NodeId::FromIndex(nodes_.size());

    ChoiceAttemptFn attempt_fn = [node_id, input_refs, output_refs, work_refs, func = std::forward<Func>(func)](
                                     ModelState& model_state, std::size_t attempt_no) -> ChoiceAttemptResult {
        const std::size_t changed_count_before = model_state.GetVarRuntimeManager().GetWrittenVarIds().size();
        const ChoiceAttemptResult result =
            func(model_state.GetVarAccessor(), model_state.GetRng(), std::as_const(input_refs),
                 std::as_const(output_refs), std::as_const(work_refs), attempt_no);
        if (IsCandidateApplied(result)) {
            detail::RecordDerivedOperations(model_state, node_id, changed_count_before);
            return result;
        }
        if constexpr (raden::kIsDebug) {
            if (model_state.GetVarRuntimeManager().GetWrittenVarIds().size() != changed_count_before) [[unlikely]] {
                throw raden::util::Exception(
                    "選択ノードが候補を棄却または枯渇を返しながら変数を変更しました。棄却・枯渇は出力変数へ"
                    "書き込む前に返す契約です (どちらも巻き戻しを伴わないため、書き込みが silent に残ります)。");
            }
        }
        return result;
    };

    auto execute = [node_id](ModelState& model_state) -> bool {
        if (model_state.GetOperationPlanManager().HasRootOperation()) {
            return detail::ReplayDerivedOperations(model_state, node_id);
        }
        return detail::RunChoiceToFirstApplied(model_state, model_state.GetChoiceAttemptFn(node_id));
    };

    Node node(NodeType::Choice, detail::VarUtility::CollectVarIds(input_vars), output_var_ids, std::move(execute));

    RegisterNode(node_id, std::move(node), label, 0.0);
    RegisterChoiceAttemptFn(node_id, std::move(attempt_fn));
    MarkProducerVarIds(output_var_ids, NodeType::Choice);
    RecordSingleProducerNodeIds(output_var_ids, node_id);
    return MakeNodeHandle<NodeType::Choice>(node_id);
}

template <NodeType Kind, class InputRefs, class OutputRefs, class F>
NodeHandle<Kind> NodeDefManager::AddOperationNodeImpl(double selection_weight, std::vector<VarId> input_var_ids,
                                                      std::vector<VarId> output_var_ids, InputRefs input_refs,
                                                      OutputRefs output_refs, F&& func, Label label,
                                                      std::vector<VarId> move_track_var_ids,
                                                      std::vector<VarId> move_peek_var_ids) {
    static_assert(Kind == NodeType::Move || Kind == NodeType::Repair,
                  "AddOperationNodeImplはMoveまたはRepairノードのみ対応しています。");

    const NodeId node_id = NodeId::FromIndex(nodes_.size());

    auto execute = [node_id, input_refs = std::move(input_refs), output_refs = std::move(output_refs),
                    f = std::forward<F>(func)](ModelState& model_state) -> bool {
        const OperationManager& plan_mgr = model_state.GetOperationPlanManager();
        VarRuntimeManager& vrm = model_state.GetVarRuntimeManager();
        const std::size_t written_var_count_before = vrm.GetWrittenVarIds().size();

        if (plan_mgr.HasRootOperation()) {
            if constexpr (Kind == NodeType::Move) {
                if constexpr (raden::kIsDebug) {
                    if (plan_mgr.GetRootNodeId() != node_id) [[unlikely]] {
                        throw raden::util::Exception("操作計画のルートノードIDと実行されたノードが異なります。");
                    }
                }
                for (const OperationManager::RecordedOperation& op : plan_mgr.GetRootOperations()) {
                    vrm.ReplayOperation(op.var_id, plan_mgr.GetRecord(op));
                }
                detail::RecordRootOperations(model_state, node_id, written_var_count_before);
                return true;
            } else {
                return detail::ReplayDerivedOperations(model_state, node_id);
            }
        }

        const bool success = f(model_state.GetVarAccessor(), model_state.GetRng(), std::as_const(input_refs),
                               std::as_const(output_refs));
        if (success) {
            if constexpr (Kind == NodeType::Move) {
                detail::RecordRootOperations(model_state, node_id, written_var_count_before);
            } else {
                detail::RecordDerivedOperations(model_state, node_id, written_var_count_before);
            }
        }
        return success;
    };

    Node node(Kind, std::move(input_var_ids), std::move(output_var_ids), std::move(execute));

    RegisterNode(node_id, std::move(node), std::move(label), selection_weight, std::move(move_track_var_ids),
                 std::move(move_peek_var_ids));
    return MakeNodeHandle<Kind>(node_id);
}

namespace detail {

template <class R>
concept TriggerReadingRef = requires(const R& ref, VarAccessor& va, Subscriber& sub, PropagationMode mode,
                                     const TriggerList& triggers) { ref.Bind(va, sub, mode, triggers); };

template <class R>
concept TriggerViewRef =
    requires(const R& ref, const VarAccessor& va, const TriggerList& triggers) { ref.Bind(va, triggers); };

template <class R>
concept SubscriptionRewiringRef = TriggerReadingRef<R> || requires(const R& ref, VarAccessor& va, Subscriber& sub,
                                                                   PropagationMode mode) { ref.Bind(va, sub, mode); };

template <class R, class Fn>
void ForEachStaticSlot(const R& ref, Fn&& fn) {
    if constexpr (requires { ref.GetVarId(); }) {
        fn(ref.GetVarId(), kNoInputSlot);
    } else if constexpr (requires { ref.ForEachStaticSlot(fn); }) {
        ref.ForEachStaticSlot(fn);
    } else if constexpr (requires {
                             ref.begin();
                             ref.end();
                         }) {
        for (const auto& elem : ref) ForEachStaticSlot(elem, fn);
    } else {
        static_assert(
            raden::util::AlwaysFalseV<R>,
            "入力記述子の参照体は ForEachStaticSlot(fn) で静的入力の (変数 ID, スロット) を申告してください。");
    }
}

template <class R>
void CollectRetainedSlots(const R& ref, std::vector<VarSlot>& edges) {
    if constexpr (!SubscriptionRewiringRef<R>) {
        ForEachStaticSlot(ref, [&](const VarId var_id, const InputSlot slot) { edges.emplace_back(var_id, slot); });
    }
}

template <class... Refs>
void RebuildSubscriptions(Subscriber& sub, const std::tuple<Refs...>& refs) {
    sub.UnsubscribeAll();
    std::vector<VarSlot> edges;
    std::apply([&](const auto&... ref) { (CollectRetainedSlots(ref, edges), ...); }, refs);
    std::sort(edges.begin(), edges.end());
    edges.erase(std::unique(edges.begin(), edges.end()), edges.end());
    for (const VarSlot& edge : edges) {
        sub.Subscribe(edge.GetVarId(), edge.GetSlot());
    }
}

template <class R>
decltype(auto) BindInput(VarAccessor& va, Subscriber& sub, const PropagationMode mode, const TriggerList& triggers,
                         const R& ref) {
    if constexpr (TriggerReadingRef<R>) {
        return ref.Bind(va, sub, mode, triggers);
    } else if constexpr (SubscriptionRewiringRef<R>) {
        return ref.Bind(va, sub, mode);
    } else if constexpr (TriggerViewRef<R>) {
        return ref.Bind(std::as_const(va), triggers);
    } else if constexpr (requires { ref.Bind(std::as_const(va), mode); }) {
        return ref.Bind(std::as_const(va), mode);
    } else if constexpr (requires { ref.Bind(std::as_const(va)); }) {
        return ref.Bind(std::as_const(va));
    } else {
        return (ref);
    }
}

template <class... Refs>
auto BindInputs(VarAccessor& va, Subscriber& sub, const PropagationMode mode, const TriggerList& triggers,
                const std::tuple<Refs...>& refs) {
    if (mode == PropagationMode::Full) [[unlikely]] {
        RebuildSubscriptions(sub, refs);
    }
    return std::apply(
        [&](const auto&... ref) {
            return std::tuple<decltype(BindInput(va, sub, mode, triggers, ref))...>(
                BindInput(va, sub, mode, triggers, ref)...);
        },
        refs);
}

template <class... InputVar>
struct NodeInputsOf<InSpec<InputVar...>> {
    using Refs = VarRefUtility::SpecRefsT<VarReadRef, InSpec<InputVar...>>;
    using type = std::conditional_t<(InputDescriptor<InputVar> || ...),
                                    decltype(BindInputs(std::declval<VarAccessor&>(), std::declval<Subscriber&>(),
                                                        PropagationMode::Full, std::declval<const TriggerList&>(),
                                                        std::declval<const Refs&>())),
                                    const Refs&>;
};

}  // namespace detail

template <class G, class... InputVar>
NodeHandle<NodeType::Constr> NodeDefManager::AddConstrNodeImpl(Label label, const InSpec<InputVar...>& input_vars,
                                                               G&& eval) {
    static_assert((InvariantInput<InputVar> && ...),
                  "Constr の入力に取れるのはモデルに登録された変数と入力記述子 (Select / 式) のみです。");
    detail::ThrowIfCompiled(compiled_, __func__);

    auto input_var_refs = detail::VarRefUtility::TransformVarToRef<VarReadRef>(input_vars);

    constexpr bool kHasDescriptor = (InputDescriptor<InputVar> || ...);
    const NodeId node_id = NodeId::FromIndex(nodes_.size());
    Node node(NodeType::Constr, detail::VarUtility::CollectVarIds(input_vars),
              kHasDescriptor ? InputWiring::Descriptor : InputWiring::Static, {},
              [input_var_refs, node_id, g = std::forward<G>(eval)](ModelState& model_state) -> bool {
                  VarAccessor& va = model_state.GetVarAccessor();
                  const PropagationMode mode = model_state.GetPropagationMode();
                  if constexpr (kHasDescriptor) {
                      detail::Subscriber subscriber(model_state.GetSubscriptionManager(), node_id);
                      const TriggerList triggers = model_state.GetNodeRuntimeManager().GetTriggers(node_id);
                      return g(model_state, node_id, std::as_const(va), mode,
                               detail::BindInputs(va, subscriber, mode, triggers, input_var_refs));
                  } else {
                      return g(model_state, node_id, std::as_const(va), mode, std::as_const(input_var_refs));
                  }
              });

    RegisterNode(node_id, std::move(node), label, 0.0);
    return MakeNodeHandle<NodeType::Constr>(node_id);
}

template <class D, class... InputVar>
void NodeDefManager::RegisterViolatedKeysFn(const NodeId node_id, const InSpec<InputVar...>& input_vars,
                                            D&& violated_keys) {
    auto input_var_refs = detail::VarRefUtility::TransformVarToRef<VarReadRef>(input_vars);
    constexpr bool kHasDescriptor = (InputDescriptor<InputVar> || ...);
    violated_keys_fns_.emplace(
        node_id, [input_var_refs, node_id, d = std::forward<D>(violated_keys)](ModelState& model_state) {
            VarAccessor& va = model_state.GetVarAccessor();
            if constexpr (kHasDescriptor) {
                const PropagationMode mode = model_state.GetPropagationMode();
                detail::Subscriber subscriber(model_state.GetSubscriptionManager(), node_id);
                const TriggerList triggers = model_state.GetNodeRuntimeManager().GetTriggers(node_id);
                return d(std::as_const(va), detail::BindInputs(va, subscriber, mode, triggers, input_var_refs));
            } else {
                return d(std::as_const(va), std::as_const(input_var_refs));
            }
        });
}

template <class F, class... InputVar>
    requires detail::ConstrFn<F, InSpec<InputVar...>>
NodeHandle<NodeType::Constr> NodeDefManager::AddConstrNode(Label label, const InSpec<InputVar...>& input_vars,
                                                           F&& func) {
    return AddConstrNodeImpl(label, input_vars,
                             [f = std::forward<F>(func)](ModelState&, NodeId, const VarAccessor& va,
                                                         const PropagationMode mode, auto&& inputs) -> bool {
                                 return f(va, mode, std::forward<decltype(inputs)>(inputs));
                             });
}

template <class F, class D, class... InputVar>
    requires detail::ConstrFn<F, InSpec<InputVar...>> && detail::ViolatedKeysLister<D, InSpec<InputVar...>>
NodeHandle<NodeType::Constr> NodeDefManager::AddConstrNode(Label label, const InSpec<InputVar...>& input_vars, F&& func,
                                                           D&& violated_keys) {
    const NodeHandle<NodeType::Constr> handle = AddConstrNode(label, input_vars, std::forward<F>(func));
    RegisterViolatedKeysFn(handle.GetNodeId(), input_vars, std::forward<D>(violated_keys));
    return handle;
}

template <class F, class... InputVar>
    requires detail::MoveContractFn<F, InSpec<InputVar...>>
NodeHandle<NodeType::Constr> NodeDefManager::AddMoveContractNode(Label label, const InSpec<InputVar...>& input_vars,
                                                                 F&& find_violation) {
    const NodeHandle<NodeType::Constr> handle = AddConstrNodeImpl(
        label, input_vars,
        [f = std::forward<F>(find_violation)](ModelState& model_state, const NodeId node_id, const VarAccessor& va,
                                              const PropagationMode mode, auto&& inputs) -> bool {
            std::optional<std::string> violation = f(va, mode, std::forward<decltype(inputs)>(inputs));
            if (violation.has_value()) [[unlikely]] {
                model_state.RecordContractViolation(node_id, std::move(*violation));
            }
            return true;
        });
    move_contract_node_ids_.insert(handle.GetNodeId());
    return handle;
}

template <class F, class D, class... InputVar>
    requires detail::MoveContractFn<F, InSpec<InputVar...>> && detail::ViolatedKeysLister<D, InSpec<InputVar...>>
NodeHandle<NodeType::Constr> NodeDefManager::AddMoveContractNode(Label label, const InSpec<InputVar...>& input_vars,
                                                                 F&& find_violation, D&& violated_keys) {
    const NodeHandle<NodeType::Constr> handle = AddMoveContractNode(label, input_vars, std::forward<F>(find_violation));
    RegisterViolatedKeysFn(handle.GetNodeId(), input_vars, std::forward<D>(violated_keys));
    return handle;
}

template <class F, class... InputVar, class... OutputVar, class... WorkVar>
    requires detail::InvariantFn<F, InSpec<InputVar...>, OutSpec<OutputVar...>, WorkSpec<WorkVar...>>
NodeHandle<NodeType::Invariant> NodeDefManager::AddInvariantNode(Label label, const InSpec<InputVar...>& input_vars,
                                                                 const OutSpec<OutputVar...>& output_vars,
                                                                 const WorkSpec<WorkVar...>& work_vars, F&& func) {
    static_assert((InvariantInput<InputVar> && ...),
                  "Invariant の入力に取れるのはモデルに登録された変数と入力記述子 (Select / 式) のみです。");
    static_assert((IsVarLikeV<OutputVar> && ...), "モデルに登録された変数以外を関数の出力変数に取ることはできません。");
    detail::ThrowIfCompiled(compiled_, __func__);

    auto output_var_ids = detail::VarUtility::CollectVarIds(output_vars);
    ThrowIfDuplicateOutputVarIds(output_var_ids);
    ThrowIfProducerConflict(output_var_ids, NodeType::Invariant);

    auto input_var_refs = detail::VarRefUtility::TransformVarToRef<VarReadRef>(input_vars);
    auto output_var_refs = detail::VarRefUtility::TransformVarToRef<VarWriteRef>(output_vars);
    auto work_refs = detail::WorkRefUtility::TransformHandleToRef(work_vars.tuple_);

    constexpr bool kHasDescriptor = (InputDescriptor<InputVar> || ...);
    const NodeId node_id = NodeId::FromIndex(nodes_.size());
    Node node(NodeType::Invariant, detail::VarUtility::CollectVarIds(input_vars),
              kHasDescriptor ? InputWiring::Descriptor : InputWiring::Static, output_var_ids,
              [input_var_refs, output_var_refs, work_refs, node_id,
               f = std::forward<F>(func)](ModelState& model_state) -> bool {
                  VarAccessor& va = model_state.GetVarAccessor();
                  const PropagationMode mode = model_state.GetPropagationMode();
                  if constexpr (kHasDescriptor) {
                      detail::Subscriber subscriber(model_state.GetSubscriptionManager(), node_id);
                      const TriggerList triggers = model_state.GetNodeRuntimeManager().GetTriggers(node_id);
                      f(va, mode, detail::BindInputs(va, subscriber, mode, triggers, input_var_refs),
                        std::as_const(output_var_refs), std::as_const(work_refs));
                  } else {
                      f(va, mode, std::as_const(input_var_refs), std::as_const(output_var_refs),
                        std::as_const(work_refs));
                  }
                  return true;
              });

    RegisterNode(node_id, std::move(node), label, 0.0);
    MarkProducerVarIds(output_var_ids, NodeType::Invariant);
    RecordSingleProducerNodeIds(output_var_ids, node_id);
    return MakeNodeHandle<NodeType::Invariant>(node_id);
}

}  // namespace cbls
}  // namespace raden

#endif  // RADEN_CBLS_MODEL_STATE_H
