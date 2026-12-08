#ifndef NACRE_CBLS_SOLVE_REPORT_OBSERVER_H
#define NACRE_CBLS_SOLVE_REPORT_OBSERVER_H

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <vector>

#include "spdlog/spdlog.h"
#include "nacre/cbls/definition.h"
#include "nacre/cbls/solve_metrics.h"
#include "nacre/cbls/solve_observer.h"

namespace nacre::cbls {
namespace detail {

inline std::size_t DisplayWidth(std::string_view text) {
    std::size_t width = 0;
    for (const char c : text) {
        const auto byte = static_cast<unsigned char>(c);
        const bool is_utf8_continuation_byte = (byte & 0xC0) == 0x80;
        if (is_utf8_continuation_byte) {
            continue;
        }
        width += (byte < 0x80) ? 1 : 2;
    }
    return width;
}

}  // namespace detail

/**
 * @brief 探索設定・進捗表・終了サマリを logger へ出す。ソルバー固有量はスキーマの名前を列見出しにする。
 * @note 数値は丸めて出す。厳密な値は `Model::GetSolveMetrics()` と `CsvProgressObserver` で読む。
 */
class SolveReportObserver final : public SolveObserver {
   public:
    /** @pre logger は本オブザーバより長く生存する。 */
    explicit SolveReportObserver(spdlog::logger& logger) noexcept : logger_(logger) {}

    /**
     * @brief 探索の設定を 1 行出す。
     * @post 見出し行と最良更新の印は未出力の状態に戻る (同一インスタンスで複数回求解できる)。
     * @post 世代の列は max_gen の桁数以上、時間の列は制限時間の表示に 1 桁足した幅以上を持つ。制限時間の 10 倍未満の
     *   経過時間と、符号と 3 桁の指数部を含む評価値と固有量は、列からはみ出さない。
     */
    void OnSolveStart(const SolveSchema& schema, const ObservationView& view) override {
        (void)view;
        metric_names_.assign(schema.metric_names.begin(), schema.metric_names.end());
        metric_widths_.clear();
        metric_widths_.reserve(metric_names_.size());
        for (const std::string_view name : metric_names_) {
            metric_widths_.push_back(std::max(kMetricMinWidth, name.size()));
        }
        gen_width_ = std::max(detail::DisplayWidth(kGenHeader), std::format("{}", schema.max_gen).size());
        time_width_ = std::max(detail::DisplayWidth(kTimeHeader), FormatSeconds(schema.time_limit_sec).size() + 1);
        header_printed_ = false;
        best_updated_in_interval_ = false;

        logger_.info("探索:   {}  シード {}  最大世代 {}  制限時間 {:.0f}s", schema.solver_name, schema.random_seed,
                     schema.max_gen, schema.time_limit_sec);
    }

    /**
     * @brief チェックポイントの進捗を表の 1 行として出す。`has_stats` が false の区間は受理率・改善率を "-" で示す。
     * @post 直前の区間で最良解が更新されていた場合、その印は消費される。
     */
    void OnCheckpoint(const SolveProgress& progress, const ObservationView& view) override {
        (void)view;
        if (!header_printed_) {
            logger_.info("");
            logger_.info("{}", FormatHeader());
            header_printed_ = true;
        }

        std::string line = best_updated_in_interval_ ? "* " : "  ";
        best_updated_in_interval_ = false;

        AppendCell(line, std::format("{}", progress.gen), gen_width_);
        AppendCell(line, FormatSeconds(progress.elapsed_time_sec), time_width_);
        AppendCell(line, std::format("{:.4e}", progress.current_objective), kObjectiveWidth);
        AppendCell(line, std::format("{:.4e}", progress.best_objective), kObjectiveWidth);
        AppendCell(line, progress.has_stats ? std::format("{:.2f}%", progress.accept_rate * 100.0) : std::string("-"),
                   kAcceptWidth);
        AppendCell(line, progress.has_stats ? std::format("{:.3g}%", progress.improve_rate * 100.0) : std::string("-"),
                   kImproveWidth);
        for (std::size_t i = 0; i < metric_widths_.size(); ++i) {
            AppendCell(line, std::format("{:.4g}", progress.metric_values[i]), metric_widths_[i]);
        }

        TrimTrailingSeparator(line);
        logger_.info("{}", line);
    }

    /**
     * @brief 最良解の更新を控える。行は出さず、次のチェックポイント行の行頭に `*` の印を付ける。
     */
    void OnBestUpdated(const SolveProgress& progress, const ObservationView& view) override {
        (void)progress;
        (void)view;
        best_updated_in_interval_ = true;
    }

    /**
     * @brief 探索の終了理由と結果をサマリとして出す。
     */
    void OnSolveEnd(const SolveMetricsBase& metrics, const ObservationView& view) override {
        (void)view;
        logger_.info("");
        logger_.info("探索終了: {}", metrics.stop_reason.empty() ? "終了条件に到達しました" : metrics.stop_reason);
        logger_.info("状態: {}   最良値 {:.4e}{}", StatusToString(metrics.status), metrics.best_objective,
                     FormatImprovement(metrics));
        logger_.info("      最良解 {:.2f}s / 第 {} 世代   総世代 {}   総時間 {:.2f}s", metrics.best_found_sec,
                     metrics.best_found_gen, metrics.total_search_count, metrics.total_elapsed_sec);
    }

   private:
    static constexpr std::string_view kGenHeader = "世代";
    static constexpr std::string_view kTimeHeader = "時間";
    static constexpr std::size_t kObjectiveWidth = 12;
    static constexpr std::size_t kAcceptWidth = 7;
    static constexpr std::size_t kImproveWidth = 9;
    static constexpr std::size_t kMetricMinWidth = 11;

    static constexpr std::string_view kColumnSeparator = "  ";

    static void AppendCell(std::string& line, std::string_view text, std::size_t width) {
        const std::size_t text_width = detail::DisplayWidth(text);
        if (text_width < width) {
            line.append(width - text_width, ' ');
        }
        line += text;
        line += kColumnSeparator;
    }

    static std::string FormatSeconds(double seconds) { return std::format("{:.2f}s", seconds); }

    static void TrimTrailingSeparator(std::string& line) {
        while (!line.empty() && line.back() == ' ') {
            line.pop_back();
        }
    }

    std::string FormatHeader() const {
        std::string header = "  ";
        AppendCell(header, kGenHeader, gen_width_);
        AppendCell(header, kTimeHeader, time_width_);
        AppendCell(header, "評価値", kObjectiveWidth);
        AppendCell(header, "最良値", kObjectiveWidth);
        AppendCell(header, "受理率", kAcceptWidth);
        AppendCell(header, "改善率", kImproveWidth);
        for (std::size_t i = 0; i < metric_names_.size(); ++i) {
            AppendCell(header, metric_names_[i], metric_widths_[i]);
        }
        TrimTrailingSeparator(header);
        return header;
    }

    static std::string FormatImprovement(const SolveMetricsBase& metrics) {
        const double initial = metrics.initial_objective;
        if (initial == 0.0) {
            return std::format(" (初期値 {:.4e})", initial);
        }
        const double rate = (initial - metrics.best_objective) / std::abs(initial) * 100.0;
        return std::format(" (初期値 {:.4e} から {:.1f}% 改善)", initial, rate);
    }

    spdlog::logger& logger_;
    std::vector<std::string_view> metric_names_;
    std::vector<std::size_t> metric_widths_;
    std::size_t gen_width_ = 0;
    std::size_t time_width_ = 0;
    bool header_printed_ = false;
    bool best_updated_in_interval_ = false;
};

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_SOLVE_REPORT_OBSERVER_H
