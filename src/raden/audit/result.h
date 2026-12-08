#ifndef RADEN_AUDIT_RESULT_H
#define RADEN_AUDIT_RESULT_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "raden/util/display_format.h"
#include "raden/util/variant_visitor.h"

namespace raden::audit {

namespace detail {

inline std::uint64_t MagnitudeOf(std::int64_t value) noexcept {
    return value < 0 ? std::uint64_t{0} - static_cast<std::uint64_t>(value) : static_cast<std::uint64_t>(value);
}

inline std::string FormatInt(std::int64_t value) { return (value < 0 ? "−" : "") + std::to_string(MagnitudeOf(value)); }

}  // namespace detail

enum class UnevaluableReason : std::uint8_t {
    OutOfRange,
    DivisionByZero,
    Overflow,
    NonFinite,
    PrecisionLoss,
    NoValue,
    UnknownName,
    ReversedInterval,
};

struct DomainKey {
    std::string domain;
    std::size_t key;
    /** @brief 定義域を辞書で登録していれば元のキーの文字列、無ければ `<定義域> #<密な添字>` */
    std::string key_name;

    bool operator==(const DomainKey&) const = default;
};

struct ListItem {
    /** @brief 外側の束縛を代入した並びの式 (例: `経路[車両A]`) */
    std::string list;
    std::size_t key;
    std::string key_name;

    bool operator==(const ListItem&) const = default;
};

/** @brief 整数の範囲 `[begin, end)` の位置 */
struct IntegerPosition {
    std::int64_t begin;
    std::int64_t end;
    std::int64_t value;

    bool operator==(const IntegerPosition&) const = default;
};

/** @brief 出力の行の表の行の位置 */
struct RowPosition {
    std::string rows;
    /** @brief 表のベクタの 0 起点の位置 (判定の文の `<表>[<位置>]` と同じ数) */
    std::int64_t position;
    /** @brief `Rows` に渡した、行を名指す列の `<列> = <値>` を `, ` で繋いだもの。列を渡していなければ空 */
    std::string label;

    bool operator==(const RowPosition&) const = default;
};

struct Binding {
    std::string index;
    std::variant<DomainKey, ListItem, IntegerPosition, RowPosition> bound;

    bool operator==(const Binding&) const = default;
};

/** @brief 1 件の違反 (制約が成り立たない、または評価できない束縛の組)。 */
struct Violation {
    /** @brief 外側の `ForAll` から順の束縛 (評価できない端・絞り込みの違反は、その時点までの束縛) */
    std::vector<Binding> bindings;
    /** @brief 偽と評価されたときは値を持たない */
    std::optional<UnevaluableReason> unevaluable;
    /**
     * @brief 判定の文。束縛を代入して、偽なら `… → 違反 (…)`、評価できなければ `評価できない: …` の形で、評価できない
     *        理由を式から描く。比較は `<左辺の式> <記号> <右辺の式> → <左辺の値> <記号> <右辺の値> → 違反 (…)` の形で、
     *        記号のままの比較と値を代入した比較を並べ (両辺が定数だけなら値の比較は略す)、超過 (`≤`・`<`)・不足
     *        (`≥`・`>`)・差 (数の `=`) を添える。例:
     *        `#{r ∈ 詰め : 詰め[r].品目 = 品目[品目 #3]} = 1 → 0 = 1 → 違反 (差 −1)`
     */
    std::string judgment;
    /**
     * @brief 途中の値。この束縛で評価した入力の読みを、評価の順に `<代入した読み> = <値>` で並べる
     *        (同じ文字列は 1 度だけ)
     */
    std::vector<std::string> intermediates;

    bool operator==(const Violation&) const = default;
};

struct ConstraintResult {
    /** @brief `Checker::Add` で足した順 (0 起点) */
    std::size_t ordinal;
    std::string name;
    /**
     * @brief 条件の文。式を記号のまま描いた `∀i ∈ 機械: 負荷[i] ≤ 容量[i]` の形 (キーの定数は `Check` の時点の
     *        表示名)
     */
    std::string condition;
    /**
     * @brief 判定した要素の数。述語の制約は評価した束縛の組の数 (`ForAll` の無い制約は 1)。出現を数える組み込み
     *        (`AllDifferent`・`ExactlyOnce`・`AtLeastOnce`・`Subset`) は、外側の束縛ごとに、判定した要素
     *        (現れた値の種類・定義域のキー) と、評価できない束縛・範囲外の出現を数える。区間の組み込み (`NoOverlap`・
     *        `Cumulative`) は、外側の束縛ごとに、判定した区間 (長さ 0 の区間も数える) と、評価できない束縛を数える。
     */
    std::size_t checked;
    /** @brief 違反の全件 (`Checker::Check` が束縛の組を回った順) */
    std::vector<Violation> violations;

    [[nodiscard]] bool Passed() const noexcept { return violations.empty(); }
};

struct Result {
    /** @brief 足した順に並ぶ */
    std::vector<ConstraintResult> constraints;

    [[nodiscard]] bool Passed() const noexcept {
        return std::ranges::all_of(constraints, [](const ConstraintResult& c) { return c.Passed(); });
    }

    [[nodiscard]] std::size_t ViolationCount() const noexcept {
        std::size_t count = 0;
        for (const ConstraintResult& c : constraints) {
            count += c.violations.size();
        }
        return count;
    }
};

/**
 * @brief 違反の束縛を `<添字> = <値>` で描き、`, ` で繋ぐ。値は、定義域と並びのキーは表示名、整数の位置は数、表の行は
 *        0 起点の位置に続けて `(<表> の <N> 件目: <列> = <値>, ...)` (行を名指す列が無ければ `(<表> の <N> 件目)`)。
 *        N は 1 起点の順番で、入力の検証の報告 (`data::DefaultMessage`) の「N 件目」と同じ数え方。
 * @return 束縛が無ければ空。
 */
[[nodiscard]] inline std::string FormatBindings(const std::vector<Binding>& bindings) {
    std::string text;
    for (const Binding& binding : bindings) {
        text += (text.empty() ? "" : ", ") + binding.index + " = " +
                util::VisitVariant(
                    binding.bound, [](const DomainKey& key) { return key.key_name; },
                    [](const ListItem& item) { return item.key_name; },
                    [](const IntegerPosition& position) { return detail::FormatInt(position.value); },
                    [](const RowPosition& row) {
                        return detail::FormatInt(row.position) + " (" + row.rows + " の " +
                               detail::FormatInt(row.position + 1) + " 件目" +
                               (row.label.empty() ? "" : ": " + row.label) + ")";
                    });
    }
    return text;
}

namespace detail {

inline std::string IntermediatesCell(const std::vector<std::string>& intermediates) {
    if (intermediates.empty()) {
        return "-";
    }
    std::string cell;
    for (const std::string& intermediate : intermediates) {
        cell += (cell.empty() ? "" : ", ") + intermediate;
    }
    return cell;
}

}  // namespace detail

/**
 * @brief 検算の結果を Markdown に整形する。満たした制約も含めて全制約を一覧し、制約ごとの違反の表は先頭
 *        `util::detail::kDisplayListLimit` 件で打ち切って残りの件数を示す。
 */
[[nodiscard]] inline std::string FormatMarkdown(const Result& result) {
    namespace display = util::detail;
    std::size_t violated = 0;
    std::vector<std::vector<std::string>> constraint_rows;
    for (const ConstraintResult& constraint : result.constraints) {
        violated += constraint.Passed() ? 0 : 1;
        constraint_rows.emplace_back(std::initializer_list<std::string>{
            std::to_string(constraint.ordinal + 1), constraint.name, constraint.condition,
            std::to_string(constraint.checked), std::to_string(constraint.violations.size()),
            constraint.Passed() ? "満たす" : "違反"});
    }
    std::string out = "# 解の検算 (自動出力)\n\n## 概要\n\n";
    display::AppendMarkdownTable(out, {"項目", "値"},
                                 {{"制約", std::to_string(result.constraints.size())},
                                  {"満たした制約", std::to_string(result.constraints.size() - violated)},
                                  {"違反した制約", std::to_string(violated)},
                                  {"違反 (全件)", std::to_string(result.ViolationCount())}});
    out += "\n## 制約\n\n";
    display::AppendMarkdownTable(out, {"#", "制約", "条件", "検査件数", "違反件数", "結果"}, constraint_rows);
    out += violated == 0 ? "\n## 違反\n\n無し\n" : "\n## 違反\n";
    for (const ConstraintResult& constraint : result.constraints) {
        if (constraint.Passed()) {
            continue;
        }
        out += "\n### " + std::to_string(constraint.ordinal + 1) + ". " + display::EscapeMarkdownCell(constraint.name) +
               "\n\n違反 " + std::to_string(constraint.violations.size()) + " 件 (表示は先頭 " +
               std::to_string(display::kDisplayListLimit) + " 件まで)\n\n";
        std::vector<std::vector<std::string>> rows;
        const std::size_t shown = std::min(constraint.violations.size(), display::kDisplayListLimit);
        for (std::size_t i = 0; i < shown; ++i) {
            const Violation& violation = constraint.violations[i];
            rows.emplace_back(std::initializer_list<std::string>{
                std::to_string(i + 1), violation.bindings.empty() ? "-" : FormatBindings(violation.bindings),
                violation.judgment, detail::IntermediatesCell(violation.intermediates)});
        }
        if (constraint.violations.size() > shown) {
            rows.emplace_back(std::initializer_list<std::string>{
                "…", "ほか " + std::to_string(constraint.violations.size() - shown) + " 件", "", ""});
        }
        display::AppendMarkdownTable(out, {"#", "束縛", "判定", "途中の値"}, rows);
    }
    return out;
}

}  // namespace raden::audit

#endif  // RADEN_AUDIT_RESULT_H
