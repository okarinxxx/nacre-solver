#ifndef RADEN_CBLS_INFEASIBILITY_REPORT_H
#define RADEN_CBLS_INFEASIBILITY_REPORT_H

#include <algorithm>
#include <cstddef>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "raden/cbls/definition.h"
#include "raden/cbls/node.h"
#include "raden/util/display_format.h"
#include "raden/util/strong_id.h"

namespace raden::cbls {

/** @brief 報告の時点の変数 1 つの写し。 */
struct VarSnapshot {
    VarId var_id;
    std::string name;
    VarKind kind;
    std::string value;

    bool operator==(const VarSnapshot&) const = default;
};

/** @brief 報告の時点のノード 1 つの写し。 */
struct NodeSnapshot {
    NodeId node_id;
    NodeType type;
    std::string name;
    std::vector<VarId> input_var_ids;
    std::vector<VarId> output_var_ids;

    bool operator==(const NodeSnapshot&) const = default;
};

/** @brief 添字付きの式の制約で、偽になったキー 1 つ。 */
struct ViolatedKey {
    std::size_t index;
    std::string key;
    std::vector<VarSnapshot> elements;

    bool operator==(const ViolatedKey&) const = default;
};

/** @brief 初期伝播 (または解の取り込み) で最初に失敗したノードの報告。 */
struct InfeasibilityReport {
    NodeSnapshot failed_node;
    std::optional<std::vector<ViolatedKey>> violated_keys;
    std::vector<VarSnapshot> inputs;
    std::vector<NodeSnapshot> provenance_nodes;
    std::vector<VarSnapshot> provenance_vars;

    bool operator==(const InfeasibilityReport&) const = default;
};

namespace detail {

inline std::string FormatVarSnapshot(const VarSnapshot& var) {
    const std::string_view kind = (var.kind == VarKind::Decision) ? "決定変数" : "派生変数";
    return std::format("{} = {} ({})", var.name, var.value, kind);
}

inline std::string FormatNodeSnapshot(const NodeSnapshot& node) {
    return std::format("[Node {}] {}/{}", node.node_id.ToIndex(), ToLowerString(node.type), node.name);
}

template <class T, class F>
void AppendReportList(std::string& out, const std::string_view heading, const std::vector<T>& items,
                      const F& format_item) {
    out += std::format("\n{}: {} 件", heading, items.size());
    const std::size_t shown = std::min(items.size(), util::detail::kDisplayListLimit);
    for (std::size_t i = 0; i < shown; ++i) {
        out += "\n  ";
        out += format_item(items[i]);
    }
    if (items.size() > shown) {
        out += std::format("\n  … ほか {} 件", items.size() - shown);
    }
}

inline std::string FormatViolatedKey(const ViolatedKey& key) {
    std::vector<std::string> shown;
    for (std::size_t i = 0; i < std::min(key.elements.size(), util::detail::kDisplayListLimit); ++i) {
        shown.push_back(FormatVarSnapshot(key.elements[i]));
    }
    if (key.elements.empty()) return key.key + ":";
    return key.key + ": " + util::detail::JoinDisplayList(shown, key.elements.size());
}

template <class Tag>
std::string DescribeKey(const raden::util::StrongId<Tag> key) {
    return std::string(util::detail::TypeDisplayName<raden::util::StrongId<Tag>>()) + " " + key.ToString();
}

}  // namespace detail

/** @brief 報告を人が読む複数行の文字列 (末尾に改行を付けない) に整形する。 */
inline std::string FormatInfeasibilityReport(const InfeasibilityReport& report) {
    std::string out = "失敗したノード: " + detail::FormatNodeSnapshot(report.failed_node);
    if (report.violated_keys) {
        detail::AppendReportList(out, "違反したキー", *report.violated_keys, detail::FormatViolatedKey);
    }
    detail::AppendReportList(out, "入力", report.inputs, detail::FormatVarSnapshot);
    detail::AppendReportList(out, "来歴のノード", report.provenance_nodes, detail::FormatNodeSnapshot);
    detail::AppendReportList(out, "来歴の変数", report.provenance_vars, detail::FormatVarSnapshot);
    return out;
}

}  // namespace raden::cbls

#endif  // RADEN_CBLS_INFEASIBILITY_REPORT_H
