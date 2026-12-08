#ifndef RADEN_CBLS_TABU_SEARCH_H
#define RADEN_CBLS_TABU_SEARCH_H

#include <algorithm>
#include <array>
#include <boost/unordered/unordered_flat_map.hpp>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <format>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "raden/cbls/definition.h"
#include "raden/cbls/model_state.h"
#include "raden/cbls/operation_manager.h"
#include "raden/cbls/solver_base.h"
#include "raden/cbls/solver_param_base.h"
#include "raden/cbls/tuning.h"
#include "raden/util/exception.h"
#include "raden/util/random.h"
#include "raden/util/thread_pool.h"

namespace raden {
namespace testing {
class TestAccessor;
}
namespace cbls {

/**
 * @brief タブーサーチ (TS) によるメタヒューリスティクスソルバー。単一目的関数を最小化する。
 * @note 手を採ると、その手を取り消す手 (各変数を採る前の値へ戻す手。容器では操作を逆順に逆の操作へ置き換えた手)
 *   を、テニュアの世代のあいだタブーにする。
 * @note スレッド安全性: 単一インスタンスを複数スレッドから同時操作することは想定しない。
 */
class TabuSearch : public SolverBase {
   public:
    /**
     * @brief タブーサーチ固有のパラメータ。
     * @note 各メンバの範囲の外の値 (NaN と ±Inf を含む) は、`SetParam` が raden::util::Exception で送出する。
     */
    class Param : public SolverParamBase {
       protected:
        void ValidateImpl() const override {
            if (tabu_tenure_min == 0) {
                throw raden::util::Exception("tabu_tenure_min は 1 以上である必要があります。");
            }
            if (!(tabu_tenure_min <= tabu_tenure_max)) {
                throw raden::util::Exception(
                    "tabu_tenure_max は tabu_tenure_min 以上である必要があります。"
                    "(min=" +
                    std::to_string(tabu_tenure_min) + " max=" + std::to_string(tabu_tenure_max) + ")");
            }
            if (candidates_per_gen == 0) {
                throw raden::util::Exception("candidates_per_gen は 1 以上である必要があります。");
            }
            if (!(std::isfinite(frequency_penalty_weight) && frequency_penalty_weight >= 0.0)) {
                throw raden::util::Exception(
                    "frequency_penalty_weight は 0 以上の有限値である必要があります。(value=" +
                    std::to_string(frequency_penalty_weight) + ")");
            }
            if (!(frequency_decay > 0.0 && frequency_decay <= 1.0)) {
                throw raden::util::Exception("frequency_decay は (0, 1] の範囲である必要があります。(value=" +
                                                 std::to_string(frequency_decay) + ")");
            }
            if (adaptive_tenure) {
                if (!(std::isfinite(tenure_increase_rate) && tenure_increase_rate > 1.0)) {
                    throw raden::util::Exception(
                        "tenure_increase_rate は 1.0 より大きい有限値である必要があります。(value=" +
                        std::to_string(tenure_increase_rate) + ")");
                }
                if (!(tenure_decrease_rate > 0.0 && tenure_decrease_rate < 1.0)) {
                    throw raden::util::Exception(
                        "tenure_decrease_rate は (0, 1) の範囲である必要があります。(value=" +
                        std::to_string(tenure_decrease_rate) + ")");
                }
            }
        }

       public:
        /** @brief タブーテニュア下限。1 以上。 */
        std::size_t tabu_tenure_min = 5;
        /**
         * @brief タブーテニュア上限。tabu_tenure_min 以上。
         * @note adaptive_tenure が真なら、テニュアは [tabu_tenure_min, tabu_tenure_max × 3] から引く。
         */
        std::size_t tabu_tenure_max = 10;
        /** @brief 1 世代あたりの候補評価数 (解状態の数には比例しない)。1 以上。 */
        std::size_t candidates_per_gen = 10;
        /**
         * @brief 頻度ペナルティの重み係数。0 以上の有限値。
         * @note ペナルティは最良解を更新しない候補の比較にだけ足す。最良解を更新する候補があれば、その中で目的値が
         *   最小のものを採る。
         */
        double frequency_penalty_weight = 0.1;
        /**
         * @brief 世代あたりの頻度減衰率。(0, 1] の範囲。
         * @note 1.0 で減衰なし。
         */
        double frequency_decay = 0.995;
        bool aspiration_enabled = true;
        /** @brief 無改善でリスタートするまでの世代数。0 で無効。 */
        std::size_t restart_threshold = 10000;
        /** @brief 真なら、停滞時にテニュアを拡大し、改善時に縮小する。 */
        bool adaptive_tenure = true;
        /**
         * @brief 無改善時のテニュア拡大率。無改善の世代ごとにテニュアへ掛ける。adaptive_tenure が真なら、1.0 より
         *   大きい有限値。
         */
        double tenure_increase_rate = 1.005;
        /**
         * @brief 改善時のテニュア縮小率。改善した世代ごとにテニュアへ掛ける。adaptive_tenure が真なら、(0, 1) の
         *   範囲。
         */
        double tenure_decrease_rate = 0.8;

        /** @brief 並列スレッド数。0 で hardware_concurrency、1 で逐次実行。 */
        std::size_t num_threads = 1;
    };

    class Metrics : public SolveMetricsBase {
       public:
        /** @brief 累積受理数 (最良受理)。 */
        int64_t accept_count = 0;
        /** @brief 累積タブー判定発火数 (全候補タブー時の fallback 強制採択分も含む)。 */
        int64_t tabu_hit_count = 0;
        int64_t restart_count = 0;
        double final_tenure = 0.0;
    };

    /** @brief ソルバー固有量の名前。SolveProgress::metric_values と同順。 */
    static constexpr std::array<std::string_view, 1> kMetricNames{"tabu_hit_count"};

    /**
     * @brief タブーサーチによる求解を実行する。
     * @return Optimal (最大世代に到達) / TimeLimit / TrialLimit。
     * @post `GetMetrics<Metrics>()` が本求解で記録したメトリクスを返せる状態になる。
     * @post `model_state` には発見した最良解が復元される。
     * @throws raden::util::Exception パラメータ未設定/型不一致、num_threads=0 でハードウェア並列度を判定できない
     *   場合、ワーカー `ModelState` の生成・最良解インポート失敗、メイン/ワーカーへの確定リプレイ失敗、最良解復元
     *   失敗など回復不能な契約違反時。初期解か近傍の候補の目的値が非有限値 (NaN / ±Inf) の場合 (Release でも検査
     *   する)。
     * @throws std::system_error 並列評価のスレッドを作れない場合。
     * @complexity O(max_gen × candidates_per_gen)。各候補の近傍操作は最悪 10000 回の試行で打ち切る。並列時は
     *   ワーカーの数で除算される。
     *   最良解を更新した世代では、解の写しの O(S) が加わる (S は可変決定変数の値の大きさの
     *   総和。更新は最悪で毎世代)。リスタートごとに、解状態の数 (逐次は 1、並列は W + 1) の状態への最良解の取り込み
     *   (値の写しと全構築) が加わる。
     *   想定規模はノード数 = 10²〜10⁵ (典型 10³〜10⁴)、1 候補の発火ノード数 = 1〜ノード数 (典型 10〜10²)、
     *   候補数 candidates_per_gen = 1〜10³ (典型 10〜10²)、S = 10²〜5 × 10⁶ (典型 10³〜10⁴)。
     * @note メモリは 1 状態の、W = min(実効スレッド数, candidates_per_gen) が 1 なら 1 倍、2 以上なら W + 1 倍。
     *   解状態の数は候補数に依らない。
     * @note 選ぶ候補と求解の出力 (解と目的値) は、次の例外を除いて実効スレッド数に依らない。例外: 購読の辺・選択の器の
     *   所属の列・動的グラフの隣接の並びの順に浮動小数を足し込むノードと、作業変数に記憶を持つ利用者の手では、
     *   目的値の下位ビットが実効スレッド数に依りうる。同じ入力・同じ乱数の種・同じ構成なら結果は再現する。
     * @note 求解統計 (`solve_stats`) は、メインとワーカーで起きた差分の仕事をすべて数える 1 本の軌道である
     *   (`trajectory_stats` は 1 要素で総計に等しい)。ノードの実行の数と時間 (`execution_count`・`pass_count`・
     *   `execution_time`) は実効スレッド数によって変わりうる。手の種類ごとの選出・試行成功・引き直し切れ・受理・
     *   降下の数はスレッド数に依らない。
     */
    Status Solve(const ModelDefinition& model_definition, ModelState& model_state) override {
        const auto& param = GetTypedParam<Param>();

        const SolveScope scope(*this, model_definition, model_state);
        model_state.SetOperationHistoryRecording(true);
        auto ctx = InitSolveContext(model_state, param);
        NotifySolveStart("TabuSearch", kMetricNames);

        const std::size_t n_candidates = param.candidates_per_gen;
        std::vector<raden::util::RandomEngine> candidate_rngs;
        candidate_rngs.reserve(n_candidates);
        for (std::size_t i = 0; i < n_candidates; ++i) candidate_rngs.emplace_back(Rng().DrawBits() + i);

        const std::size_t parallelism = std::min(ResolveThreadCount(param.num_threads), n_candidates);
        const std::size_t n_workers = parallelism >= 2 ? parallelism : 0;
        std::vector<std::unique_ptr<ModelState>> workers;
        workers.reserve(n_workers);
        for (std::size_t k = 0; k < n_workers; ++k) {
            auto worker = ModelState::Create(model_definition);
            if (!worker) [[unlikely]] {
                throw raden::util::Exception("ワーカー ModelState の生成に失敗しました。");
            }
            worker->GetNodeRuntimeManager().SetProfiling(model_state.GetNodeRuntimeManager().IsProfiling());
            detail::ImportSolutionOrThrow(*worker, ctx.best,
                                          "ワーカー ModelState への最良解インポートに失敗しました。");
            workers.push_back(std::move(worker));
        }
        std::vector<ModelState*> stats_sources{&model_state};
        for (const auto& worker : workers) stats_sources.push_back(worker.get());
        BeginSolveStats(stats_sources);

        const std::size_t n_lanes = std::max<std::size_t>(n_workers, 1);
        std::vector<std::unique_ptr<EvaluationLane>> lanes;
        lanes.reserve(n_lanes);
        for (std::size_t k = 0; k < n_lanes; ++k) {
            ModelState& state = n_workers == 0 ? model_state : *workers[k];
            lanes.push_back(std::make_unique<EvaluationLane>(
                state, model_definition.GetModelId(), k * n_candidates / n_lanes, (k + 1) * n_candidates / n_lanes));
        }

        std::unique_ptr<raden::util::ThreadPool> pool =
            n_workers > 1 ? std::make_unique<raden::util::ThreadPool>(n_workers) : nullptr;

        while (true) {
            if (!MoveNeighbor(model_state, workers, lanes, candidate_rngs, ctx, pool.get())) break;
            UpdateBest(model_state, ctx);
            if (ctx.improved) {
                const std::array<double, 1> metric_values{static_cast<double>(ctx.log.tabu_hit_count)};
                NotifyBestUpdated(MakeBestUpdatedProgress(ctx, metric_values));
            }
            UpdateAdaptiveTenure(ctx);
            RestartIfStagnant(model_state, workers, ctx);
            UpdateCheckpoint(ctx);
            ctx.gen++;
            if (Stop(ctx)) break;
        }

        FinalizeSolve(model_state, ctx);

        auto m = std::make_unique<Metrics>();
        m->status = ctx.status;
        m->stop_reason = ctx.stop_reason;
        m->total_search_count = static_cast<int64_t>(ctx.gen);
        m->total_elapsed_sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - ctx.start_time).count();
        m->best_found_sec = ctx.best_found_sec;
        m->best_found_gen = static_cast<int64_t>(ctx.best_found_gen);
        m->improve_count = static_cast<int64_t>(ctx.log.improve_count);
        m->initial_objective = ctx.initial_objective;
        m->best_objective = ctx.best.GetObjective().GetValue();
        m->accept_count = static_cast<int64_t>(ctx.log.accept_count);
        m->tabu_hit_count = static_cast<int64_t>(ctx.log.tabu_hit_count);
        m->restart_count = static_cast<int64_t>(ctx.restart_count);
        m->final_tenure = ctx.effective_tenure;
        m->solve_stats = CollectSolveStats();
        m->trajectory_stats.push_back(TrajectoryStats{.gen = ctx.gen, .solve_stats = m->solve_stats});
        const Metrics& metrics = *m;
        SetMetrics(std::move(m));

        NotifySolveEnd(metrics);

        return ctx.status;
    }

   private:
    friend class ::raden::testing::TestAccessor;

    struct Log {
        std::size_t accept_count = 0;
        std::size_t improve_count = 0;
        std::size_t tabu_hit_count = 0;
        std::size_t prev_accept_count = 0;
        std::size_t prev_improve_count = 0;
        double prev_elapsed_time_sec = 0.0;
    };

    struct TabuList {
        boost::unordered_flat_map<std::size_t, std::size_t> expiry_map;
        std::size_t capacity = 0;

        void Initialize(std::size_t capacity_in) {
            capacity = capacity_in;
            expiry_map.clear();
            expiry_map.reserve(capacity * 2);
        }

        bool IsTabu(std::size_t hash, std::size_t current_gen) const {
            const auto it = expiry_map.find(hash);
            return it != expiry_map.end() && it->second >= current_gen;
        }

        void Update(raden::util::RandomEngine& rng, std::size_t hash, std::size_t current_gen,
                    std::size_t tenure_min, std::size_t tenure_max) {
            const std::size_t new_expiry = current_gen + rng.DrawInt<std::size_t>(tenure_min, tenure_max);

            auto [it, inserted] = expiry_map.try_emplace(hash, new_expiry);
            if (!inserted && it->second < new_expiry) {
                it->second = new_expiry;
            }

            if (expiry_map.size() > capacity * 2) {
                boost::unordered::erase_if(expiry_map,
                                           [current_gen](const auto& kv) { return kv.second < current_gen; });
            }
        }

        void Clear() { expiry_map.clear(); }
    };

    struct FrequencyEntry {
        double value = 0.0;
        std::size_t last_gen = 0;
    };

    struct FrequencyTable {
        void Initialize(double decay) {
            entries_.clear();
            log_decay_ = std::log(decay);
            constexpr std::size_t kHalfMax = detail::kTabuFrequencyMaxEntries / 2;
            capacity_ = kHalfMax;
            if (decay < 1.0) {
                const double gens = std::ceil(std::log(detail::kTabuFrequencyNegligible * (1.0 - decay)) / log_decay_);
                if (gens < static_cast<double>(kHalfMax)) {
                    capacity_ = std::max<std::size_t>(1, static_cast<std::size_t>(gens));
                }
            }
        }

        double Decayed(std::size_t hash, std::size_t gen) const {
            const auto it = entries_.find(hash);
            return it != entries_.end() ? DecayedValue(it->second, gen) : 0.0;
        }

        void Visit(std::size_t hash, std::size_t gen) {
            auto& entry = entries_[hash];
            entry.value = DecayedValue(entry, gen) + 1.0;
            entry.last_gen = gen;
            if (entries_.size() > 2 * capacity_) Compact(gen);
        }

        std::size_t Size() const noexcept { return entries_.size(); }

        std::size_t Capacity() const noexcept { return capacity_; }

       private:
        double DecayedValue(const FrequencyEntry& entry, std::size_t gen) const {
            return entry.value * std::exp(log_decay_ * static_cast<double>(gen - entry.last_gen));
        }

        void Compact(std::size_t gen) {
            boost::unordered::erase_if(entries_, [&](const auto& kv) {
                return DecayedValue(kv.second, gen) < detail::kTabuFrequencyNegligible;
            });
            if (entries_.size() <= capacity_) return;
            std::vector<std::pair<double, std::size_t>> ranked;
            ranked.reserve(entries_.size());
            for (const auto& [hash, entry] : entries_) ranked.emplace_back(DecayedValue(entry, gen), hash);
            const auto evict = static_cast<std::ptrdiff_t>(entries_.size() - capacity_);
            std::ranges::nth_element(ranked, ranked.begin() + evict);
            for (auto it = ranked.begin(); it != ranked.begin() + evict; ++it) entries_.erase(it->second);
        }

        boost::unordered_flat_map<std::size_t, FrequencyEntry> entries_;
        double log_decay_ = 0.0;
        std::size_t capacity_ = 0;
    };

    struct SolveContext {
        const Param& param;

        std::size_t gen = 0;
        std::size_t no_improve_count = 0;
        bool accepted = false;
        bool improved = false;
        std::chrono::steady_clock::time_point start_time;
        std::size_t next_checkpoint_gen = 0;
        Objective current_objective;

        TabuList tabu_list;
        FrequencyTable frequency_table;
        double effective_tenure = 0.0;

        Solution best;
        Status status = Status::None;
        std::string stop_reason;
        double best_found_sec = 0.0;
        std::size_t best_found_gen = 0;
        double initial_objective = 0.0;
        std::size_t restart_count = 0;

        Log log;
    };

    struct CandidateSelector {
        struct OfferResult {
            bool admissible = false;
            bool fallback = false;
        };

        OfferResult Offer(std::size_t index, const Objective& objective, std::size_t hash, const SolveContext& ctx) {
            const auto& param = ctx.param;
            OfferResult result;
            const double raw = objective.GetValue();
            if (!fallback_index_ || raw < fallback_value_) {
                fallback_index_ = index;
                fallback_value_ = raw;
                result.fallback = true;
            }
            const bool is_tabu = ctx.tabu_list.IsTabu(hash, ctx.gen);
            const bool improves_best = objective < ctx.best.GetObjective();
            if (is_tabu && !(param.aspiration_enabled && improves_best)) {
                ++tabu_hit_count_;
                return result;
            }
            const double adjusted =
                improves_best ? raw : raw + param.frequency_penalty_weight * ctx.frequency_table.Decayed(hash, ctx.gen);
            if (!admissible_index_ || adjusted < admissible_value_) {
                admissible_index_ = index;
                admissible_value_ = adjusted;
                result.admissible = true;
            }
            return result;
        }

        void Merge(const CandidateSelector& later) {
            if (later.admissible_index_ && (!admissible_index_ || later.admissible_value_ < admissible_value_)) {
                admissible_index_ = later.admissible_index_;
                admissible_value_ = later.admissible_value_;
            }
            if (later.fallback_index_ && (!fallback_index_ || later.fallback_value_ < fallback_value_)) {
                fallback_index_ = later.fallback_index_;
                fallback_value_ = later.fallback_value_;
            }
            tabu_hit_count_ += later.tabu_hit_count_;
        }

        std::optional<std::size_t> Selected() const { return admissible_index_ ? admissible_index_ : fallback_index_; }

        bool SelectedIsAdmissible() const noexcept { return admissible_index_.has_value(); }

        std::size_t TabuHitCount() const noexcept { return tabu_hit_count_; }

       private:
        std::optional<std::size_t> admissible_index_;
        double admissible_value_ = 0.0;
        std::optional<std::size_t> fallback_index_;
        double fallback_value_ = 0.0;
        std::size_t tabu_hit_count_ = 0;
    };

    struct EvaluationLane {
        EvaluationLane(ModelState& state_in, ModelId model_id, std::size_t begin_in, std::size_t end_in)
            : state(&state_in), admissible_plan(model_id), fallback_plan(model_id), begin(begin_in), end(end_in) {}

        ModelState* state;
        CandidateSelector selector;
        OperationManager admissible_plan;
        OperationManager fallback_plan;
        std::size_t admissible_hash = 0;
        std::size_t fallback_hash = 0;
        std::size_t begin;
        std::size_t end;
    };

    class RecordingPause {
       public:
        explicit RecordingPause(ModelState& state) : state_(state), recording_(state.IsOperationHistoryRecording()) {
            state_.SetOperationHistoryRecording(false);
        }
        ~RecordingPause() { state_.SetOperationHistoryRecording(recording_); }
        RecordingPause(const RecordingPause&) = delete;
        RecordingPause& operator=(const RecordingPause&) = delete;
        RecordingPause(RecordingPause&&) = delete;
        RecordingPause& operator=(RecordingPause&&) = delete;

       private:
        ModelState& state_;
        bool recording_;
    };

    static void Replay(ModelState& main_state, std::vector<std::unique_ptr<ModelState>>& workers,
                       const OperationManager& saved_plan, raden::util::ThreadPool* pool) {
        auto apply = [&](ModelState& state) {
            const RecordingPause pause(state);
            if (!state.Move(saved_plan)) [[unlikely]] {
                throw raden::util::Exception("確定操作のリプレイに失敗しました。");
            }
            state.Commit();
        };
        apply(main_state);
        const std::size_t n = workers.size();
        if (pool) {
            pool->ParallelFor(n, [&](std::size_t i) { apply(*workers[i]); });
        } else {
            for (std::size_t i = 0; i < n; ++i) apply(*workers[i]);
        }
    }

    SolveContext InitSolveContext(ModelState& model_state, const Param& param) {
        SolveContext ctx{
            .param = param,
            .start_time = std::chrono::steady_clock::now(),
            .best = model_state.CreateSolution(),
        };

        ctx.effective_tenure = static_cast<double>(param.tabu_tenure_min + param.tabu_tenure_max) / 2.0;

        const std::size_t tabu_capacity = param.adaptive_tenure
                                              ? param.tabu_tenure_max * detail::kTabuAdaptiveTenureMaxFactor
                                              : param.tabu_tenure_max;
        ctx.tabu_list.Initialize(tabu_capacity);

        ctx.frequency_table.Initialize(param.frequency_decay);

        ctx.current_objective = ReadFiniteObjective(model_state);
        ctx.initial_objective = ctx.current_objective.GetValue();

        return ctx;
    }

    void FinalizeSolve(ModelState& model_state, const SolveContext& ctx) { FinalizeSolveCommon(model_state, ctx.best); }

    void UpdateTabuAndFrequency(std::size_t forward_hash, std::size_t inverse_hash, SolveContext& ctx) {
        const auto& param = ctx.param;

        std::size_t eff_min, eff_max;
        if (param.adaptive_tenure) {
            const auto center = static_cast<std::size_t>(ctx.effective_tenure);
            const std::size_t half = std::max<std::size_t>(
                1, static_cast<std::size_t>(ctx.effective_tenure * detail::kTabuTenureJitterRatio));
            eff_min = std::max(param.tabu_tenure_min, center - std::min(center, half));
            eff_max = std::min(center + half, param.tabu_tenure_max * detail::kTabuAdaptiveTenureMaxFactor);
        } else {
            eff_min = param.tabu_tenure_min;
            eff_max = param.tabu_tenure_max;
        }
        ctx.tabu_list.Update(Rng(), inverse_hash, ctx.gen, eff_min, eff_max);

        ctx.frequency_table.Visit(forward_hash, ctx.gen);
    }

    static void EvaluateLane(EvaluationLane& lane, std::vector<raden::util::RandomEngine>& candidate_rngs,
                             const SolveContext& ctx) {
        lane.selector = CandidateSelector{};
        ModelState& state = *lane.state;
        for (std::size_t i = lane.begin; i < lane.end; ++i) {
            std::swap(state.GetRng(), candidate_rngs[i]);
            const bool valid = state.Move(detail::kRootMoveTrialLimit);
            std::swap(state.GetRng(), candidate_rngs[i]);
            if (!valid) continue;
            OperationManager& history = state.GetOperationHistoryManager();
            const std::size_t hash = history.GetOperationsHash();
            const auto offered = lane.selector.Offer(i, ReadFiniteObjective(state), hash, ctx);
            if (offered.admissible) {
                lane.admissible_plan.Swap(history);
                lane.admissible_hash = hash;
            } else if (offered.fallback && !lane.selector.SelectedIsAdmissible()) {
                lane.fallback_plan.Swap(history);
                lane.fallback_hash = hash;
            }
            state.Rollback();
        }
    }

    bool MoveNeighbor(ModelState& model_state, std::vector<std::unique_ptr<ModelState>>& workers,
                      std::vector<std::unique_ptr<EvaluationLane>>& lanes,
                      std::vector<raden::util::RandomEngine>& candidate_rngs, SolveContext& ctx,
                      raden::util::ThreadPool* pool) {
        ctx.accepted = false;

        if (pool) {
            pool->ParallelFor(lanes.size(), [&](std::size_t k) { EvaluateLane(*lanes[k], candidate_rngs, ctx); });
        } else {
            for (auto& lane : lanes) EvaluateLane(*lane, candidate_rngs, ctx);
        }

        CandidateSelector selector = lanes.front()->selector;
        for (std::size_t k = 1; k < lanes.size(); ++k) selector.Merge(lanes[k]->selector);
        ctx.log.tabu_hit_count += selector.TabuHitCount();

        const std::optional<std::size_t> best_idx = selector.Selected();
        if (!best_idx) {
            ctx.stop_reason = "近傍操作が試行回数上限に到達しました";
            GetSolveLogger().warn(
                "警告: 近傍操作または採用可否述語が構造的に実行不能である可能性が高いため、"
                "モデル定義を見直してください。");
            ctx.status = Status::TrialLimit;
            return false;
        }

        const EvaluationLane& lane =
            **std::ranges::find_if(lanes, [&](const auto& candidate_lane) { return *best_idx < candidate_lane->end; });
        const bool admissible = selector.SelectedIsAdmissible();
        const OperationManager& saved_plan = admissible ? lane.admissible_plan : lane.fallback_plan;
        const std::size_t hash = admissible ? lane.admissible_hash : lane.fallback_hash;

        Replay(model_state, workers, saved_plan, pool);
        const Objective objective_after = model_state.GetObjective();
        RecordAcceptance(AcceptanceTable(0), saved_plan.GetRootNodeId(), ctx.current_objective, objective_after);
        ctx.current_objective = objective_after;

        UpdateTabuAndFrequency(hash, saved_plan.GetInverseOperationsHash(), ctx);

        ctx.accepted = true;
        return true;
    }

    void UpdateBest(const ModelState& model_state, SolveContext& ctx) const {
        if (ctx.current_objective < ctx.best.GetObjective()) {
            model_state.ExportSolutionTo(ctx.best);
            ctx.improved = true;
            ctx.no_improve_count = 0;
            ctx.best_found_sec =
                std::chrono::duration<double>(std::chrono::steady_clock::now() - ctx.start_time).count();
            ctx.best_found_gen = ctx.gen;
        } else {
            ctx.improved = false;
            ctx.no_improve_count++;
        }
    }

    void UpdateAdaptiveTenure(SolveContext& ctx) {
        if (!ctx.param.adaptive_tenure) return;

        if (ctx.improved) {
            ctx.effective_tenure *= ctx.param.tenure_decrease_rate;
        } else {
            ctx.effective_tenure *= ctx.param.tenure_increase_rate;
        }

        const double lower = static_cast<double>(ctx.param.tabu_tenure_min);
        const double upper =
            static_cast<double>(ctx.param.tabu_tenure_max) * static_cast<double>(detail::kTabuAdaptiveTenureMaxFactor);
        ctx.effective_tenure = std::clamp(ctx.effective_tenure, lower, upper);
    }

    void RestartIfStagnant(ModelState& model_state, std::vector<std::unique_ptr<ModelState>>& workers,
                           SolveContext& ctx) {
        if (ctx.param.restart_threshold == 0) return;
        if (ctx.no_improve_count < ctx.param.restart_threshold) return;

        detail::ImportSolutionOrThrow(model_state, ctx.best, "リスタート時の最良解インポートに失敗しました。");
        for (auto& worker : workers) {
            detail::ImportSolutionOrThrow(*worker, ctx.best,
                                          "リスタート時のワーカーへの最良解インポートに失敗しました。");
        }

        ctx.current_objective = model_state.GetObjective();
        ctx.tabu_list.Clear();
        ctx.no_improve_count = 0;
        ctx.effective_tenure = static_cast<double>(ctx.param.tabu_tenure_min + ctx.param.tabu_tenure_max) / 2.0;

        ctx.restart_count++;
        GetSolveLogger().debug("リスタート: 最良解から再開しました。(gen={})", ctx.gen);
    }

    bool Stop(SolveContext& ctx) {
        if (ctx.gen >= ctx.param.max_gen) {
            ctx.stop_reason = std::format("最大世代数に到達しました (max_gen={})", ctx.param.max_gen);
            ctx.status = Status::Optimal;
            return true;
        }
        if (ctx.gen == ctx.next_checkpoint_gen) {
            if (ctx.param.TimeLimitReached(std::chrono::steady_clock::now() - ctx.start_time)) {
                ctx.stop_reason = "制限時間に到達しました";
                ctx.status = Status::TimeLimit;
                return true;
            }
        }
        return false;
    }

    void UpdateCheckpoint(SolveContext& ctx) {
        if (ctx.accepted) ++ctx.log.accept_count;
        if (ctx.improved) ++ctx.log.improve_count;

        if (ctx.gen == ctx.next_checkpoint_gen) {
            ctx.next_checkpoint_gen += ctx.param.check_interval;
            const CheckpointCounters counters{ctx.log.accept_count, ctx.log.improve_count, ctx.log.prev_accept_count,
                                              ctx.log.prev_improve_count, ctx.log.prev_elapsed_time_sec};
            const auto stats =
                ComputeCheckpointStats(ctx.gen, ctx.param.check_interval, ctx.param.max_gen, counters, ctx.start_time);

            const std::array<double, 1> metric_values{static_cast<double>(ctx.log.tabu_hit_count)};
            NotifyCheckpoint(
                MakeCheckpointProgress(ctx, stats, ctx.current_objective, ctx.best.GetObjective(), metric_values));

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

#endif  // RADEN_CBLS_TABU_SEARCH_H
