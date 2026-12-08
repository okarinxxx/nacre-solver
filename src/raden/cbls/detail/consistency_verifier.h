#ifndef RADEN_CBLS_DETAIL_CONSISTENCY_VERIFIER_H
#define RADEN_CBLS_DETAIL_CONSISTENCY_VERIFIER_H

#include <spdlog/spdlog.h>

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "raden/cbls/infeasibility_report.h"
#include "raden/cbls/input_slot.h"
#include "raden/cbls/model_definition.h"
#include "raden/cbls/model_state.h"
#include "raden/cbls/operation_manager.h"
#include "raden/cbls/solution.h"
#include "raden/cbls/subscription_manager.h"
#include "raden/cbls/tuning.h"
#include "raden/cbls/var_impl.h"
#include "raden/definition.h"

namespace raden::cbls::detail {

class ConsistencyVerifier {
   public:
    ConsistencyVerifier(const ModelDefinition& model_definition, ModelState& main_state, spdlog::logger& logger)
        : model_definition_(model_definition),
          main_state_(main_state),
          logger_(logger),
          plan_(model_definition.GetModelId()) {}

    ConsistencyVerifier(const ConsistencyVerifier&) = delete;
    ConsistencyVerifier& operator=(const ConsistencyVerifier&) = delete;
    ConsistencyVerifier(ConsistencyVerifier&&) = delete;
    ConsistencyVerifier& operator=(ConsistencyVerifier&&) = delete;
    ~ConsistencyVerifier() = default;

    bool Run(const std::size_t iteration_limit) {
        main_state_.SetOperationHistoryRecording(true);
        const Solution initial_solution = main_state_.CreateSolution();
        std::optional<InfeasibilityReport> failure;
        reference_state_ = ModelState::Create(model_definition_, failure);
        if (reference_state_) {
            replay_state_ = ModelState::Create(model_definition_, failure);
        }
        if (!reference_state_ || !replay_state_ || !reference_state_->ImportSolution(initial_solution, failure) ||
            !replay_state_->ImportSolution(initial_solution, failure)) [[unlikely]] {
            logger_.warn("警告: 整合性チェック用の状態を主状態の解から作れませんでした。\n{}",
                         FormatInfeasibilityReport(*failure));
            return false;
        }
        if (!Expect(main_state_, "初期伝播", 0)) return false;

        std::size_t verified_count = 0;
        std::size_t skipped_count = 0;
        for (std::size_t i = 0; i < iteration_limit; ++i) {
            if (main_state_.Move(kConsistencyCheckTrialLimit)) {
                main_state_.Rollback();
                if (!Expect(main_state_, "Rollback", i)) return false;
            }

            if (!main_state_.Move(kConsistencyCheckTrialLimit)) {
                ++skipped_count;
                continue;
            }
            plan_.CopyOperations(main_state_.GetOperationHistoryManager());
            main_state_.Commit();
            const Solution solution = main_state_.CreateSolution();
            if (!reference_state_->ImportSolution(solution, failure)) [[unlikely]] {
                logger_.warn("警告: 整合性チェック失敗 iteration={} 主状態の解を全構築できませんでした。\n{}", i,
                             FormatInfeasibilityReport(*failure));
                return false;
            }
            if (!Expect(main_state_, "差分の連鎖", i)) return false;

            if (!replay_state_->Move(plan_)) {
                logger_.warn("警告: 整合性チェック失敗 iteration={} Plan リプレイが失敗しました。", i);
                return false;
            }
            replay_state_->Commit();
            if (!Expect(*replay_state_, "Plan リプレイ", i)) return false;

            const bool is_replay_restart_iteration = std::has_single_bit(i + 1);
            if (is_replay_restart_iteration) {
                if (!replay_state_->ImportSolution(replay_state_->CreateSolution(), failure)) [[unlikely]] {
                    logger_.warn("警告: 整合性チェック失敗 iteration={} 解を取り込み直せませんでした。\n{}", i,
                                 FormatInfeasibilityReport(*failure));
                    return false;
                }
                if (!Expect(*replay_state_, "再取り込み", i)) return false;
                if (!ExpectFreshStateMatchesReference(solution, i)) return false;
            }

            ++verified_count;
            if ((i + 1) % kProgressLogInterval == 0) {
                logger_.debug("整合性チェック: {}/{} (検証 {} 回 / スキップ {} 回)", i + 1, iteration_limit,
                              verified_count, skipped_count);
            }
        }

        LogSummary(iteration_limit, verified_count, skipped_count);
        return verified_count > 0;
    }

   private:
    static constexpr std::size_t kProgressLogInterval = 100;

    bool Expect(const ModelState& state, const std::string_view stage, const std::size_t iteration) {
        return Expect(state, *reference_state_, stage, iteration);
    }

    bool Expect(const ModelState& state, const ModelState& expected_state, const std::string_view stage,
                const std::size_t iteration) {
        return ExpectSameVars(state, expected_state, stage, iteration) &&
               ExpectSameSubscriptions(state, expected_state, stage, iteration);
    }

    bool ExpectFreshStateMatchesReference(const Solution& solution, const std::size_t iteration) {
        std::optional<InfeasibilityReport> failure;
        const std::unique_ptr<ModelState> fresh_state = ModelState::Create(model_definition_, failure);
        if (!fresh_state || !fresh_state->ImportSolution(solution, failure)) [[unlikely]] {
            logger_.warn("警告: 整合性チェック失敗 iteration={} 新しい状態に解を取り込めませんでした。\n{}", iteration,
                         FormatInfeasibilityReport(*failure));
            return false;
        }
        return Expect(*reference_state_, *fresh_state, "新しい状態と比べた全構築", iteration);
    }

    bool ExpectSameVars(const ModelState& state, const ModelState& expected_state, const std::string_view stage,
                        const std::size_t iteration) {
        const VarDefManager& var_def_manager = model_definition_.GetVarDefManager();
        const VarRuntimeManager& actual = state.GetVarRuntimeManager();
        const VarRuntimeManager& expected = expected_state.GetVarRuntimeManager();
        for (const VarId var_id : var_def_manager.GetInitialVars().GetKeys()) {
            if (actual.NearEqualValue(var_id, expected)) continue;
            logger_.warn("警告: {}の整合性チェック失敗 iteration={} var={} expected={} actual={}", stage, iteration,
                         var_def_manager.GetName(var_id), expected.DescribeValue(var_id), actual.DescribeValue(var_id));
            return false;
        }
        return true;
    }

    bool ExpectSameSubscriptions(const ModelState& state, const ModelState& expected_state,
                                 const std::string_view stage, const std::size_t iteration) {
        const VarDefManager& var_def_manager = model_definition_.GetVarDefManager();
        const SubscriptionManager& actual = state.GetSubscriptionManager();
        const SubscriptionManager& expected = expected_state.GetSubscriptionManager();
        for (const VarId var_id : var_def_manager.GetInitialVars().GetKeys()) {
            CollectSortedEdges(actual.GetChildNodes(var_id), actual_edges_);
            CollectSortedEdges(expected.GetChildNodes(var_id), expected_edges_);
            if (actual_edges_ != expected_edges_) {
                logger_.warn("警告: {}の購読の整合性チェック失敗 iteration={} var={} expected=[{}] actual=[{}]", stage,
                             iteration, var_def_manager.GetName(var_id), DescribeEdges(expected_edges_),
                             DescribeEdges(actual_edges_));
                return false;
            }
        }
        return true;
    }

    static void CollectSortedEdges(const SubscriptionManager::ChildNodeList& edges, std::vector<NodeSlot>& out) {
        out.clear();
        for (const NodeSlot& edge : edges) out.push_back(edge);
        std::sort(out.begin(), out.end());
    }

    std::string DescribeEdges(const std::vector<NodeSlot>& edges) const {
        const NodeDefManager& node_def_manager = model_definition_.GetNodeDefManager();
        std::string text;
        for (const NodeSlot& edge : edges) {
            const InputSlot slot = edge.GetSlot();
            if (!text.empty()) text += ", ";
            text += node_def_manager.GetNodeName(edge.GetNodeId());
            if (slot != kNoInputSlot) text += "#" + std::to_string(slot.Channel()) + ":" + std::to_string(slot.Index());
        }
        return text;
    }

    void LogSummary(const std::size_t iteration_limit, const std::size_t verified_count,
                    const std::size_t skipped_count) const {
        if (verified_count == 0) {
            logger_.warn(
                "警告: 整合性チェック失敗 全 {} 回の試行がスキップされ、受理の手を 1 つも検証できませんでした。",
                iteration_limit);
        } else if (skipped_count * 2 > iteration_limit) {
            logger_.warn(
                "警告: 整合性チェックが完了しました。試行 {} 回中 {} 回検証 (スキップ {} "
                "回、スキップ率が高いため検証は限定的です)。",
                iteration_limit, verified_count, skipped_count);
        } else {
            logger_.info("整合性チェックが完了しました。試行 {} 回中 {} 回検証 (スキップ {} 回、不整合なし)。",
                         iteration_limit, verified_count, skipped_count);
        }
    }

    const ModelDefinition& model_definition_;
    ModelState& main_state_;
    spdlog::logger& logger_;
    std::unique_ptr<ModelState> reference_state_;
    std::unique_ptr<ModelState> replay_state_;
    OperationManager plan_;
    std::vector<NodeSlot> actual_edges_;
    std::vector<NodeSlot> expected_edges_;
};

}  // namespace raden::cbls::detail

#endif  // RADEN_CBLS_DETAIL_CONSISTENCY_VERIFIER_H
