#ifndef NACRE_CBLS_PROGRESS_OBSERVER_H
#define NACRE_CBLS_PROGRESS_OBSERVER_H

#include <boost/pfr/core.hpp>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include "nacre/cbls/node.h"
#include "nacre/cbls/solve_metrics.h"
#include "nacre/cbls/solve_observer.h"
#include "nacre/util/exception.h"
#include "nacre/util/filesystem.h"

namespace nacre::cbls {

namespace detail {

inline void AppendCsvField(std::string& out, std::string_view field) {
    if (field.find_first_of(",\"\r\n") == std::string_view::npos) {
        out += field;
        return;
    }
    out += '"';
    for (const char c : field) {
        if (c == '"') out += '"';
        out += c;
    }
    out += '"';
}

}  // namespace detail

/**
 * @brief チェックポイントの進捗を評価推移 CSV へ蓄積し、求解終了時に書き出す。
 *
 * 列は共通部 `Gen,Eval,Best,Accept[%],Improve[%],Time,ETA` の後ろにソルバー固有量を並べる。固有量の名前は、
 * カンマ・引用符・改行を含めば引用符で囲んで書く (RFC 4180)。
 * 受理率・改善率は割合で受け取り、百分率へ換算して書き出す。
 *
 * 数値は往復可能な精度で書き出す。
 *
 * @note 求解が例外で中断した場合、`OnSolveEnd` に到達せずバッファは書き出されない。
 */
class CsvProgressObserver final : public SolveObserver {
   public:
    /** @brief 空パスを与えると書き出さない。 */
    explicit CsvProgressObserver(std::filesystem::path output_path) : output_path_(std::move(output_path)) {}

    /** @brief 前の求解の行を持ち越さず、ヘッダ行から蓄積し直す。 */
    void OnSolveStart(const SolveSchema& schema, const ObservationView& view) override {
        (void)view;
        buffer_ = "Gen,Eval,Best,Accept[%],Improve[%],Time,ETA";
        for (const std::string_view name : schema.metric_names) {
            buffer_ += ",";
            detail::AppendCsvField(buffer_, name);
        }
        buffer_ += "\n";
    }

    void OnCheckpoint(const SolveProgress& progress, const ObservationView& view) override {
        (void)view;
        buffer_ += std::format("{},{},{},{},{},{},{}", progress.gen, progress.current_objective,
                               progress.best_objective, progress.accept_rate * 100.0, progress.improve_rate * 100.0,
                               progress.elapsed_time_sec, progress.remaining_time_sec);
        for (const double value : progress.metric_values) {
            buffer_ += std::format(",{}", value);
        }
        buffer_ += "\n";
    }

    /**
     * @brief 蓄積したバッファを出力先へ書き出す。
     * @throws nacre::util::Exception 出力先を開けない、または書き込みに失敗した場合。
     */
    void OnSolveEnd(const SolveMetricsBase& metrics, const ObservationView& view) override {
        (void)metrics;
        (void)view;
        util::WriteDataFile(output_path_, buffer_);
    }

   private:
    const std::filesystem::path output_path_;
    std::string buffer_;
};

/**
 * @brief 観測する軌道のチェックポイントの区間ごとのノード統計を縦持ちの CSV へ蓄積し、求解終了時に書き出す。
 *
 * 1 行が 1 区間の 1 ノードで、列は `Gen,NodeId,Node,Type` の後ろに `NodeStats` の列を宣言順に並べる。
 * `Gen` の行は、前回のチェックポイントからその世代までの区間の値を持つ。最後の区間 (最後のチェックポイントから
 * 終了まで) は `Gen` を観測する軌道 (軌道 0) の世代数として求解終了時に出す。区間で全列が 0 のノードは行を省く。
 *
 * 並列に独立な軌道を走らせるソルバー (SA の `num_threads`) では、記録するのは観測する軌道 (軌道 0) の推移だけで、
 * 全行の和は `SolveMetricsBase::trajectory_stats[0].solve_stats` に一致する。他の軌道の分は含まない (1 本の軌道
 * なら `SolveMetricsBase::solve_stats` に一致する)。
 *
 * 数値は往復可能な精度で書き出す。時間の列 (`execution_time` と `trial_time_*`) はナノ秒の整数で、計測しない
 * 場合は 0 である。`trial_time_*` は Move の行の 1 試行の時間で、ノードの `execution_time` と足し合わせない。
 *
 * @note ソルバーが求解統計を採取していること (チェックポイントに `solve_stats` が載り、メトリクスの
 *       `trajectory_stats` の先頭がノード数の行を持つこと) を前提とし、満たさなければ例外で求解を止める。
 *       出力先が空パスで書き出さないときも同じ検査をする。
 * @note 求解が例外で中断した場合、`OnSolveEnd` に到達せずバッファは書き出されない。
 */
class CsvNodeStatsObserver final : public SolveObserver {
   public:
    /**
     * @brief 空の output_path では書き出さない。
     * @param measure_execution_time 時間の列を計測するか (`SolveObserver::RequiresProfiling` が返す値)。
     */
    explicit CsvNodeStatsObserver(std::filesystem::path output_path, bool measure_execution_time = false)
        : SolveObserver(measure_execution_time), output_path_(std::move(output_path)) {}

    /**
     * @brief 前回の累積を 0 に戻す。
     * @post バッファは見出し行のみを保持する状態になる (複数回求解しても持ち越さない)。
     */
    void OnSolveStart(const SolveSchema& schema, const ObservationView& view) override {
        (void)schema;
        buffer_ = "Gen,NodeId,Node,Type";
        for (const std::string_view name : NodeStatsColumnNames()) {
            buffer_ += ",";
            buffer_ += name;
        }
        buffer_ += "\n";
        previous_ = SolveStats{nacre::util::IdVector<NodeId, NodeStats>(view.GetNodeCount())};
    }

    /**
     * @brief 前回のチェックポイントからの区間の統計を追記する。
     * @throws nacre::util::Exception `solve_stats` が無い場合、行数がノード数と異なる場合、または前回の
     *         チェックポイントの累積より小さい列を持つ場合 (出力先が空パスでも送出する)。
     */
    void OnCheckpoint(const SolveProgress& progress, const ObservationView& view) override {
        if (progress.solve_stats == nullptr) [[unlikely]] {
            throw nacre::util::Exception(
                "チェックポイントに求解統計がありません。ソルバーが統計を採取していません。");
        }
        AppendInterval(progress.gen, *progress.solve_stats, view);
    }

    /**
     * @brief 観測する軌道の最後の区間の統計を追記し、バッファを出力先へ書き出す。
     * @throws nacre::util::Exception `trajectory_stats` が空の場合、その先頭の統計の行数がノード数と異なる場合、
     *         その先頭の累積が最後のチェックポイントの累積より小さい列を持つ場合 (出力先が空パスでも送出する)、
     *         または出力先を開けない・書き込みに失敗した場合。
     * @note 行の和と `metrics.solve_stats` の一致は検査しない。
     */
    void OnSolveEnd(const SolveMetricsBase& metrics, const ObservationView& view) override {
        if (metrics.trajectory_stats.empty()) [[unlikely]] {
            throw nacre::util::Exception(
                "求解メトリクスに軌道ごとの求解統計がありません。ソルバーが統計を採取していません。");
        }
        const TrajectoryStats& observed = metrics.trajectory_stats.front();
        if (observed.solve_stats.nodes.size() != view.GetNodeCount()) [[unlikely]] {
            throw nacre::util::Exception(
                std::format("観測する軌道の求解統計の行数 {} がノード数 {} と一致しません。",
                            observed.solve_stats.nodes.size(), view.GetNodeCount()));
        }
        AppendInterval(observed.gen, observed.solve_stats, view);
        util::WriteDataFile(output_path_, buffer_);
    }

   private:
    void AppendInterval(std::size_t gen, const SolveStats& cumulative, const ObservationView& view) {
        SolveStats interval = cumulative;
        interval -= previous_;
        for (const NodeId node_id : interval.nodes.GetKeys()) {
            const NodeStats& row = interval.nodes[node_id];
            if (row == NodeStats{}) continue;
            const NodeInfo info = view.GetNodeInfo(node_id);
            buffer_ += std::format("{},{},", gen, node_id.ToIndex());
            detail::AppendCsvField(buffer_, info.display_name);
            buffer_ += ",";
            buffer_ += ToLowerString(info.type);
            boost::pfr::for_each_field(row, [this](const auto& column) {
                if constexpr (std::is_same_v<std::remove_cvref_t<decltype(column)>, std::chrono::nanoseconds>) {
                    buffer_ += std::format(",{}", column.count());
                } else {
                    buffer_ += std::format(",{}", column);
                }
            });
            buffer_ += "\n";
        }
        previous_ = cumulative;
    }

    const std::filesystem::path output_path_;
    std::string buffer_;
    SolveStats previous_;
};

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_PROGRESS_OBSERVER_H
