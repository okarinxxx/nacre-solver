#ifndef RADEN_DATA_REPORT_H
#define RADEN_DATA_REPORT_H

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "raden/util/exception.h"

namespace raden::data {

/** @brief 違反した行の扱い。 */
enum class Disposition : std::uint8_t {
    Error,
    Replaced,
    Dropped,
};

/** @brief 外部データの 1 値。欠損は `std::nullopt`。 */
using FieldText = std::optional<std::string>;

/**
 * @brief 1 件の違反。行そのものが無い違反 (辞書にあるのに行・セルが無い `present`) は `row` を持たず、
 *        `actual` に欠けたキーを載せる。
 */
struct Violation {
    /** @brief ファイルパスか表の名前。空は不明。 */
    std::string source;
    /** @brief 入力での位置 (0 起点)。 */
    std::optional<std::size_t> row;
    /** @brief 行の始まる物理行番号 (出どころが持つ場合)。 */
    std::optional<std::size_t> source_line;
    /** @brief `Id` の指定値、無ければ組み込み ID。 */
    std::string rule_id;
    /** @brief 関係したメンバ名 (行の規則は空)。 */
    std::vector<std::string> fields;
    /** @brief 入力の値。 */
    FieldText actual;
    /** @brief 置き換えを試みた場合だけ値を持つ。 */
    std::optional<FieldText> replaced;
    Disposition disposition;
    std::vector<std::pair<std::string, std::string>> params;
};

struct DispositionCounts {
    std::size_t error = 0;
    std::size_t replaced = 0;
    std::size_t dropped = 0;

    bool operator==(const DispositionCounts&) const = default;
};

/**
 * @brief 違反を既定の書式で 1 行のメッセージにする。
 *
 * 出どころがあればラベルの直後に `[出どころ]` と書く。
 * 位置は、物理行番号があれば「L 行目」、無ければ入力での 1 起点の順番で「N 件目」と書き、
 * どちらも無ければ (行の無い違反) 書かない。
 */
inline std::string DefaultMessage(const Violation& violation) {
    std::string message = violation.disposition == Disposition::Error ? "エラー:" : "警告:";
    if (!violation.source.empty()) {
        message += " [" + violation.source + "]";
    }
    if (violation.source_line) {
        message += " " + std::to_string(*violation.source_line) + " 行目";
    } else if (violation.row) {
        message += " " + std::to_string(*violation.row + 1) + " 件目";
    }
    for (std::size_t i = 0; i < violation.fields.size(); ++i) {
        message += i == 0 ? " 列 " : ", ";
        message += violation.fields[i];
    }
    message += ": 規則 " + violation.rule_id;
    if (!violation.params.empty()) {
        message += " (";
        for (std::size_t i = 0; i < violation.params.size(); ++i) {
            message += i == 0 ? "" : ", ";
            message += violation.params[i].first + "=" + violation.params[i].second;
        }
        message += ")";
    }
    const auto quote = [](const FieldText& text) { return text ? "'" + *text + "'" : std::string("欠損"); };
    message += " に違反 (値 " + quote(violation.actual);
    if (violation.replaced) {
        message += " を " + quote(*violation.replaced) + " に置換";
        message += violation.disposition == Disposition::Error ? "しても違反" : "";
    }
    message += violation.disposition == Disposition::Dropped ? "、行を除外)" : ")";
    return message;
}

class Sink;

/**
 * @brief 境界の違反の報告。
 *
 * `Quietly` を付けた規則の Replaced / Dropped の違反は一覧に載らず、件数だけに数えられる。
 */
class Report {
   public:
    Report() = default;

    Report(const Report&) = delete;
    Report& operator=(const Report&) = delete;
    Report(Report&&) = delete;
    Report& operator=(Report&&) = delete;

    /**
     * @brief 破棄時に、受け口の寿命と Error の確かめ忘れを検査する。
     *
     * 次のどちらかなら、標準エラーへ理由を書いて `std::abort()` する。
     * (1) 自分を指す受け口 (`Sink`。`Table` が保持するものを含む) が生きている。
     * (2) 最後に Error を記録した後に `HasErrors` / `ThrowIfErrors` / `Violations` / `Counts` の
     * どれも呼ばれていない。(2) は例外の巻き戻し中には検査しない。
     * どちらの検査も Debug と Release の両方で常に行う。
     */
    ~Report() {
        if (live_sinks_ != 0) {
            AbortWith("raden::data::Report: 受け口 (Sink、または受け口を持つ Table) が " +
                      std::to_string(live_sinks_) +
                      " 個生きたまま報告が破棄されました。表と受け口は報告より先に破棄してください。");
        }
        if (!errors_checked_ && std::uncaught_exceptions() == 0) {
            AbortWith(
                "raden::data::Report: Error の違反を HasErrors / ThrowIfErrors / Violations / Counts で"
                "確かめないまま報告が破棄されました (ThrowIfErrors の呼び忘れ)。\n" +
                ErrorSummary());
        }
    }

    /** @brief 出どころを付けて本報告へ積む受け口を作る。 */
    Sink Source(std::string source) &;

    /**
     * @brief 記録した違反を検出順に返す。
     * @post それまでの Error を確かめたことになり、破棄時の検査の対象から外れる。
     */
    std::span<const Violation> Violations() const noexcept {
        errors_checked_ = true;
        return violations_;
    }

    /**
     * @brief 規則 ID ごとの処置別件数を返す。`Quietly` の規則の分を含み、違反の無かった規則は載らない。
     * @post それまでの Error を確かめたことになり、破棄時の検査の対象から外れる。
     */
    const std::map<std::string, DispositionCounts, std::less<>>& Counts() const noexcept {
        errors_checked_ = true;
        return counts_;
    }

    /**
     * @brief Error の違反があるかを返す。
     * @post それまでの Error を確かめたことになり、破棄時の検査の対象から外れる。
     */
    bool HasErrors() const noexcept {
        errors_checked_ = true;
        return error_count_ > 0;
    }

    /**
     * @brief Error の違反があれば例外にする。
     * @post それまでの Error を確かめたことになり、破棄時の検査の対象から外れる。
     * @throws raden::util::Exception Error の違反が 1 件でもある場合。メッセージには件数と、
     *         先頭から最大 20 件を `DefaultMessage` の書式 (出どころを含む) で載せる。
     */
    void ThrowIfErrors() const {
        errors_checked_ = true;
        if (error_count_ == 0) {
            return;
        }
        throw raden::util::Exception(ErrorSummary());
    }

    void Add(Violation violation) { Add(std::move(violation), false); }

    /**
     * @brief 違反を 1 件記録する。
     * @param quiet `true` なら一覧に載せず件数だけを数える (Error には効かない)。
     */
    void Add(Violation violation, bool quiet) {
        DispositionCounts& counts = counts_[violation.rule_id];
        switch (violation.disposition) {
            case Disposition::Error:
                ++counts.error;
                ++error_count_;
                errors_checked_ = false;
                break;
            case Disposition::Replaced:
                ++counts.replaced;
                break;
            case Disposition::Dropped:
                ++counts.dropped;
                break;
        }
        if (!quiet || violation.disposition == Disposition::Error) {
            violations_.push_back(std::move(violation));
        }
    }

   private:
    friend class Sink;

    std::string ErrorSummary() const {
        constexpr std::size_t kMaxListed = 20;
        std::string listed;
        std::size_t listed_count = 0;
        for (const Violation& violation : violations_) {
            if (violation.disposition != Disposition::Error || listed_count == kMaxListed) {
                continue;
            }
            listed += "\n  " + DefaultMessage(violation);
            ++listed_count;
        }
        return "検証エラーが " + std::to_string(error_count_) + " 件あります。" + listed;
    }

    [[noreturn]] static void AbortWith(const std::string& message) noexcept {
        std::fputs(message.c_str(), stderr);
        std::fputc('\n', stderr);
        std::fflush(stderr);
        std::abort();
    }

    std::vector<Violation> violations_;
    std::map<std::string, DispositionCounts, std::less<>> counts_;
    std::size_t error_count_ = 0;
    std::size_t live_sinks_ = 0;
    mutable bool errors_checked_ = true;
};

/**
 * @brief 報告への受け口: 違反に出どころを付けて 1 つの `Report` へ積む軽い値型。
 * @note 積む先の報告より先に破棄すること。受け口が生きたまま報告を破棄すると abort する。
 */
class Sink {
   public:
    /** @brief 出どころの無い受け口を作る。 */
    Sink(Report& report) : report_(&report) { ++report_->live_sinks_; }

    Sink(Report& report, std::string source) : report_(&report), source_(std::move(source)) { ++report_->live_sinks_; }

    Sink(const Sink& other) : report_(other.report_), source_(other.source_) { ++report_->live_sinks_; }

    /** @brief 移した後の other も同じ報告を指して生き続け、破棄で生存数を減らす (出どころは未規定の値)。 */
    Sink(Sink&& other) noexcept : report_(other.report_), source_(std::move(other.source_)) { ++report_->live_sinks_; }

    Sink& operator=(const Sink& other) {
        ++other.report_->live_sinks_;
        --report_->live_sinks_;
        report_ = other.report_;
        source_ = other.source_;
        return *this;
    }

    /** @brief 移した後の other も同じ報告を指して生き続け、破棄で生存数を減らす (出どころは未規定の値)。 */
    Sink& operator=(Sink&& other) noexcept {
        ++other.report_->live_sinks_;
        --report_->live_sinks_;
        report_ = other.report_;
        source_ = std::move(other.source_);
        return *this;
    }

    ~Sink() { --report_->live_sinks_; }

    /**
     * @brief 違反を記録する。
     *
     * 違反の `source` が空なら本受け口の出どころを付ける。
     * @param quiet `true` なら一覧に載せず件数だけを数える (Error には効かない)。
     */
    void Add(Violation violation, bool quiet = false) const {
        if (violation.source.empty()) {
            violation.source = source_;
        }
        report_->Add(std::move(violation), quiet);
    }

    /** @brief 出どころが無ければ `source` を付けた受け口を、あれば自分の複製を返す。 */
    Sink WithDefault(std::string source) const { return source_.empty() ? Sink(*report_, std::move(source)) : *this; }

    /** @brief 出どころを返す。無ければ空。 */
    const std::string& Source() const noexcept { return source_; }

    Report& Target() const noexcept { return *report_; }

   private:
    Report* report_;
    std::string source_;
};

inline Sink Report::Source(std::string source) & { return Sink(*this, std::move(source)); }

}  // namespace raden::data

#endif  // RADEN_DATA_REPORT_H
