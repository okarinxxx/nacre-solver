#ifndef RADEN_CBLS_SOLVER_BASE_H
#define RADEN_CBLS_SOLVER_BASE_H

#include <chrono>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <deque>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "spdlog/logger.h"
#include "raden/cbls/definition.h"
#include "raden/cbls/model_definition.h"
#include "raden/cbls/model_state.h"
#include "raden/cbls/solution.h"
#include "raden/cbls/solve_metrics.h"
#include "raden/cbls/solve_observer.h"
#include "raden/cbls/solver_param_base.h"
#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/random.h"

namespace raden::cbls {

/**
 * @brief cbls のソルバーの抽象基底。派生クラスは `Solve` を実装する。
 * @note 1 つのインスタンスを複数スレッドから同時に操作しない。
 */
class SolverBase {
   public:
    SolverBase() = default;

    virtual ~SolverBase() = default;

    SolverBase(const SolverBase&) = delete;
    SolverBase& operator=(const SolverBase&) = delete;
    SolverBase(SolverBase&&) = delete;
    SolverBase& operator=(SolverBase&&) = delete;

    void SetRandomSeed(std::uint64_t seed) {
        random_seed_ = seed;
        rng_.Seed(seed);
    }

    /**
     * @brief パラメータを設定する。`nullptr` は設定を消す。
     * @throws raden::util::Exception `param->Validate()` が送出した場合。
     * @note 例外保証: strong。送出時は設定も引数も変わらない。
     */
    virtual void SetParam(std::unique_ptr<SolverParamBase>&& param) {
        if (param) {
            param->Validate();
        }
        param_ = std::move(param);
    }

    /** @brief 現在設定されているパラメータを返す。未設定なら `nullptr`。 */
    const SolverParamBase* GetParam() const noexcept { return param_.get(); }

    /**
     * @brief 与えられたモデルに対して求解を実行する。
     * @param model_state 呼び出し後に更新されている可能性がある。
     * @post `GetMetrics()` が `Solve()` 実行中に記録したメトリクスを返す。
     * @throws raden::util::Exception 求解中に回復不能な契約違反を検出した場合。
     * @note 例外保証: basic。
     */
    virtual Status Solve(const ModelDefinition& model_definition, ModelState& model_state) = 0;

    /**
     * @brief 直近の求解で記録したメトリクスを返す。
     * @throws raden::util::Exception `Solve()` が一度も成功していない場合。
     */
    const SolveMetricsBase& GetMetrics() const {
        if (!metrics_) {
            throw raden::util::Exception("求解メトリクスが存在しません。Solve()実行後に取得してください。");
        }
        return *metrics_;
    }

    /**
     * @brief メトリクスを MetricsT として取り出す。
     * @throws raden::util::Exception メトリクス未設定、または `MetricsT` へキャストできない場合。
     */
    template <std::derived_from<SolveMetricsBase> MetricsT>
    const MetricsT& GetMetrics() const {
        const auto* p = dynamic_cast<const MetricsT*>(&GetMetrics());
        if (!p) {
            throw raden::util::Exception("メトリクスの型が一致しません。");
        }
        return *p;
    }

    /**
     * @brief 求解で通知するオブザーバ群を設定する。空 (既定) は観測を行わない。
     * @pre 指す先は本ソルバーの `Solve()` が返るまで生存すること。
     * @throws raden::util::Exception 要素に nullptr が含まれる場合。
     */
    void SetSolveObservers(std::span<SolveObserver* const> observers) {
        for (const SolveObserver* observer : observers) {
            if (observer == nullptr) [[unlikely]] {
                throw raden::util::Exception("SolveObserver に nullptr が含まれています。");
            }
        }
        observers_.assign(observers.begin(), observers.end());
    }

    /**
     * @brief 求解の進行メッセージの出力先を設定する。設定しなければ、進行メッセージはどこにも出ない。
     * @pre logger は sink を含めてスレッド安全である。並列の軌道を持つソルバー (SimulatedAnnealing) は、軌道の
     *   各スレッドから書く。
     * @throws raden::util::Exception logger が空の場合。
     */
    void SetSolveLogger(std::shared_ptr<spdlog::logger> logger) {
        if (!logger) [[unlikely]] {
            throw raden::util::Exception("求解の logger が空です。");
        }
        logger_ = std::move(logger);
    }

   protected:
    struct CheckpointStats {
        double accept_rate = 0.0;
        double improve_rate = 0.0;
        double elapsed_time_sec = 0.0;
        double remaining_time_sec = 0.0;
        bool has_stats = false;
    };

    struct CheckpointCounters {
        std::size_t accept_count = 0;
        std::size_t improve_count = 0;
        std::size_t prev_accept_count = 0;
        std::size_t prev_improve_count = 0;
        double prev_elapsed_time_sec = 0.0;
    };

    void BeginObservation(const ModelDefinition& model_definition, const ModelState& model_state) noexcept {
        observation_model_definition_ = &model_definition;
        observation_model_state_ = &model_state;
    }

    class SolveScope {
       public:
        SolveScope(SolverBase& solver, const ModelDefinition& model_definition, const ModelState& model_state) noexcept
            : solver_(solver) {
            solver_.BeginObservation(model_definition, model_state);
        }
        ~SolveScope() { solver_.EndSolve(); }
        SolveScope(const SolveScope&) = delete;
        SolveScope& operator=(const SolveScope&) = delete;
        SolveScope(SolveScope&&) = delete;
        SolveScope& operator=(SolveScope&&) = delete;

       private:
        SolverBase& solver_;
    };

    void BeginSolveStats(std::span<ModelState* const> states) {
        if (states.empty()) [[unlikely]] {
            throw raden::util::Exception("求解統計の軌道 0 に解状態がありません。");
        }
        stats_trajectories_.clear();
        StatsTrajectory& trajectory = stats_trajectories_.emplace_back();
        trajectory.states.reserve(states.size());
        for (ModelState* state : states) {
            state->GetNodeRuntimeManager().ResetStats();
            trajectory.states.push_back(state);
        }
        trajectory.acceptance = MakeEmptyStats(*states.front());
    }

    std::size_t AddStatsTrajectory(ModelState& state) {
        if (stats_trajectories_.empty()) [[unlikely]] {
            throw raden::util::Exception("求解統計の軌道を足す前に BeginSolveStats() を呼んでください。");
        }
        state.GetNodeRuntimeManager().ResetStats();
        StatsTrajectory& trajectory = stats_trajectories_.emplace_back();
        trajectory.states.push_back(&state);
        trajectory.acceptance = MakeEmptyStats(state);
        return stats_trajectories_.size() - 1;
    }

    SolveStats& AcceptanceTable(std::size_t trajectory) { return GetStatsTrajectory(trajectory).acceptance; }

    SolveStats CollectTrajectoryStats(std::size_t trajectory) const {
        const StatsTrajectory& target = GetStatsTrajectory(trajectory);
        SolveStats stats = target.acceptance;
        for (const ModelState* state : target.states) {
            stats += SolveStats{state->GetNodeRuntimeManager().GetNodeStats()};
        }
        return stats;
    }

    static Objective ReadFiniteObjective(const ModelState& state) {
        const Objective objective = state.GetObjective();
        if (!std::isfinite(objective.GetValue())) [[unlikely]] {
            throw raden::util::Exception("目的値が非有限値 (NaN / ±Inf) になりました。value=" +
                                             objective.ToString() + "。目的関数の式を見直してください。");
        }
        return objective;
    }

    static void RecordAcceptance(SolveStats& table, NodeId root_node_id, const Objective& before,
                                 const Objective& after) noexcept(!raden::kIsDebug) {
        NodeStats& stats = table.nodes[root_node_id];
        ++stats.accepted_count;
        const double descent = before.GetValue() - after.GetValue();
        if (descent > 0.0) {
            ++stats.descent_count;
            stats.descent_total += descent;
        }
    }

    SolveStats CollectSolveStats() const {
        if (stats_trajectories_.empty()) return {};
        SolveStats total = CollectTrajectoryStats(0);
        for (std::size_t i = 1; i < stats_trajectories_.size(); ++i) total += CollectTrajectoryStats(i);
        return total;
    }

    void FinalizeSolveCommon(ModelState& model_state, const Solution& best) {
        detail::ImportSolutionOrThrow(model_state, best, "最良解の ModelState への復元に失敗しました。");
    }

    spdlog::logger& GetSolveLogger() const noexcept { return *logger_; }

    void NotifySolveStart(std::string_view solver_name, std::span<const std::string_view> metric_names) {
        if (observers_.empty()) return;
        metric_count_ = metric_names.size();
        const SolverParamBase& param = GetTypedParam<SolverParamBase>();
        const ObservationView view = MakeObservationView();
        const SolveSchema schema{.solver_name = solver_name,
                                 .metric_names = metric_names,
                                 .random_seed = random_seed_,
                                 .max_gen = param.max_gen,
                                 .time_limit_sec = std::chrono::duration<double>(param.time_limit).count(),
                                 .profiling_enabled = observation_model_state_->GetNodeRuntimeManager().IsProfiling()};
        for (SolveObserver* observer : observers_) {
            observer->OnSolveStart(schema, view);
        }
    }

    void NotifyCheckpoint(const SolveProgress& progress) {
        if (observers_.empty()) return;
        const ObservationView view = MakeObservationView();
        ThrowIfMetricCountMismatch(progress);
        const SolveStats observed_trajectory_stats = CollectTrajectoryStats(0);
        SolveProgress progress_with_stats = progress;
        progress_with_stats.solve_stats = &observed_trajectory_stats;
        for (SolveObserver* observer : observers_) {
            observer->OnCheckpoint(progress_with_stats, view);
        }
    }

    void NotifyBestUpdated(const SolveProgress& progress) {
        if (observers_.empty()) return;
        ThrowIfMetricCountMismatch(progress);
        const ObservationView view = MakeObservationView();
        for (SolveObserver* observer : observers_) {
            observer->OnBestUpdated(progress, view);
        }
    }

    void NotifySolveEnd(const SolveMetricsBase& metrics) {
        if (observers_.empty()) return;
        const ObservationView view = MakeObservationView();
        for (SolveObserver* observer : observers_) {
            observer->OnSolveEnd(metrics, view);
        }
    }

    template <typename ParamT>
    const ParamT& GetTypedParam() const {
        auto* p = dynamic_cast<const ParamT*>(param_.get());
        if (!p) [[unlikely]] {
            throw raden::util::Exception("パラメータクラスのキャストに失敗しました。");
        }
        return *p;
    }

    static CheckpointStats ComputeCheckpointStats(std::size_t gen, std::size_t check_interval, std::size_t eta_base_gen,
                                                  const CheckpointCounters& counters,
                                                  std::chrono::steady_clock::time_point start_time) {
        CheckpointStats stats;
        stats.has_stats = (gen > 0);
        const auto elapsed = std::chrono::steady_clock::now() - start_time;
        stats.elapsed_time_sec = std::chrono::duration_cast<std::chrono::duration<double>>(elapsed).count();

        if (stats.has_stats) {
            stats.accept_rate =
                static_cast<double>(counters.accept_count - counters.prev_accept_count) / check_interval;
            stats.improve_rate =
                static_cast<double>(counters.improve_count - counters.prev_improve_count) / check_interval;
        }

        if (stats.has_stats && eta_base_gen > gen) {
            stats.remaining_time_sec =
                (eta_base_gen - gen) * ((stats.elapsed_time_sec - counters.prev_elapsed_time_sec) / check_interval);
        }

        return stats;
    }

    static std::size_t ResolveThreadCount(std::size_t requested) {
        if (requested != 0) {
            return requested;
        }
        const std::size_t hw = std::thread::hardware_concurrency();
        if (hw == 0) {
            throw raden::util::Exception(
                "std::thread::hardware_concurrency() が 0 を返しました。requested を明示指定してください。");
        }
        return hw;
    }

    struct StatsTrajectory {
        std::vector<const ModelState*> states;
        SolveStats acceptance;
    };

    static SolveStats MakeEmptyStats(const ModelState& state) {
        return SolveStats{
            raden::util::IdVector<NodeId, NodeStats>(state.GetNodeRuntimeManager().GetNodeStats().size())};
    }

    const StatsTrajectory& GetStatsTrajectory(std::size_t trajectory) const {
        if (!(trajectory < stats_trajectories_.size())) [[unlikely]] {
            throw raden::util::Exception("求解統計の軌道 " + std::to_string(trajectory) +
                                             " は登録されていません (軌道の数 " +
                                             std::to_string(stats_trajectories_.size()) + ")。");
        }
        return stats_trajectories_[trajectory];
    }

    StatsTrajectory& GetStatsTrajectory(std::size_t trajectory) {
        return const_cast<StatsTrajectory&>(std::as_const(*this).GetStatsTrajectory(trajectory));
    }

    void SetMetrics(std::unique_ptr<SolveMetricsBase> metrics) { metrics_ = std::move(metrics); }

    raden::util::RandomEngine& Rng() noexcept { return rng_; }

   private:
    void ThrowIfMetricCountMismatch(const SolveProgress& progress) const {
        if (progress.metric_values.size() != metric_count_) [[unlikely]] {
            throw raden::util::Exception(
                "ソルバー固有量の個数がスキーマと一致しません。expected=" + std::to_string(metric_count_) +
                " actual=" + std::to_string(progress.metric_values.size()));
        }
    }

    void EndSolve() noexcept {
        stats_trajectories_.clear();
        observation_model_definition_ = nullptr;
        observation_model_state_ = nullptr;
    }

    ObservationView MakeObservationView() const {
        if (observation_model_definition_ == nullptr || observation_model_state_ == nullptr) [[unlikely]] {
            throw raden::util::Exception("観測対象が未設定です。Solve() の冒頭で SolveScope を構築してください。");
        }
        return ObservationView(*observation_model_definition_, *observation_model_state_);
    }

    static std::shared_ptr<spdlog::logger> MakeSilentLogger() {
        auto logger = std::make_shared<spdlog::logger>("raden::solver");
        logger->set_level(spdlog::level::off);
        return logger;
    }

    std::shared_ptr<spdlog::logger> logger_ = MakeSilentLogger();
    std::vector<SolveObserver*> observers_;
    std::size_t metric_count_ = 0;
    const ModelDefinition* observation_model_definition_ = nullptr;
    const ModelState* observation_model_state_ = nullptr;
    std::deque<StatsTrajectory> stats_trajectories_;

    std::unique_ptr<SolverParamBase> param_;
    std::unique_ptr<SolveMetricsBase> metrics_;
    raden::util::RandomEngine rng_{0};
    std::uint64_t random_seed_ = 0;
};

}  // namespace raden::cbls

#endif  // RADEN_CBLS_SOLVER_BASE_H
