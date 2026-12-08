#ifndef RADEN_CBLS_SIMULATED_ANNEALING_H
#define RADEN_CBLS_SIMULATED_ANNEALING_H

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <exception>
#include <format>
#include <functional>
#include <limits>
#include <memory>
#include <numeric>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "raden/cbls/definition.h"
#include "raden/cbls/model_state.h"
#include "raden/cbls/solver_base.h"
#include "raden/cbls/solver_param_base.h"
#include "raden/cbls/tuning.h"
#include "raden/util/exception.h"
#include "raden/util/random.h"
#include "raden/util/thread_start.h"

namespace raden {
namespace testing {
class TestAccessor;
}
namespace cbls {

/**
 * @brief シミュレーテッドアニーリング (SA) によるメタヒューリスティクスソルバー。単一目的関数を最小化する。
 * @note 単一インスタンスを複数スレッドから同時に操作しない。オブザーバへの通知は呼び出しスレッド (軌道 0) から
 *   行う。ログは全軌道のスレッドから出る (再始動と試行回数の上限での停止) ので、`SetSolveLogger` に渡す logger は
 *   sink を含めてスレッド安全であること。
 */
class SimulatedAnnealing : public SolverBase {
    static constexpr double kExpUnderflowExponent = -746.0;
    static constexpr double kAcceptRateWindowAccepts = 10.0;

   public:
    /**
     * @brief シミュレーテッドアニーリング固有のパラメータ。
     * @note 各メンバの範囲の外の値 (NaN と ±Inf を含む) は、そのメンバを使うモードでだけ `SetParam` が
     *   raden::util::Exception で送出する。
     */
    class Param : public SolverParamBase {
       public:
        /**
         * @brief 温度・冷却パラメータを自動決定するか。true は初期温度を Ben-Ameur 法で推定する auto モード、
         *        false は以下の温度・冷却パラメータを使う従来モード。
         */
        bool auto_temperature = true;
        /** @brief 初期温度決定の目標受理率 (Ben-Ameur 法)。(0, 1) の範囲。 */
        double target_accept_rate = 0.8;
        /** @brief ウォームアップ時の近傍遷移の試行回数。1 以上。 */
        std::size_t warmup_trials = 1000;
        /**
         * @brief auto モードの受理率の安全弁の閾値。(0, 1) の範囲。
         * @note 再始動が残っている冷却で、冷却の開始から ⌈10 / end_accept_rate⌉ 世代 (閾値での期待受理数が 10 件)
         *   ごとの区間で受理率を数え、閾値を下回った区間で冷却を終えて再始動する。区間は check_interval に依らない。
         *   再始動が残っていない冷却 (num_restarts = 0 を含む) は打ち切らず、max_gen の予算を使い切る。従来モードでは
         *   使わず、検証もしない。
         */
        double end_accept_rate = 0.001;

        /** @brief 最高温度 (開始温度)。従来モードで使用。正の有限値で、end_temperature より大きい。 */
        double init_temperature = 10000;
        /** @brief 最低温度 (終了温度)。従来モードで使用。正の有限値で、init_temperature より小さい。 */
        double end_temperature = 0.01;
        /** @brief 冷却定数。従来モードで使用。(0, 1) の範囲。 */
        double cooling_coef = 0.99;
        /** @brief 冷却世代間隔。従来モードで使用。1 以上。 */
        std::size_t cooling_interval = 1000;

        /**
         * @brief 1 軌道あたりの再始動 (最良解からのスケジュールの走り直し) の回数の上限。0 で再始動しない。
         * @note 1 回の冷却が終わる (auto モードは max_gen / (num_restarts + 1) 世代で終温へ届く冷却か、再始動が
         *   残っているときの受理率の安全弁、従来モードは終了温度への到達) たびに最良解へ戻り、開始温度から同じ
         *   スケジュールを走り直す。max_gen は再始動を含む 1 軌道の合計の世代数。上限は無く、max_gen 以上
         *   (`SIZE_MAX` を含む) は max_gen まで再始動を続ける (auto モードは 1 回の冷却を 1 世代とし、従来モードは
         *   変わらず終了温度への到達ごとに再始動する)。
         */
        std::size_t num_restarts = 0;
        /**
         * @brief 独立に走らせる軌道の数 (= スレッド数)。0 で hardware_concurrency。
         * @note 全軌道が同じ初期解から別の乱数列で探索し、最良の軌道の解を返す。冷却スケジュールは軌道 0 の
         *   ウォームアップで 1 度だけ推定して共有する。time_limit は全軌道で共有する締切。観測 (オブザーバの
         *   通知とチェックポイントの統計) は軌道 0 だけが受け、求解終了の Metrics は全軌道の合算と最良
         *   (軌道ごとの内訳は trajectory_stats)。メモリは解状態の軌道数倍。
         */
        std::size_t num_threads = 1;

       protected:
        void ValidateImpl() const override {
            if (auto_temperature) {
                ValidateAutoMode();
            } else {
                ValidateManualMode();
            }
        }

       private:
        void ValidateAutoMode() const {
            if (!(0 < target_accept_rate && target_accept_rate < 1)) {
                throw raden::util::Exception("target_accept_rate は (0, 1) の範囲である必要があります。(value=" +
                                                 std::to_string(target_accept_rate) + ")");
            }
            if (warmup_trials == 0) {
                throw raden::util::Exception("warmup_trials は 1 以上である必要があります。");
            }
            if (!(0 < end_accept_rate && end_accept_rate < 1)) {
                throw raden::util::Exception("end_accept_rate は (0, 1) の範囲である必要があります。(value=" +
                                                 std::to_string(end_accept_rate) + ")");
            }
        }

        void ValidateManualMode() const {
            if (!(std::isfinite(init_temperature) && init_temperature > 0)) {
                throw raden::util::Exception("init_temperature は正の有限値である必要があります。(value=" +
                                                 std::to_string(init_temperature) + ")");
            }
            if (!(std::isfinite(end_temperature) && end_temperature > 0)) {
                throw raden::util::Exception("end_temperature は正の有限値である必要があります。(value=" +
                                                 std::to_string(end_temperature) + ")");
            }
            if (!(0 < cooling_coef && cooling_coef < 1)) {
                throw raden::util::Exception(
                    "cooling_coef は (0, 1) の範囲である必要があります。(value=" + std::to_string(cooling_coef) + ")");
            }
            if (cooling_interval == 0) {
                throw raden::util::Exception("cooling_interval は 1 以上である必要があります。");
            }
            if (!(init_temperature > end_temperature)) {
                throw raden::util::Exception(
                    "init_temperature は end_temperature より大きい必要があります。(init=" +
                    std::to_string(init_temperature) + " end=" + std::to_string(end_temperature) + ")");
            }
        }
    };

    /**
     * @brief シミュレーテッドアニーリング固有の求解メトリクス。
     * @note 並列の軌道では、受理数・世代数・改善数・再始動回数は全軌道の和、最良解の発見世代と時刻・最終温度は
     *   最良の軌道の値。
     */
    class Metrics : public SolveMetricsBase {
       public:
        /** @brief 累積受理数 (悪化受理含む) */
        int64_t accept_count = 0;
        /** @brief 開始温度 (auto モードでは推定値) */
        double init_temperature = 0.0;
        double final_temperature = 0.0;
        int64_t restart_count = 0;
        /** @brief 軌道ごとの最良値 (添字 = 軌道)。要素数は trajectory_stats と同じく走らせた軌道の数。 */
        std::vector<double> trajectory_best_objectives;
    };

    /** @brief ソルバー固有量の名前。SolveProgress::metric_values と同順。 */
    static constexpr std::array<std::string_view, 1> kMetricNames{"temperature"};

    /**
     * @brief シミュレーテッドアニーリングによる求解を実行する。
     * @param model_definition model_state の問題定義。
     * @param model_state 求解後は発見した最良解 (全軌道の最良) が復元される。
     * @return Optimal / TimeLimit / TrialLimit。いずれかの軌道が TrialLimit なら TrialLimit、
     *   そうでなければ軌道 0 のステータス。
     * @post GetMetrics() が本求解のメトリクスを返す。
     * @throws raden::util::Exception パラメータ未設定/型不一致、解状態の生成や最良解の復元の失敗時、
     *   num_threads=0 でハードウェア並列度を判定できない場合、auto モードでウォームアップの変化量が極端に大きく
     *   開始温度の探索区間が有限でない場合、初期解・ウォームアップ・近傍の候補の目的値が非有限値 (NaN / ±Inf) の
     *   場合 (Release でも検査する)。軌道のスレッドで送出された例外は呼び出しスレッドへ再送出する。
     * @throws std::system_error 軌道のスレッドを作れない場合。
     * @complexity 軌道ごとに auto モードは O(max_gen) 世代 (加えて軌道 0 でウォームアップ O(warmup_trials)
     *   サンプル)。手動モードは軌道ごとに
     *   O(min(max_gen, cooling_interval × ⌈ln(end_temperature / init_temperature) / ln(cooling_coef)⌉ ×
     *   (num_restarts + 1))) 世代。
     *   各世代・各サンプルの近傍操作は最悪 detail::kRootMoveTrialLimit 回の試行で打ち切り、打ち切った時点で
     *   Status::TrialLimit として終了する。最良解を更新した世代では、解の写しの O(S) が
     *   加わる (S は可変決定変数の値の大きさの総和。更新は最悪で毎世代)。再始動と軌道 i>=1 の生成は全構築
     *   O(ノード数) 1 回。
     *   想定規模はノード数 = 10²〜10⁵ (典型 10³〜10⁴)、1 世代の発火ノード数 = 1〜ノード数 (典型 10〜10²)、
     *   S = 10²〜5 × 10⁶ (典型 10³〜10⁴)。
     * @note 求解統計 (`solve_stats`) は軌道ごとに数え (`trajectory_stats` の添字 = 軌道)、軌道 0 には自動温度の
     *   ウォームアップの試行も含む。求解の開始より前に `model_state` で行った試行は含まない。
     */
    Status Solve(const ModelDefinition& model_definition, ModelState& model_state) override {
        const auto& param = GetTypedParam<Param>();
        const std::size_t trajectories = ResolveThreadCount(param.num_threads);
        const auto start_time = std::chrono::steady_clock::now();
        std::atomic<bool> abort{false};

        const SolveScope scope(*this, model_definition, model_state);
        model_state.SetOperationHistoryRecording(false);
        auto ctx = InitSolveContext(model_state, param, Rng(), start_time, trajectories > 1 ? &abort : nullptr);
        NotifySolveStart("SimulatedAnnealing", kMetricNames);

        const std::array<ModelState*, 1> stats_states{&model_state};
        BeginSolveStats(stats_states);

        bool searchable = true;
        if (param.auto_temperature) {
            searchable = Warmup(model_state, ctx);
            ctx.log.estimated_end_gen = param.max_gen;
        } else {
            ctx.log.ComputeEstimatedEndGen(ctx.schedule, param.num_restarts, param.max_gen);
        }
        ctx.next_cooling_gen = ctx.schedule.cooling_interval;

        std::vector<std::unique_ptr<ModelState>> states;
        std::vector<raden::util::RandomEngine> engines;
        states.reserve(trajectories);
        engines.reserve(trajectories);
        for (std::size_t i = 1; searchable && i < trajectories; ++i) {
            auto state = ModelState::Create(model_definition);
            if (!state) [[unlikely]] {
                throw raden::util::Exception("軌道の ModelState の生成に失敗しました。");
            }
            state->SetRandomSeed(Rng().DrawBits());
            state->GetNodeRuntimeManager().SetProfiling(model_state.GetNodeRuntimeManager().IsProfiling());
            state->SetOperationHistoryRecording(false);
            detail::ImportSolutionOrThrow(*state, ctx.best, "軌道の ModelState への初期解インポートに失敗しました。");
            states.push_back(std::move(state));
            engines.emplace_back(Rng().DrawBits());
        }

        ctx.acceptance = &AcceptanceTable(0);
        std::vector<Trajectory> others;
        others.reserve(states.size());
        for (std::size_t i = 0; i < states.size(); ++i) {
            const std::size_t stats_index = AddStatsTrajectory(*states[i]);
            others.push_back(Trajectory{.ctx = InitSolveContext(*states[i], param, engines[i], start_time, &abort)});
            CopySchedule(ctx, others.back().ctx);
            others.back().ctx.acceptance = &AcceptanceTable(stats_index);
        }

        if (searchable) {
            RunTrajectories(model_state, ctx, states, others, abort);
        }

        const std::size_t best_index = SelectBest(ctx, others);
        const SolveContext& best_ctx = (best_index == 0) ? ctx : others[best_index - 1].ctx;
        FinalizeSolve(model_state, best_ctx);

        auto m = std::make_unique<Metrics>();
        m->status = ctx.status;
        m->stop_reason = ctx.stop_reason;
        m->total_search_count = static_cast<int64_t>(ctx.gen);
        m->total_elapsed_sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - start_time).count();
        m->best_found_sec = best_ctx.best_found_sec;
        m->best_found_gen = static_cast<int64_t>(best_ctx.best_found_gen);
        m->improve_count = static_cast<int64_t>(ctx.log.improve_count);
        m->initial_objective = ctx.initial_objective;
        m->best_objective = best_ctx.best.GetObjective().GetValue();
        m->accept_count = static_cast<int64_t>(ctx.log.accept_count);
        m->init_temperature = ctx.schedule.init_temperature;
        m->final_temperature = best_ctx.temperature;
        m->restart_count = static_cast<int64_t>(ctx.restart_count);
        m->trajectory_best_objectives.push_back(ctx.best.GetObjective().GetValue());
        m->trajectory_stats.push_back(TrajectoryStats{.gen = ctx.gen, .solve_stats = CollectTrajectoryStats(0)});

        for (std::size_t i = 0; i < others.size(); ++i) {
            const SolveContext& other = others[i].ctx;
            if (other.status == Status::TrialLimit) {
                m->status = Status::TrialLimit;
                m->stop_reason = other.stop_reason;
            }
            m->total_search_count += static_cast<int64_t>(other.gen);
            m->improve_count += static_cast<int64_t>(other.log.improve_count);
            m->accept_count += static_cast<int64_t>(other.log.accept_count);
            m->restart_count += static_cast<int64_t>(other.restart_count);
            m->trajectory_best_objectives.push_back(other.best.GetObjective().GetValue());
            m->trajectory_stats.push_back(
                TrajectoryStats{.gen = other.gen, .solve_stats = CollectTrajectoryStats(i + 1)});
        }
        m->solve_stats = CollectSolveStats();
        const Metrics& metrics = *m;
        SetMetrics(std::move(m));

        NotifySolveEnd(metrics);

        return metrics.status;
    }

   private:
    friend class ::raden::testing::TestAccessor;

    struct CoolingSchedule {
        double init_temperature = 0.0;
        double end_temperature = 0.0;
        double cooling_coef = 0.0;
        std::size_t cooling_interval = 0;
    };

    struct Log {
        std::size_t estimated_end_gen = 0;
        std::size_t accept_count = 0;
        std::size_t improve_count = 0;
        std::size_t prev_accept_count = 0;
        std::size_t prev_improve_count = 0;
        double prev_elapsed_time_sec = 0;

        void ComputeEstimatedEndGen(const CoolingSchedule& schedule, const std::size_t num_restarts,
                                    const std::size_t max_gen) {
            if (schedule.cooling_coef > 0 && schedule.cooling_coef < 1 && schedule.cooling_interval > 0) {
                const double coolings = std::ceil(std::log(schedule.end_temperature / schedule.init_temperature) /
                                                  std::log(schedule.cooling_coef));
                const double gens = coolings * static_cast<double>(schedule.cooling_interval) *
                                    (static_cast<double>(num_restarts) + 1.0);
                // 表現範囲外・非有限の浮動小数から整数への変換は未定義動作なので、[0, max_gen) の値だけ落とす
                estimated_end_gen =
                    (gens >= 0 && gens < static_cast<double>(max_gen)) ? static_cast<std::size_t>(gens) : max_gen;
            }
        }
    };

    struct SolveContext {
        const Param& param;
        raden::util::RandomEngine& rng;
        SolveStats* acceptance;
        const std::atomic<bool>* abort;

        std::size_t gen = 0;
        double temperature = 0.0;
        bool accepted = false;
        bool improved = false;
        std::chrono::steady_clock::time_point start_time;
        CoolingSchedule schedule{};
        std::size_t next_checkpoint_gen = 0;
        std::size_t next_cooling_gen = 0;
        Objective current_objective;

        Solution best;
        Status status = Status::None;
        std::string stop_reason;
        double best_found_sec = 0.0;
        std::size_t best_found_gen = 0;
        double initial_objective = 0.0;

        std::size_t run_gens = 0;
        std::size_t run_start_gen = 0;
        std::size_t restart_count = 0;

        std::size_t accept_window_gens = 0;
        std::size_t accept_window_start_gen = 0;
        std::size_t accept_window_start_count = 0;

        Log log;
    };

    struct Trajectory {
        SolveContext ctx;
    };

    SolveContext InitSolveContext(ModelState& model_state, const Param& param, raden::util::RandomEngine& rng,
                                  const std::chrono::steady_clock::time_point start_time,
                                  const std::atomic<bool>* abort) {
        SolveContext ctx{
            .param = param,
            .rng = rng,
            .acceptance = nullptr,
            .abort = abort,
            .start_time = start_time,
            .best = model_state.CreateSolution(),
        };
        ctx.run_gens = RunGenerations(param);

        if (param.auto_temperature) {
            ctx.temperature = 0.0;
            ctx.accept_window_gens = AcceptRateWindowGens(param);
        } else {
            InitManualSchedule(ctx, param);
        }

        ctx.current_objective = ReadFiniteObjective(model_state);
        ctx.initial_objective = ctx.current_objective.GetValue();

        return ctx;
    }

    static void CopySchedule(const SolveContext& from, SolveContext& to) {
        to.temperature = from.temperature;
        to.schedule = from.schedule;
        to.next_cooling_gen = from.next_cooling_gen;
        to.log.estimated_end_gen = from.log.estimated_end_gen;
    }

    void FinalizeSolve(ModelState& model_state, const SolveContext& ctx) { FinalizeSolveCommon(model_state, ctx.best); }

    static void InitManualSchedule(SolveContext& ctx, const Param& param) {
        ctx.temperature = param.init_temperature;
        ctx.schedule.init_temperature = param.init_temperature;
        ctx.schedule.end_temperature = param.end_temperature;
        ctx.schedule.cooling_coef = param.cooling_coef;
        ctx.schedule.cooling_interval = param.cooling_interval;
    }

    void RunTrajectories(ModelState& model_state, SolveContext& ctx, std::vector<std::unique_ptr<ModelState>>& states,
                         std::vector<Trajectory>& others, std::atomic<bool>& abort) {
        std::vector<std::exception_ptr> errors(others.size() + 1);
        {
            std::vector<std::jthread> threads;
            threads.reserve(others.size());
            try {
                for (std::size_t i = 0; i < others.size(); ++i) {
                    threads.push_back(util::StartThread<std::jthread>([this, &states, &others, &errors, &abort, i] {
                        try {
                            RunTrajectory(*states[i], others[i].ctx, false, abort);
                        } catch (...) {
                            errors[i + 1] = std::current_exception();
                            abort.store(true, std::memory_order_relaxed);
                        }
                    }));
                }
            } catch (...) {
                abort.store(true, std::memory_order_relaxed);
                throw;
            }
            try {
                RunTrajectory(model_state, ctx, true, abort);
            } catch (...) {
                errors[0] = std::current_exception();
                abort.store(true, std::memory_order_relaxed);
            }
        }
        for (const std::exception_ptr& error : errors) {
            if (error) std::rethrow_exception(error);
        }
    }

    void RunTrajectory(ModelState& model_state, SolveContext& ctx, const bool observed, std::atomic<bool>& abort) {
        while (true) {
            if (!MoveNeighbor(model_state, ctx)) break;
            UpdateBest(model_state, ctx);
            if (observed && ctx.improved) {
                const std::array<double, 1> metric_values{ctx.temperature};
                NotifyBestUpdated(MakeBestUpdatedProgress(ctx, metric_values));
            }
            UpdateCheckpoint(ctx, observed);
            CoolingTemperature(ctx);
            ctx.gen++;
            const StopKind stop = Stop(ctx);
            if (stop == StopKind::kFinal) break;
            if (stop == StopKind::kRunEnd && !Restart(model_state, ctx)) break;
        }
        if (ctx.status == Status::TrialLimit) {
            abort.store(true, std::memory_order_relaxed);
        }
    }

    static std::size_t SelectBest(const SolveContext& ctx, const std::vector<Trajectory>& others) {
        std::size_t best_index = 0;
        Objective best_objective = ctx.best.GetObjective();
        for (std::size_t i = 0; i < others.size(); ++i) {
            if (others[i].ctx.best.GetObjective() < best_objective) {
                best_objective = others[i].ctx.best.GetObjective();
                best_index = i + 1;
            }
        }
        return best_index;
    }

    bool Warmup(ModelState& model_state, SolveContext& ctx) {
        std::vector<double> worsening_deltas;
        std::vector<double> abs_deltas;

        for (std::size_t i = 0; i < ctx.param.warmup_trials; ++i) {
            if (!model_state.Move(detail::kRootMoveTrialLimit)) {
                StopOnTrialLimit(ctx);
                return false;
            }

            const double delta = ReadFiniteObjective(model_state).GetValue() - ctx.current_objective.GetValue();

            if (delta != 0.0) {
                abs_deltas.push_back(std::abs(delta));
            }
            if (delta > 0) {
                worsening_deltas.push_back(delta);
            }

            model_state.Rollback();
        }

        const double t0 = ComputeInitTemperature(worsening_deltas, abs_deltas, ctx.param.target_accept_rate);

        const double t_end = t0 * detail::kSaAutoEndTemperatureRatio;

        double cooling_coef;
        if (t0 > 0.0 && ctx.run_gens > 1) {
            cooling_coef = std::exp(std::log(t_end / t0) / static_cast<double>(ctx.run_gens));
            cooling_coef =
                std::max(detail::kSaAutoCoolingCoefMin, std::min(cooling_coef, detail::kSaAutoCoolingCoefMax));
        } else {
            cooling_coef = detail::kSaAutoCoolingCoefFallback;
        }

        ctx.temperature = t0;
        ctx.schedule.init_temperature = t0;
        ctx.schedule.end_temperature = t_end;
        ctx.schedule.cooling_coef = cooling_coef;
        ctx.schedule.cooling_interval = 1;

        LogWarmupResult(ctx, worsening_deltas, abs_deltas);
        return true;
    }

    static double ComputeInitTemperature(const std::vector<double>& worsening_deltas,
                                         const std::vector<double>& abs_deltas, double target_accept_rate) {
        if (!worsening_deltas.empty()) {
            return BenAmeurBinarySearch(worsening_deltas, target_accept_rate);
        }

        if (!abs_deltas.empty()) {
            return BenAmeurBinarySearch(abs_deltas, target_accept_rate);
        }

        return 0.0;
    }

    static double BenAmeurBinarySearch(const std::vector<double>& deltas, double target_accept_rate) {
        if (deltas.empty()) {
            return 0.0;
        }

        const double min_delta = *std::min_element(deltas.begin(), deltas.end());
        const double max_delta = *std::max_element(deltas.begin(), deltas.end());

        const double log_inverse_target = -std::log(target_accept_rate);
        double t_low = min_delta / log_inverse_target;
        double t_high = max_delta / log_inverse_target;
        if (!std::isfinite(t_high)) [[unlikely]] {
            throw raden::util::Exception(std::format(
                "自動温度の探索区間が double で表せません (最大の変化量={}, target_accept_rate={})。目的関数の重みを"
                "見直してください。",
                max_delta, target_accept_rate));
        }
        const auto midpoint = [](double low, double high) { return low + (high - low) / 2.0; };

        for (int iter = 0; iter < 100; ++iter) {
            const double t_mid = midpoint(t_low, t_high);

            double accept_sum = 0.0;
            for (const double d : deltas) {
                accept_sum += std::exp(-d / t_mid);
            }
            const double accept_ratio = accept_sum / static_cast<double>(deltas.size());

            if (std::abs(accept_ratio - target_accept_rate) < 0.001) {
                return t_mid;
            }

            if (accept_ratio > target_accept_rate) {
                t_high = t_mid;
            } else {
                t_low = t_mid;
            }
        }

        return midpoint(t_low, t_high);
    }

    void LogWarmupResult(const SolveContext& ctx, const std::vector<double>& worsening_deltas,
                         const std::vector<double>& abs_deltas) {
        const char* suffix = (worsening_deltas.empty() && !abs_deltas.empty())  ? " *fallback*"
                             : (worsening_deltas.empty() && abs_deltas.empty()) ? " *no_samples*"
                                                                                : "";
        GetSolveLogger().debug(
            "ウォームアップ完了:"
            " t0={} t_end={} cooling_coef={} cooling_interval={}"
            " (samples: worsening={} total={}{})",
            ctx.schedule.init_temperature, ctx.schedule.end_temperature, ctx.schedule.cooling_coef,
            ctx.schedule.cooling_interval, worsening_deltas.size(), abs_deltas.size(), suffix);
    }

    void StopOnTrialLimit(SolveContext& ctx) {
        ctx.stop_reason = "近傍操作が試行回数上限に到達しました";
        GetSolveLogger().warn(
            "警告: 近傍操作または採用可否述語が構造的に実行不能である可能性が高いため、"
            "モデル定義を見直してください。");
        ctx.status = Status::TrialLimit;
    }

    bool MoveNeighbor(ModelState& model_state, SolveContext& ctx) {
        if (!model_state.Move(detail::kRootMoveTrialLimit)) {
            StopOnTrialLimit(ctx);
            return false;
        }

        const Objective next_objective = ReadFiniteObjective(model_state);

        if (IsAccept(ctx.current_objective, next_objective, ctx)) {
            RecordAcceptance(*ctx.acceptance, model_state.GetOperationHistoryManager().GetRootNodeId(),
                             ctx.current_objective, next_objective);
            model_state.Commit();
            ctx.current_objective = next_objective;
            ctx.accepted = true;
        } else {
            model_state.Rollback();
            ctx.accepted = false;
        }

        return true;
    }

    static bool IsAccept(const Objective& current_eval, const Objective& next_eval, SolveContext& ctx) {
        const double delta = next_eval.GetValue() - current_eval.GetValue();
        if (delta <= 0.0) {
            return true;
        }

        if (ctx.temperature > 0.0) {
            const double exponent = -delta / ctx.temperature;
            const double u = ctx.rng.DrawReal(0.0, 1.0);
            return exponent >= kExpUnderflowExponent && std::exp(exponent) > u;
        }

        return false;
    }

    static void UpdateBest(const ModelState& model_state, SolveContext& ctx) {
        if (ctx.current_objective < ctx.best.GetObjective()) {
            model_state.ExportSolutionTo(ctx.best);
            ctx.improved = true;
            ctx.best_found_sec =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - ctx.start_time).count();
            ctx.best_found_gen = ctx.gen;
        } else {
            ctx.improved = false;
        }
    }

    static void CoolingTemperature(SolveContext& ctx) {
        if (ctx.gen + 1 == ctx.next_cooling_gen) {
            ctx.next_cooling_gen += ctx.schedule.cooling_interval;
            if (ctx.temperature > 0.0) {
                ctx.temperature *= ctx.schedule.cooling_coef;
            }
        }
    }

    static std::size_t AcceptRateWindowGens(const Param& param) noexcept {
        const double gens = std::ceil(kAcceptRateWindowAccepts / param.end_accept_rate);
        return gens < static_cast<double>(param.max_gen) ? static_cast<std::size_t>(gens) : param.max_gen;
    }

    static std::size_t RunGenerations(const Param& param) noexcept {
        if (param.num_restarts >= param.max_gen) return 1;
        return std::max<std::size_t>(1, param.max_gen / (param.num_restarts + 1));
    }

    enum class StopKind {
        kContinue,
        kRunEnd,
        kFinal,
    };

    static StopKind Stop(SolveContext& ctx) {
        if (ctx.gen >= ctx.param.max_gen) {
            ctx.stop_reason = std::format("最大世代数に到達しました (max_gen={})", ctx.param.max_gen);
            ctx.status = Status::Optimal;
            return StopKind::kFinal;
        }
        if (ctx.gen == ctx.next_checkpoint_gen) {
            if (ctx.param.TimeLimitReached(std::chrono::steady_clock::now() - ctx.start_time)) {
                ctx.stop_reason = "制限時間に到達しました";
                ctx.status = Status::TimeLimit;
                return StopKind::kFinal;
            }
            if (ctx.abort != nullptr && ctx.abort->load(std::memory_order_relaxed)) {
                ctx.stop_reason = "他の軌道の失敗で停止しました";
                ctx.status = Status::Optimal;
                return StopKind::kFinal;
            }
        }
        if (ctx.temperature > 0.0 && ctx.temperature <= ctx.schedule.end_temperature) {
            ctx.stop_reason = "終了温度に到達しました";
            ctx.status = Status::Optimal;
            return StopKind::kRunEnd;
        }
        if (ctx.param.auto_temperature) {
            if (ctx.gen - ctx.run_start_gen >= ctx.run_gens) {
                ctx.stop_reason = "冷却を終えました";
                ctx.status = Status::Optimal;
                return StopKind::kRunEnd;
            }
            if (ctx.restart_count < ctx.param.num_restarts &&
                ctx.gen - ctx.accept_window_start_gen >= ctx.accept_window_gens) {
                const double accept_rate = static_cast<double>(ctx.log.accept_count - ctx.accept_window_start_count) /
                                           static_cast<double>(ctx.accept_window_gens);
                if (accept_rate < ctx.param.end_accept_rate) {
                    ctx.stop_reason =
                        std::format("受理率が閾値を下回りました (accept_rate={:.2f}%)", accept_rate * 100.0);
                    ctx.status = Status::Optimal;
                    return StopKind::kRunEnd;
                }
                ctx.accept_window_start_gen = ctx.gen;
                ctx.accept_window_start_count = ctx.log.accept_count;
            }
        }
        return StopKind::kContinue;
    }

    bool Restart(ModelState& model_state, SolveContext& ctx) {
        if (ctx.restart_count >= ctx.param.num_restarts) return false;

        detail::ImportSolutionOrThrow(model_state, ctx.best, "再始動時の最良解インポートに失敗しました。");
        ctx.current_objective = model_state.GetObjective();

        ctx.temperature = ctx.schedule.init_temperature;
        ctx.next_cooling_gen = ctx.gen + ctx.schedule.cooling_interval;
        ctx.run_start_gen = ctx.gen;
        ctx.accept_window_start_gen = ctx.gen;
        ctx.accept_window_start_count = ctx.log.accept_count;
        ctx.status = Status::None;
        ctx.stop_reason.clear();
        ++ctx.restart_count;
        GetSolveLogger().debug("再始動: 最良解から T={} で再開します。(gen={}, restart={})", ctx.temperature, ctx.gen,
                               ctx.restart_count);
        return true;
    }

    void UpdateCheckpoint(SolveContext& ctx, const bool observed) {
        if (ctx.accepted) ++ctx.log.accept_count;
        if (ctx.improved) ++ctx.log.improve_count;

        if (ctx.gen == ctx.next_checkpoint_gen) {
            ctx.next_checkpoint_gen += ctx.param.check_interval;
            const CheckpointCounters counters{ctx.log.accept_count, ctx.log.improve_count, ctx.log.prev_accept_count,
                                              ctx.log.prev_improve_count, ctx.log.prev_elapsed_time_sec};
            const auto stats = ComputeCheckpointStats(ctx.gen, ctx.param.check_interval, ctx.log.estimated_end_gen,
                                                      counters, ctx.start_time);

            if (observed) {
                const std::array<double, 1> metric_values{ctx.temperature};
                NotifyCheckpoint(
                    MakeCheckpointProgress(ctx, stats, ctx.current_objective, ctx.best.GetObjective(), metric_values));
            }

            ctx.log.prev_accept_count = ctx.log.accept_count;
            ctx.log.prev_improve_count = ctx.log.improve_count;
            ctx.log.prev_elapsed_time_sec = stats.elapsed_time_sec;
        }
    }

    static SolveProgress MakeCheckpointProgress(const SolveContext& ctx, const CheckpointStats& stats,
                                                const Objective& current_obj, const Objective& best_obj,
                                                std::span<const double> metric_values) {
        return SolveProgress{.gen = ctx.gen,
                             .current_objective = current_obj.GetValue(),
                             .best_objective = best_obj.GetValue(),
                             .accept_rate = stats.accept_rate,
                             .improve_rate = stats.improve_rate,
                             .elapsed_time_sec = stats.elapsed_time_sec,
                             .remaining_time_sec = stats.remaining_time_sec,
                             .has_stats = stats.has_stats,
                             .metric_values = metric_values};
    }

    static SolveProgress MakeBestUpdatedProgress(const SolveContext& ctx, std::span<const double> metric_values) {
        const double best_value = ctx.best.GetObjective().GetValue();
        return SolveProgress{.gen = ctx.gen,
                             .current_objective = best_value,
                             .best_objective = best_value,
                             .elapsed_time_sec = ctx.best_found_sec,
                             .has_stats = false,
                             .metric_values = metric_values};
    }
};

}  // namespace cbls
}  // namespace raden

#endif  // RADEN_CBLS_SIMULATED_ANNEALING_H
