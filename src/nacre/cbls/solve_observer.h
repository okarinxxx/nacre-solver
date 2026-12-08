#ifndef NACRE_CBLS_SOLVE_OBSERVER_H
#define NACRE_CBLS_SOLVE_OBSERVER_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "nacre/cbls/detail/expr_label.h"
#include "nacre/cbls/model_definition.h"
#include "nacre/cbls/model_state.h"
#include "nacre/cbls/node.h"
#include "nacre/cbls/solve_metrics.h"
#include "nacre/cbls/var.h"

namespace nacre {
namespace testing {
class TestAccessor;
}
namespace cbls {

class SolverBase;

/**
 * @brief 観測対象となる変数のメタ情報。`value_type_name` は値型の表示名 (例 `int64`)。
 * @note 値は含めない。値は `ObservationView::DescribeVarValue` で変数ごとに引く。
 */
struct VarInfo {
    VarId id;
    /** @brief 名前 (表示名。付けていなければ `v<id>`、ヘルパーが作った変数はそのラベル) */
    std::string_view display_name;
    VarKind kind;
    std::string_view value_type_name;
    /** @brief 説明 (SetName で付けた人が読む文。付けていなければ空) */
    std::string_view description;
};

/**
 * @brief 観測対象となるノードのメタ情報。
 * @note 入出力変数 ID・表示名・式の名前の材料 (`expr_label`) はビューの寿命内で有効。
 * @note 実行統計は含めない。統計は `SolveProgress::solve_stats` と `SolveMetricsBase::solve_stats` で渡る。
 */
struct NodeInfo {
    NodeId id;
    NodeType type;
    /** @brief 名前 (SetName で付けた名前、無ければラベル) */
    std::string_view display_name;
    std::span<const VarId> input_var_ids;
    std::span<const VarId> output_var_ids;
    /**
     * @brief 式の `Model::AddConstr` で作り、`SetName` で名前を付けていないノードの、名前の材料 (文字と変数の葉の
     *        並び)。それ以外は空。
     */
    std::span<const detail::ExprLabelPart> expr_label;
    /** @brief 説明 (SetName で付けた人が読む文。付けていなければ空) */
    std::string_view description;
};

/**
 * @brief 名前を付けた定数のメタ情報。名前は `SetName` で付けたもの (空でない)、説明は付けていなければ空。
 * @note 文字列はビューの寿命内で有効。
 */
struct ConstantInfo {
    ConstantId id;
    std::string_view name;
    std::string_view description;
};

struct ModelSummary {
    std::size_t var_count = 0;
    std::size_t node_count = 0;
    /** @brief ノード間依存辺の総数 */
    std::size_t edge_count = 0;
};

/**
 * @brief 求解中の解状態 (変数値・目的関数値・変数とノードの一覧) を読む読み取り専用のビュー。
 * @note ソルバーだけが生成し、フックの呼び出しの間だけ有効である。
 * @note 同期は行わない。求解スレッドの上で呼ぶ。
 */
class ObservationView {
   public:
    /**
     * @brief 変数の現在値を返す。
     * @throws nacre::util::Exception var が別モデルで発行された、または既定構築した未発行の変数である場合。
     * @complexity O(1)
     */
    template <class T>
    const T& GetValue(const Var<T> var) const {
        model_definition_.CheckHandleModelId(var);
        return model_state_.GetVarRuntimeManager().GetValue(var);
    }

    /**
     * @brief 現在の目的関数値を返す。
     * @complexity O(1)
     */
    double GetObjective() const { return model_state_.GetObjective().GetValue(); }

    std::size_t GetVarCount() const { return model_definition_.GetVarDefManager().GetVarCount(); }

    /**
     * @brief 変数のメタ情報を返す。
     * @throws nacre::util::Exception var_id が未定義、または範囲外の場合。
     * @complexity O(1)
     */
    VarInfo GetVarInfo(VarId var_id) const {
        const VarDefManager& var_def_manager = model_definition_.GetVarDefManager();
        return VarInfo{.id = var_id,
                       .display_name = var_def_manager.GetName(var_id),
                       .kind = var_def_manager.GetVarKind(var_id),
                       .value_type_name = var_def_manager.GetValueTypeName(var_id),
                       .description = var_def_manager.GetDescription(var_id)};
    }

    /**
     * @brief 変数の現在値を文字列化して返す。
     * @throws nacre::util::Exception var_id が未定義、または範囲外の場合。
     * @complexity 値型の ToString に依存する。コンテナ型では要素数に比例する。
     */
    std::string DescribeVarValue(VarId var_id) const {
        return model_state_.GetVarRuntimeManager().DescribeValue(var_id);
    }

    /**
     * @brief 変数の初期値を文字列化して返す。
     * @throws nacre::util::Exception var_id が未定義、または範囲外の場合。
     * @complexity 値型の ToString に依存する。コンテナ型では要素数に比例する。
     */
    std::string DescribeVarInitialValue(VarId var_id) const {
        return model_definition_.GetVarDefManager().DescribeInitialValue(var_id);
    }

    /**
     * @brief 目的変数の ID を返す。
     * @throws nacre::util::Exception 目的変数が未設定の場合 (求解の中では起きない)。
     * @complexity O(1)
     */
    VarId GetObjectiveVarId() const { return model_definition_.GetVarDefManager().GetObjectiveVarId(); }

    /**
     * @brief 一緒に作られた変数のまとまり (配列) を記録の順に返す。ビューの寿命内で有効。
     * @complexity O(1)
     */
    std::span<const VarGroup> GetVarGroups() const noexcept {
        return model_definition_.GetVarDefManager().GetVarGroups();
    }

    /**
     * @brief 名前を付けた定数を、識別子の昇順に返す。
     * @complexity O(名前を付けた定数の数)。
     */
    std::vector<ConstantInfo> GetConstantInfos() const {
        std::vector<ConstantInfo> infos;
        for (const auto& [id, constant] : model_definition_.GetConstantNames()) {
            infos.emplace_back(id, constant.name, constant.description);
        }
        return infos;
    }

    /**
     * @brief 宣言済みのキー空間を、宣言の順に返す。
     * @complexity O(宣言済みのキー空間の数)。
     */
    std::vector<KeySpaceInfo> GetKeySpaceInfos() const { return model_definition_.GetKeySpaceInfos(); }

    std::size_t GetNodeCount() const { return model_definition_.GetNodeDefManager().GetNodes().size(); }

    /**
     * @brief ノードのメタ情報を返す。
     * @throws nacre::util::Exception node_id が未定義、または範囲外の場合。
     * @complexity O(1)
     */
    NodeInfo GetNodeInfo(NodeId node_id) const {
        const NodeDefManager& node_def_manager = model_definition_.GetNodeDefManager();
        const Node& node = node_def_manager.GetNodes().at(node_id);
        return NodeInfo{.id = node_id,
                        .type = node.GetNodeType(),
                        .display_name = node_def_manager.GetNodeName(node_id),
                        .input_var_ids = node.GetInputVarIds(),
                        .output_var_ids = node.GetOutputVarIds(),
                        .expr_label = node_def_manager.GetExprLabel(node_id),
                        .description = node_def_manager.GetNodeDescription(node_id)};
    }

    /**
     * @brief 変数を出力に持つノード (生産者。Move を含む全種別) のうち、ID の最も小さいものを返す。
     * @throws nacre::util::Exception Debug ビルドのみ。var_id が範囲外の場合。
     * @complexity O(1)
     */
    std::optional<NodeId> FindProducerNodeId(VarId var_id) const {
        const auto producers = model_definition_.GetNodeDefManager().GetVarProducerNodeIds(var_id);
        if (producers.empty()) return std::nullopt;
        return *producers.begin();
    }

    /**
     * @brief ノードの参照表示を返す。
     * @return `[Node <id>] <種別>/<名前>` 形式の文字列。
     * @throws nacre::util::Exception node_id が未定義、または範囲外の場合。
     */
    std::string DescribeNodeRef(NodeId node_id) const {
        return model_definition_.GetNodeDefManager().FormatNodeRef(node_id);
    }

    /**
     * @brief モデルの規模の要約を返す。
     * @complexity O(1)
     */
    ModelSummary GetModelSummary() const {
        return ModelSummary{.var_count = GetVarCount(),
                            .node_count = GetNodeCount(),
                            .edge_count = model_definition_.GetNodeDefManager().GetEdgeCount()};
    }

   private:
    ObservationView(const ModelDefinition& model_definition, const ModelState& model_state) noexcept
        : model_definition_(model_definition), model_state_(model_state) {}

    friend class SolverBase;

    friend class ::nacre::testing::TestAccessor;

    const ModelDefinition& model_definition_;
    const ModelState& model_state_;
};

/**
 * @brief 求解開始時に一度だけ通知する「何が観測できるか」の宣言。
 * @invariant `metric_names` の指す先は求解の全期間にわたって有効である。
 */
struct SolveSchema {
    /** @brief ソルバー名 (例: "SimulatedAnnealing") */
    std::string_view solver_name;
    /** @brief ソルバー固有量の名前 (例: {"temperature"}) */
    std::span<const std::string_view> metric_names;
    /** @brief 本求解で用いる乱数シード (実効値) */
    std::uint64_t random_seed = 0;
    std::size_t max_gen = 0;
    double time_limit_sec = 0.0;
    /** @brief ノード実行時間を計測しているか (`NodeStats::execution_time`) */
    bool profiling_enabled = false;
};

/**
 * @brief 求解の節目における進捗レコード。
 * @invariant `metric_values` は同一求解の `SolveSchema::metric_names` と同順・同長。
 * @note `has_stats` が false の場合、`accept_rate` / `improve_rate` / `remaining_time_sec` は
 *       区間統計が確定していないことを意味する (世代 0、および最良解更新イベント)。
 * @note `solve_stats` はチェックポイントでだけ渡る (最良解更新イベントでは nullptr)。観測する軌道 (軌道 0) の
 *       探索開始からの累積であり、区間の値は前回のチェックポイントの値との差で求める。指す先は通知の間だけ有効で
 *       ある。並列の軌道を持つソルバーでは、`gen`・`best_objective` も軌道 0 の値である。
 */
struct SolveProgress {
    std::size_t gen = 0;
    double current_objective = 0.0;
    double best_objective = 0.0;
    /** @brief 区間受理率 [0.0, 1.0] の割合 */
    double accept_rate = 0.0;
    /** @brief 区間改善率 [0.0, 1.0] の割合 */
    double improve_rate = 0.0;
    /** @brief 探索開始からの経過時間 */
    double elapsed_time_sec = 0.0;
    /** @brief 推定残り時間 */
    double remaining_time_sec = 0.0;
    /** @brief 区間統計 (受理率・改善率・残り時間) が有効か */
    bool has_stats = false;
    std::span<const double> metric_values;
    const SolveStats* solve_stats = nullptr;
};

/**
 * @brief 求解の節目で呼ばれる読み取り専用フック。全フックの既定実装は空で、必要なものだけ override する。
 * @note `OnSolveStart` は初期解、`OnCheckpoint` は暫定解 (現在解)、`OnBestUpdated` と `OnSolveEnd` は最良解を見る。
 * @note 並列に独立な軌道を走らせるソルバー (SA の `num_threads`) では、`OnCheckpoint` と `OnBestUpdated` の
 *       進捗レコードは軌道 0 の値で、`OnSolveEnd` の `SolveMetricsBase` は全軌道の合算と最良である。軌道ごとの
 *       内訳は `SolveMetricsBase::trajectory_stats` で読む。軌道 1 以降のチェックポイントごとの推移は渡らない。
 * @note 同一 `max_gen` の予算では、登録の有無で乱数列・受理判定・世代系列は変わらない。`time_limit` で
 *       打ち切る求解では、観測の費用が到達する世代を変えうる。
 * @note 派生の実体は `Model::AddSolveObserver` が構築・所有し、モデルと同時に破棄される。
 * @note 同一インスタンスで複数回求解する場合、内部状態のリセットは `OnSolveStart` で行う。
 * @note 例外は握り潰さない (Fail-Fast)。フックが送出すると求解が中断し、以降のフックは呼ばれない。
 * @note スレッド安全性: 求解スレッド上で同期的に呼ばれる。並列近傍評価のワーカーからは呼ばれない。
 */
class SolveObserver {
   public:
    SolveObserver() = default;
    /** @param requires_profiling ノード実行時間の計測 (`NodeStats::execution_time`) を求めるか。 */
    explicit SolveObserver(bool requires_profiling) noexcept : requires_profiling_(requires_profiling) {}
    SolveObserver(const SolveObserver&) = default;
    SolveObserver(SolveObserver&&) = default;
    SolveObserver& operator=(const SolveObserver&) = default;
    SolveObserver& operator=(SolveObserver&&) = default;
    virtual ~SolveObserver() = default;

    /** @brief 求解開始時に呼ばれる。 */
    virtual void OnSolveStart(const SolveSchema& schema, const ObservationView& view) {
        (void)schema;
        (void)view;
    }

    /** @brief チェックポイント (`check_interval` 世代ごと) に呼ばれる。 */
    virtual void OnCheckpoint(const SolveProgress& progress, const ObservationView& view) {
        (void)progress;
        (void)view;
    }

    /** @brief 最良解が更新されたときに呼ばれる。 */
    virtual void OnBestUpdated(const SolveProgress& progress, const ObservationView& view) {
        (void)progress;
        (void)view;
    }

    /**
     * @brief 求解終了時に呼ばれる。metrics の動的型はソルバーの Metrics で、`dynamic_cast` で取り出す。
     */
    virtual void OnSolveEnd(const SolveMetricsBase& metrics, const ObservationView& view) {
        (void)metrics;
        (void)view;
    }

    /** @brief 構築で指定した、ノード実行時間の計測を求めるかを返す。`Model` は求解開始前に一度だけ問う。 */
    bool RequiresProfiling() const noexcept { return requires_profiling_; }

   private:
    bool requires_profiling_ = false;
};

}  // namespace cbls
}  // namespace nacre

#endif  // NACRE_CBLS_SOLVE_OBSERVER_H
