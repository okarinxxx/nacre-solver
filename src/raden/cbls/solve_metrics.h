#ifndef RADEN_CBLS_SOLVE_METRICS_H
#define RADEN_CBLS_SOLVE_METRICS_H

#include <boost/pfr/core.hpp>
#include <boost/pfr/core_name.hpp>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "raden/cbls/definition.h"
#include "raden/cbls/node.h"
#include "raden/util/exception.h"
#include "raden/util/id_vector.h"

namespace raden::cbls {

/**
 * @brief ノード 1 つの求解統計。全列が単調に増える累積値で、区間の値は 2 時点の差で求める。
 * @note 求解に使う各解状態で起きた差分の仕事 (候補の試行・受理した手の確定の再生・ウォームアップ・並列の同期の
 *       再生) をすべて数え、全構築 (初期化・解の取り込み・リスタート) は数えない。
 */
struct NodeStats {
    /** @brief ノード関数の実行回数 (Choice は候補試行 1 回を 1 回と数える) */
    std::size_t execution_count = 0;
    /** @brief 実行のうち成功した回数 (Choice は候補を適用した回数) */
    std::size_t pass_count = 0;
    /** @brief 実行時間の合計 (プロファイリング時のみ加算) */
    std::chrono::nanoseconds execution_time{};
    /** @brief 試行のルートに選ばれた回数 (Move のみ) */
    std::size_t selection_count = 0;
    /** @brief 選ばれた試行がルートの実行と伝播をともに通った回数 (Move のみ) */
    std::size_t trial_success_count = 0;
    /**
     * @brief 選ばれた試行のうち、手の候補を上限まで引き直しても選出が成り立たず伝播しなかった (引き直し切れ)
     *        回数 (Move のみ)。
     */
    std::size_t redraw_exhausted_count = 0;
    /** @brief ソルバーが受理した回数 (Move のみ。タブー探索は採択) */
    std::size_t accepted_count = 0;
    /** @brief 受理のうち目的値が遷移前より下がった回数 (Move のみ) */
    std::size_t descent_count = 0;
    /** @brief 下がった遷移の下げ幅 (遷移前 − 遷移後) の合計 (Move のみ) */
    double descent_total = 0.0;
    /**
     * @brief 通った試行の、手の選出から伝播の終わりまでの時間の合計 (Move のみ。プロファイリング時のみ加算)。
     * @note 起動したノードの `execution_time` とは別に測った値で、`execution_time` と足し合わせない。
     */
    std::chrono::nanoseconds trial_time_ok{};
    /** @brief 伝播で棄却された試行の、手の選出から巻き戻しの終わりまでの時間の合計 (Move
     * のみ。プロファイリング時のみ加算)。 */
    std::chrono::nanoseconds trial_time_rejected{};
    /** @brief 引き直し切れの試行の、手の選出から巻き戻しの終わりまでの時間の合計 (Move
     * のみ。プロファイリング時のみ加算)。 */
    std::chrono::nanoseconds trial_time_redraw_exhausted{};

    /**
     * @brief 選ばれた試行のうち、選出は成り立ったが伝播で棄却された回数を返す (Move のみ)。
     * @throws raden::util::Exception `trial_success_count` と `redraw_exhausted_count` の和が `selection_count`
     *         を越える (選ばれた試行の内訳が合わない) 場合。
     */
    std::size_t PropagationRejectedCount() const {
        const std::size_t settled = trial_success_count + redraw_exhausted_count;
        if (!(trial_success_count <= settled && settled <= selection_count)) [[unlikely]] {
            throw raden::util::Exception(
                "選ばれた試行の内訳 (通った回数と引き直し切れの回数) が選ばれた回数を越えます。");
        }
        return selection_count - settled;
    }

    bool operator==(const NodeStats&) const = default;
};

namespace detail {

static_assert(std::is_aggregate_v<NodeStats>);

template <class Lhs, class F>
void ForEachNodeStatsColumn(Lhs& lhs, const NodeStats& rhs, F&& fn) {
    [&]<std::size_t... I>(std::index_sequence<I...>) {
        (fn(boost::pfr::get<I>(lhs), boost::pfr::get<I>(rhs)), ...);
    }(std::make_index_sequence<boost::pfr::tuple_size_v<NodeStats>>{});
}

inline void ThrowIfNodeStatsDecreased(const NodeStats& later, const NodeStats& earlier) {
    ForEachNodeStatsColumn(later, earlier, [](const auto& column, const auto& other) {
        if (!(other <= column)) [[unlikely]] {
            throw raden::util::Exception("統計の差が負になりました。前の時点の累積を後の時点から引いてください。");
        }
    });
}

}  // namespace detail

/**
 * @brief 統計の列名を宣言順に返す (出力の見出し用)。
 */
constexpr auto NodeStatsColumnNames() noexcept { return boost::pfr::names_as_array<NodeStats>(); }

inline NodeStats& operator+=(NodeStats& lhs, const NodeStats& rhs) noexcept {
    detail::ForEachNodeStatsColumn(lhs, rhs, [](auto& column, const auto& other) { column += other; });
    return lhs;
}

/**
 * @brief 後の時点の統計 lhs から前の時点の統計 rhs を列ごとに引く。
 * @throws raden::util::Exception いずれかの列で lhs が rhs より小さい (累積値の単調性に反する) 場合。
 * @note 例外保証: strong。送出時は lhs を変えない。
 */
inline NodeStats& operator-=(NodeStats& lhs, const NodeStats& rhs) {
    detail::ThrowIfNodeStatsDecreased(lhs, rhs);
    detail::ForEachNodeStatsColumn(lhs, rhs, [](auto& column, const auto& other) { column -= other; });
    return lhs;
}

/**
 * @brief 求解のノード単位の統計 (行 = ノード)。
 * @note 行数はモデルのノード数に等しい。統計を持たない (採取していない) 場合は行が 0 件である。
 */
struct SolveStats {
    raden::util::IdVector<NodeId, NodeStats> nodes;

    /**
     * @brief 統計を行ごとに足す。
     * @throws raden::util::Exception 行数が異なる場合。
     */
    SolveStats& operator+=(const SolveStats& rhs) {
        ThrowIfRowCountMismatch(rhs);
        for (const NodeId node_id : nodes.GetKeys()) nodes[node_id] += rhs.nodes[node_id];
        return *this;
    }

    /**
     * @brief 前の時点の統計 rhs を行ごとに引く。
     * @throws raden::util::Exception 行数が異なる場合、または累積値の単調性に反する場合。
     * @note 例外保証: strong。送出時はどの行も変えない。
     */
    SolveStats& operator-=(const SolveStats& rhs) {
        ThrowIfRowCountMismatch(rhs);
        for (const NodeId node_id : nodes.GetKeys())
            detail::ThrowIfNodeStatsDecreased(nodes[node_id], rhs.nodes[node_id]);
        for (const NodeId node_id : nodes.GetKeys()) nodes[node_id] -= rhs.nodes[node_id];
        return *this;
    }

    /**
     * @brief 全ノードの和を返す。
     */
    NodeStats Total() const noexcept {
        NodeStats total;
        for (const NodeStats& row : nodes) total += row;
        return total;
    }

    bool operator==(const SolveStats&) const = default;

   private:
    void ThrowIfRowCountMismatch(const SolveStats& rhs) const {
        if (nodes.size() != rhs.nodes.size()) [[unlikely]] {
            throw raden::util::Exception("統計の行数が一致しません (" + std::to_string(nodes.size()) + " と " +
                                             std::to_string(rhs.nodes.size()) + ")。");
        }
    }
};

/**
 * @brief 同じ初期解から独立に探索する 1 本の軌道の、終端での求解統計。
 * @note 並列近傍評価のワーカーは 1 本の軌道に含まれる。
 */
struct TrajectoryStats {
    /** @brief その軌道の世代数 (終端の世代) */
    std::size_t gen = 0;
    /** @brief その軌道の求解の開始から終端までの累積統計 (ウォームアップを含み、全構築を除く) */
    SolveStats solve_stats;
};

/**
 * @brief ソルバー共通の求解メトリクス。各ソルバーの Metrics はこれを派生する。
 * @post Solve() の完了後、各メンバは実測値で上書きされている (派生型の Metrics も同じ)。
 * @note 外部同期が要る。ソルバーが記録している間に並行して読まない。
 */
class SolveMetricsBase {
   public:
    SolveMetricsBase() = default;
    SolveMetricsBase(const SolveMetricsBase&) = default;
    SolveMetricsBase(SolveMetricsBase&&) = default;
    SolveMetricsBase& operator=(const SolveMetricsBase&) = default;
    SolveMetricsBase& operator=(SolveMetricsBase&&) = default;
    virtual ~SolveMetricsBase() = default;

    Status status = Status::None;
    /** @brief 探索を打ち切った理由の表示文 (機械可読な区別は status) */
    std::string stop_reason;
    /** @brief 総探索数（世代数） */
    int64_t total_search_count = 0;
    /** @brief 探索全体の経過時間 [秒] */
    double total_elapsed_sec = 0.0;
    /** @brief 最良解発見時刻 [秒]。探索開始からの経過時間 */
    double best_found_sec = 0.0;
    int64_t best_found_gen = 0;
    /** @brief 累積改善数（最良解更新回数） */
    int64_t improve_count = 0;
    double initial_objective = 0.0;
    double best_objective = 0.0;
    /** @brief 求解のノード単位の累積統計 (全軌道の和。ウォームアップを含み、全構築を除く) */
    SolveStats solve_stats;
    /**
     * @brief 軌道ごとの内訳 (添字 = 軌道。軌道 0 が `SolveObserver::OnCheckpoint` で観測する軌道)。
     * @note 要素数は走らせた軌道の数である。1 本の軌道で求解するソルバーと、SA の自動温度のウォームアップで
     *       終えたときは 1。探索せずに終えた `Model::Optimize` は世代 0・全列 0 の 1 要素。
     * @invariant 全要素の `solve_stats` の和は `solve_stats`、`gen` の和は `total_search_count` に等しい。
     */
    std::vector<TrajectoryStats> trajectory_stats;
};

}  // namespace raden::cbls

#endif  // RADEN_CBLS_SOLVE_METRICS_H
