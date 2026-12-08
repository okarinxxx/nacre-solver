#ifndef RADEN_CBLS_DUMP_OBSERVER_H
#define RADEN_CBLS_DUMP_OBSERVER_H

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include "raden/cbls/detail/expr_label.h"
#include "raden/cbls/detail/index_suffix.h"
#include "raden/cbls/node.h"
#include "raden/cbls/solve_observer.h"
#include "raden/util/display_format.h"
#include "raden/util/filesystem.h"

namespace raden::cbls {
namespace detail {
inline constexpr std::size_t kModelDefinitionListLimit = 3;

inline std::string FormatVarValues(const ObservationView& view) {
    std::ostringstream oss;
    const std::size_t var_count = view.GetVarCount();
    for (std::size_t i = 0; i < var_count; ++i) {
        const VarId var_id(i);
        const VarInfo info = view.GetVarInfo(var_id);
        oss << "[Var " << var_id << "] " << info.display_name << "\n"
            << "  Value: " << view.DescribeVarValue(var_id) << "\n\n";
    }
    return oss.str();
}

inline std::string VarGroupDisplayName(const std::string_view first_name, const std::size_t depth) {
    return std::string(StripIndexSuffixes(first_name, depth));
}

class ModelDefinitionRefs {
   public:
    explicit ModelDefinitionRefs(const ObservationView& view)
        : view_(view),
          groups_(view.GetVarGroups()),
          constants_(view.GetConstantInfos()),
          group_of_(view.GetVarCount()),
          node_exprs_(view.GetNodeCount()) {
        group_names_.reserve(groups_.size());
        for (std::size_t g = 0; g < groups_.size(); ++g) {
            const VarGroup& group = groups_[g];
            const std::size_t first = group.first_var_id.ToIndex();
            for (std::size_t i = 0; i < group.GetVarCount(); ++i) group_of_[first + i] = g;
            group_names_.push_back(
                VarGroupDisplayName(view.GetVarInfo(group.first_var_id).display_name, group.extents.size()));
        }
        std::unordered_map<std::string_view, std::size_t> name_counts;
        for (std::size_t i = 0; i < view.GetVarCount(); ++i) ++name_counts[view.GetVarInfo(VarId(i)).display_name];
        for (std::size_t g = 0; g < groups_.size(); ++g) {
            if (group_names_[g] != view.GetVarInfo(groups_[g].first_var_id).display_name) {
                ++name_counts[group_names_[g]];
            }
        }
        for (const auto& [name, count] : name_counts) {
            if (count > 1) duplicated_names_.emplace(name);
        }
    }

    ModelDefinitionRefs(const ModelDefinitionRefs&) = delete;
    ModelDefinitionRefs& operator=(const ModelDefinitionRefs&) = delete;
    ModelDefinitionRefs(ModelDefinitionRefs&&) = delete;
    ModelDefinitionRefs& operator=(ModelDefinitionRefs&&) = delete;

    std::optional<std::size_t> GroupOf(const VarId var_id) const { return group_of_[var_id.ToIndex()]; }

    std::span<const ConstantInfo> Constants() const { return constants_; }

    std::string ConstRef(const ConstantId id) const {
        const auto it = std::ranges::lower_bound(constants_, id, {}, &ConstantInfo::id);
        if (it != constants_.end() && it->id == id) return std::string(it->name);
        return "c" + std::to_string(id.ToIndex());
    }

    const VarGroup& Group(const std::size_t group) const { return groups_[group]; }

    std::string VarRef(const VarId var_id) const {
        return WithIdIfDuplicated(view_.GetVarInfo(var_id).display_name, var_id);
    }

    std::string GroupRef(const std::size_t group) const {
        return WithIdIfDuplicated(group_names_[group], groups_[group].first_var_id);
    }

    std::string VarList(const std::span<const VarId> var_ids) const {
        std::vector<std::string> items;
        std::size_t item_count = 0;
        std::size_t i = 0;
        while (i < var_ids.size()) {
            const std::optional<std::size_t> group = GroupOf(var_ids[i]);
            if (group && var_ids[i] == groups_[*group].first_var_id) {
                const std::size_t count = groups_[*group].GetVarCount();
                bool covers = i + count <= var_ids.size();
                for (std::size_t k = 1; covers && k < count; ++k) {
                    covers = var_ids[i + k].ToIndex() == var_ids[i].ToIndex() + k;
                }
                if (covers) {
                    if (item_count++ < kModelDefinitionListLimit) items.push_back(GroupRef(*group));
                    i += count;
                    continue;
                }
            }
            if (item_count++ < kModelDefinitionListLimit) items.push_back(VarRef(var_ids[i]));
            ++i;
        }
        return item_count == 0 ? std::string("-") : util::detail::JoinDisplayList(items, item_count);
    }

    std::optional<NodeId> ProducerOf(const VarId var_id) const { return view_.FindProducerNodeId(var_id); }

    std::string NodeName(const NodeId node_id) const {
        const NodeInfo info = view_.GetNodeInfo(node_id);
        if (info.expr_label.empty()) return std::string(info.display_name);
        std::string out;
        for (const ExprLabelPart& part : info.expr_label) {
            if (const auto* text = std::get_if<std::string>(&part)) {
                out += *text;
            } else if (const auto* var_id = std::get_if<VarId>(&part)) {
                out += VarRef(*var_id);
            } else if (const auto* constant = std::get_if<ExprLabelConstLeaf>(&part)) {
                out += ConstRef(constant->id);
                if (!constant->key_type_name.empty()) out += "[" + std::string(constant->key_type_name) + "]";
            } else {
                const auto& leaf = std::get<ExprLabelArrayLeaf>(part);
                out += IsExactlyOneGroup(leaf.var_ids) ? VarList(leaf.var_ids) : "{" + VarList(leaf.var_ids) + "}";
                out += "[" + std::string(leaf.key_type_name) + "]";
            }
        }
        return out;
    }

    std::string NodeRef(const NodeId node_id) const {
        const NodeInfo info = view_.GetNodeInfo(node_id);
        return "[Node " + std::to_string(node_id.ToIndex()) + "] " + std::string(ToLowerString(info.type)) + "/" +
               NodeName(node_id);
    }

    const std::string& NodeExpr(const NodeId node_id) const {
        std::optional<std::string>& expr = node_exprs_[node_id.ToIndex()];
        if (!expr) {
            const NodeInfo info = view_.GetNodeInfo(node_id);
            expr = NodeName(node_id) + "(" + VarList(info.input_var_ids) + ")";
        }
        return *expr;
    }

   private:
    bool IsExactlyOneGroup(const std::span<const VarId> var_ids) const {
        if (var_ids.empty()) return false;
        const std::optional<std::size_t> group = GroupOf(var_ids.front());
        if (!group || var_ids.front() != groups_[*group].first_var_id ||
            var_ids.size() != groups_[*group].GetVarCount()) {
            return false;
        }
        for (std::size_t k = 1; k < var_ids.size(); ++k) {
            if (var_ids[k].ToIndex() != var_ids.front().ToIndex() + k) return false;
        }
        return true;
    }

    std::string WithIdIfDuplicated(const std::string_view name, const VarId var_id) const {
        if (!duplicated_names_.contains(name)) return std::string(name);
        return std::string(name) + "#" + std::to_string(var_id.ToIndex());
    }

    const ObservationView& view_;
    std::span<const VarGroup> groups_;
    std::vector<ConstantInfo> constants_;
    std::vector<std::string> group_names_;
    std::vector<std::optional<std::size_t>> group_of_;
    mutable std::vector<std::optional<std::string>> node_exprs_;
    std::unordered_set<std::string_view> duplicated_names_;
};

}  // namespace detail

/**
 * @brief モデル定義を、人が読む役割別の Markdown (モデル定義 (自動出力)) に整形する。
 * @return 末尾は改行 1 つ。節はこの順に並ぶ。
 *         - `# モデル定義 (自動出力)`
 *         - `## 概要`: 表 `| 項目 | 値 |` に `変数`・`ノード`・`辺` の数の 3 行。
 *           続けて `### キー空間` の表 `| キー型 | 要素数 |` に、宣言済みのキー空間を宣言の順に 1 行ずつ
 *         - `## 定数`: 表 `| 名前 | 説明 |` に、`SetName` で名前を付けた定数を識別子の順に 1 行ずつ
 *           (名前を付けていない定数は行を持たない)
 *         - `## 決定変数`: 表 `| 名前 | 添字 | 値の型 | 要素数 | 初期値 | 説明 |`
 *         - `## 派生変数`: 表 `| 名前 | 添字 | 値の型 | 要素数 | 生産者 | 説明 |` (初期値の列を持たない)
 *         - `## 制約`: 表 `| ノード | 入力 | 説明 |` に、種別が `NodeType::Constr` のノードを ID の順に 1 行ずつ
 *         - `## 目的`: `目的変数: <変数の参照>` の 1 行
 *         - `## 近傍 (Move)`: 表 `| ノード | 種別 | 出力 | 説明 |` に、種別が `NodeType::Move` / `Repair` /
 *           `Choice` のノードを ID の順に 1 行ずつ
 *         - `## 付録: ノード一覧`: 表 `| ID | 種別 | 名前 | 入力 | 出力 |` に全ノードを ID の順に 1 行ずつ
 *
 *         表の書き方:
 *         - 表の行が 0 件なら、表の代わりに `無し` を置く
 *         - セルの文字列は全て、`\` を `\\` に、`|` を `\|` に、改行 (`\r\n`・`\n`・`\r`) を空白 1 つに置き換える
 *         - ノードの欄は `ObservationView::DescribeNodeRef` と同じ形 (`[Node <id>] <種別>/<名前>`)。
 *           付録の ID は十進の NodeId、種別と近傍の種別は `ToLowerString(NodeType)`
 *         - 説明の列は、`SetName` で付けた説明 (付けていなければ空のセル)。変数のまとまりは先頭の要素の説明。
 *           付録のノード一覧は説明の列を持たない
 *         - ノードの名前 (ノードの欄・付録の名前・生産者の欄) は、ノードの表示名。ただし式から作って名前を
 *           付けていないノード (`NodeInfo::expr_label` が空でないもの) は、式から作ったノードの名前の規則で描く
 *
 *         変数の節の行:
 *         - 変数のまとまり (`ObservationView::GetVarGroups`) 1 つにつき 1 行、
 *           まとまりに属さない変数 1 つにつき 1 行
 *         - 種別 (`VarKind`) で節を分け、まとまりは先頭の要素の種別で振り分ける。
 *           行の順は VarId の昇順 (まとまりは先頭の VarId)
 *         - 要素 0 個の配列は変数が無いので行を持たない (キー空間の表にだけ現れる)
 *         - 名前: 変数の参照 (下の規則)
 *         - 添字: まとまりは段ごとの `[<キー型の表示名>]` を外側から連結 (例 `[TaskTag][DayTag]`)。
 *           セルのまとまり (`VarGroupKind::Cells`) の最も外側の段は `[セル]`。まとまりに属さない変数は `-`
 *         - 値の型: `VarInfo::value_type_name`
 *         - 要素数: まとまりは段ごとの要素数を `×` で連結 (例 `10×100`)。まとまりに属さない変数は `1`
 *         - 初期値 (決定変数だけ): まとまりは要素の初期値 (`ObservationView::DescribeVarInitialValue`) を
 *           平らにした順に並べ (並びの規則の打ち切り)、まとまりに属さない変数はその初期値
 *         - 生産者 (派生変数だけ): その変数を出力に持つノードを
 *           `<ノードの表示名>(<入力の並び>)` で示す。生産者が無ければ `-`。まとまりの要素の生産者が
 *           1 つならそのノード、2 つ以上なら `生産者 <N> 個: ` に続けて生産者を ID の順に並べる
 *           (並びの規則の打ち切りを当てる)
 *
 *         変数の参照の規則:
 *         - まとまりの表示名は、先頭の要素の表示名から末尾の添字の表記 `[<数>]` を、段の数を上限に外せるだけ
 *           外した名前 (1 段も外せなければ先頭の要素の表示名)
 *         - まとまりに属さない変数とまとまりの要素は `VarInfo::display_name` で示す
 *         - 全ての変数 (まとまりの要素を含む) の表示名とまとまりの表示名のうち、同じものが 2 つ以上あれば、
 *           それらは `<表示名>#<VarId>` (まとまりは先頭の VarId) で示す。それ以外は表示名だけで示す。
 *           添字の表記を外せなかったまとまり (表示名が先頭の要素の表示名と同じ) は、先頭の要素と合わせて 1 つと数える
 *
 *         式から作ったノードの名前の規則 (`Model::AddConstr(expr)` の制約。`SetName` で名前を付けると、その名前が出る):
 *         - 式の文字 (演算子・括弧・定数の葉) はそのまま。スカラーの数と数の optional の定数の葉はノードのラベルと
 *           同じ字句 (`5`・`5:int`・`opt(5)`・`null<double>` など)、それ以外の定数の葉は `SetName` で付けた
 *           名前、付けていなければ `c<ConstantId>` (添字付きの式ではどちらにも `[<キー型の表示名>]` を添える。
 *           定数の名前は式を登録した後に付けても出る)、添字付きの式の選択の葉は `s[<キー型の表示名>]`
 *         - 変数の葉は変数の参照の規則で示す (変数の名前は式を登録した後に付けても出る)
 *         - 添字付きの式の変数配列の葉は、要素がまとまりの全要素と過不足なく一致すればまとまりの参照、そうでなければ
 *           `{<並びの規則の並び>}`、続けて `[<キー型の表示名>]` を添える (例 `(load[BinTag] <= c1[BinTag])`)
 *
 *         並びの規則 (入力・出力・生産者・初期値の欄):
 *         - 変数の並びのうち、あるまとまりの全要素を平らにした順に連続して含む部分は、
 *           そのまとまりの参照 1 つに置き換える
 *         - 項目を `, ` で区切って並べ、3 件を超えたら、先頭の 3 件に続けて
 *           `, … ほか <残りの件数> 件` を添える
 *         - 並びが空なら `-`
 *
 *         同じモデルを 2 回組めば出力はバイト単位で一致する (順は ID と宣言の順だけで決まり、
 *         アドレスとパスを含まない)。
 * @throws raden::util::Exception 目的変数が未設定の場合 (求解の中では起きない)。
 * @complexity O(変数数 · log(変数数) + ノード数 + 全ノードの入出力の変数の数の和) に、初期値の文字列化の費用
 *             (表示する件数ぶん) を足したもの。
 */
inline std::string FormatModelDefinitionMarkdown(const ObservationView& view) {
    const detail::ModelDefinitionRefs refs(view);
    const ModelSummary summary = view.GetModelSummary();
    std::string out = "# モデル定義 (自動出力)\n\n## 概要\n\n";
    util::detail::AppendMarkdownTable(out, {"項目", "値"},
                                      {{"変数", std::to_string(summary.var_count)},
                                       {"ノード", std::to_string(summary.node_count)},
                                       {"辺", std::to_string(summary.edge_count)}});
    out += "\n### キー空間\n\n";
    std::vector<std::vector<std::string>> key_space_rows;
    for (const KeySpaceInfo& info : view.GetKeySpaceInfos()) {
        key_space_rows.push_back({std::string(info.key_type_name), std::to_string(info.size)});
    }
    util::detail::AppendMarkdownTable(out, {"キー型", "要素数"}, key_space_rows);
    out += "\n## 定数\n\n";
    std::vector<std::vector<std::string>> constant_rows;
    for (const ConstantInfo& info : refs.Constants()) {
        constant_rows.emplace_back(std::vector<std::string>{std::string(info.name), std::string(info.description)});
    }
    util::detail::AppendMarkdownTable(out, {"名前", "説明"}, constant_rows);

    std::vector<std::vector<std::string>> decision_rows;
    std::vector<std::vector<std::string>> derived_rows;
    const auto group_row = [&](const std::size_t group_index) {
        const VarGroup& group = refs.Group(group_index);
        std::string subscripts;
        std::string extents;
        for (std::size_t level = 0; level < group.extents.size(); ++level) {
            const bool cells = level == 0 && group.kind == VarGroupKind::Cells;
            subscripts += "[" + (cells ? std::string("セル") : std::string(group.extents[level].key_type_name)) + "]";
            if (level != 0) extents += "×";
            extents += std::to_string(group.extents[level].size);
        }
        const VarInfo first = view.GetVarInfo(group.first_var_id);
        std::vector<std::string> row{refs.GroupRef(group_index), subscripts, std::string(first.value_type_name),
                                     extents};
        const std::string description(first.description);
        const std::size_t first_index = group.first_var_id.ToIndex();
        if (first.kind == VarKind::Decision) {
            std::vector<std::string> values;
            const std::size_t shown = std::min(group.GetVarCount(), detail::kModelDefinitionListLimit);
            for (std::size_t i = 0; i < shown; ++i) {
                values.push_back(view.DescribeVarInitialValue(VarId(first_index + i)));
            }
            row.push_back(util::detail::JoinDisplayList(values, group.GetVarCount()));
            row.push_back(description);
            decision_rows.push_back(std::move(row));
        } else {
            std::vector<std::size_t> producers;
            for (std::size_t i = 0; i < group.GetVarCount(); ++i) {
                const std::optional<NodeId> producer = refs.ProducerOf(VarId(first_index + i));
                if (producer) producers.push_back(producer->ToIndex());
            }
            std::ranges::sort(producers);
            producers.erase(std::ranges::unique(producers).begin(), producers.end());
            if (producers.empty()) {
                row.push_back("-");
            } else if (producers.size() == 1) {
                row.push_back(refs.NodeExpr(NodeId(producers.front())));
            } else {
                std::vector<std::string> exprs;
                for (std::size_t k = 0; k < std::min(producers.size(), detail::kModelDefinitionListLimit); ++k) {
                    exprs.push_back(refs.NodeExpr(NodeId(producers[k])));
                }
                row.push_back("生産者 " + std::to_string(producers.size()) +
                              " 個: " + util::detail::JoinDisplayList(exprs, producers.size()));
            }
            row.push_back(description);
            derived_rows.push_back(std::move(row));
        }
    };
    const auto var_row = [&](const VarId var_id) {
        const VarInfo info = view.GetVarInfo(var_id);
        std::vector<std::string> row{refs.VarRef(var_id), "-", std::string(info.value_type_name), "1"};
        if (info.kind == VarKind::Decision) {
            row.push_back(view.DescribeVarInitialValue(var_id));
            row.push_back(std::string(info.description));
            decision_rows.push_back(std::move(row));
        } else {
            const std::optional<NodeId> producer = refs.ProducerOf(var_id);
            row.push_back(producer ? refs.NodeExpr(*producer) : std::string("-"));
            row.push_back(std::string(info.description));
            derived_rows.push_back(std::move(row));
        }
    };
    for (std::size_t i = 0; i < view.GetVarCount(); ++i) {
        const VarId var_id(i);
        const std::optional<std::size_t> group = refs.GroupOf(var_id);
        if (!group) {
            var_row(var_id);
        } else if (refs.Group(*group).first_var_id == var_id) {
            group_row(*group);
        }
    }
    out += "\n## 決定変数\n\n";
    util::detail::AppendMarkdownTable(out, {"名前", "添字", "値の型", "要素数", "初期値", "説明"}, decision_rows);
    out += "\n## 派生変数\n\n";
    util::detail::AppendMarkdownTable(out, {"名前", "添字", "値の型", "要素数", "生産者", "説明"}, derived_rows);

    std::vector<std::vector<std::string>> constr_rows;
    std::vector<std::vector<std::string>> move_rows;
    std::vector<std::vector<std::string>> node_rows;
    for (std::size_t n = 0; n < view.GetNodeCount(); ++n) {
        const NodeId node_id(n);
        const NodeInfo info = view.GetNodeInfo(node_id);
        const std::string type(ToLowerString(info.type));
        const std::string inputs = refs.VarList(info.input_var_ids);
        const std::string outputs = refs.VarList(info.output_var_ids);
        std::vector<std::string> node_row{std::to_string(n), type, refs.NodeName(node_id), inputs, outputs};
        node_rows.push_back(std::move(node_row));
        switch (info.type) {
            case NodeType::Constr: {
                std::vector<std::string> constr_row{refs.NodeRef(node_id), inputs, std::string(info.description)};
                constr_rows.push_back(std::move(constr_row));
            } break;
            case NodeType::Move:
            case NodeType::Repair:
            case NodeType::Choice: {
                std::vector<std::string> move_row{refs.NodeRef(node_id), type, outputs, std::string(info.description)};
                move_rows.push_back(std::move(move_row));
            } break;
            case NodeType::Invariant:
                break;
        }
    }
    out += "\n## 制約\n\n";
    util::detail::AppendMarkdownTable(out, {"ノード", "入力", "説明"}, constr_rows);
    out += "\n## 目的\n\n目的変数: " + refs.VarRef(view.GetObjectiveVarId()) + "\n";
    out += "\n## 近傍 (Move)\n\n";
    util::detail::AppendMarkdownTable(out, {"ノード", "種別", "出力", "説明"}, move_rows);
    out += "\n## 付録: ノード一覧\n\n";
    util::detail::AppendMarkdownTable(out, {"ID", "種別", "名前", "入力", "出力"}, node_rows);
    return out;
}

/**
 * @brief モデル定義を、求解の開始時に人が読む Markdown の 1 ファイル (`FormatModelDefinitionMarkdown`) に書き出す。
 *
 * 出力先は空パスを与えることで無効化できる。
 */
class ModelDefinitionDumpObserver final : public SolveObserver {
   public:
    explicit ModelDefinitionDumpObserver(std::filesystem::path path) : path_(std::move(path)) {}

    /**
     * @brief モデル定義を書き出す。
     * @throws raden::util::Exception 出力先を開けない、または書き込みに失敗した場合。
     */
    void OnSolveStart(const SolveSchema& schema, const ObservationView& view) override {
        (void)schema;
        util::WriteDataFile(path_, FormatModelDefinitionMarkdown(view));
    }

   private:
    const std::filesystem::path path_;
};

/**
 * @brief 全変数の値を求解の前後でダンプする。
 *
 * 求解開始時は初期解、求解終了時は最良解の値を書き出す。出力先は空パスを与えることで
 * 個別に無効化できる。
 *
 * @note 1 回のダンプは全変数を整形するため、O(変数数) に値の文字列化の費用を足した費用がかかる。ダンプは
 *       求解の前後 1 回ずつだけ行う。
 */
class VarValueDumpObserver final : public SolveObserver {
   public:
    VarValueDumpObserver(std::filesystem::path initial_path, std::filesystem::path best_path)
        : initial_path_(std::move(initial_path)), best_path_(std::move(best_path)) {}

    /**
     * @brief 初期解の変数値を書き出す。
     * @throws raden::util::Exception 出力先を開けない、または書き込みに失敗した場合。
     */
    void OnSolveStart(const SolveSchema& schema, const ObservationView& view) override {
        (void)schema;
        util::WriteDataFile(initial_path_, detail::FormatVarValues(view));
    }

    /**
     * @brief 最良解の変数値を書き出す。
     * @throws raden::util::Exception 出力先を開けない、または書き込みに失敗した場合。
     */
    void OnSolveEnd(const SolveMetricsBase& metrics, const ObservationView& view) override {
        (void)metrics;
        util::WriteDataFile(best_path_, detail::FormatVarValues(view));
    }

   private:
    const std::filesystem::path initial_path_;
    const std::filesystem::path best_path_;
};

}  // namespace raden::cbls

#endif  // RADEN_CBLS_DUMP_OBSERVER_H
