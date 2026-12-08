#ifndef RADEN_CBLS_NODE_DEF_MANAGER_H
#define RADEN_CBLS_NODE_DEF_MANAGER_H

#include <algorithm>
#include <bitset>
#include <concepts>
#include <cstdint>
#include <format>
#include <functional>
#include <limits>
#include <optional>
#include <queue>
#include <ranges>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "raden/cbls/detail/compile_phase.h"
#include "raden/cbls/detail/expr_label.h"
#include "raden/cbls/detail/invariant_key.h"
#include "raden/cbls/node.h"
#include "raden/cbls/node_handle.h"
#include "raden/cbls/var.h"
#include "raden/cbls/var_adapter.h"
#include "raden/cbls/var_def_manager.h"
#include "raden/cbls/var_ref.h"
#include "raden/cbls/work_ref.h"
#include "raden/util/exception.h"
#include "raden/util/func.h"
#include "raden/util/hash.h"
#include "raden/util/id_vector.h"

namespace raden::cbls {

namespace detail {

struct ViolatedKeyRecord {
    std::size_t index;
    std::string key;
    std::vector<VarId> element_var_ids;
};

struct ToNodeId {
    NodeId operator()(const std::uint32_t index) const noexcept { return NodeId::FromIndex(index); }
};

using NodeIdRange = std::ranges::transform_view<std::span<const std::uint32_t>, ToNodeId>;

class VarNodeAdjacency {
   public:
    VarNodeAdjacency() = default;

    VarNodeAdjacency(const std::size_t var_size, std::vector<std::pair<VarId, NodeId>> pairs) {
        constexpr std::size_t kLimit = std::numeric_limits<std::uint32_t>::max();
        if (!(pairs.size() <= kLimit)) [[unlikely]] {
            throw raden::util::Exception("変数とノードの依存の対の数が 32 ビットに収まりません。");
        }
        raden::util::Unique(pairs);
        offsets_.assign(var_size + 1, 0);
        for (const auto& [var_id, node_id] : pairs) {
            if (!(var_id.ToIndex() < var_size)) [[unlikely]] {
                throw raden::util::Exception(
                    "ノードが参照する変数 ID が変数の数の範囲外です。(VarId=" + std::to_string(var_id.ToIndex()) + ")");
            }
            if (!(node_id.ToIndex() <= kLimit)) [[unlikely]] {
                throw raden::util::Exception("ノード ID が 32 ビットに収まりません。");
            }
            ++offsets_[var_id.ToIndex() + 1];
        }
        for (std::size_t i = 1; i <= var_size; ++i) offsets_[i] += offsets_[i - 1];
        node_ids_.reserve(pairs.size());
        for (const auto& [var_id, node_id] : pairs) node_ids_.push_back(static_cast<std::uint32_t>(node_id.ToIndex()));
    }

    std::size_t size() const noexcept { return offsets_.size() - 1; }

    NodeIdRange operator[](const VarId var_id) const noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            if (!(var_id.ToIndex() < size())) [[unlikely]] {
                throw raden::util::Exception(
                    "変数 ID が隣接の範囲外です。(VarId=" + std::to_string(var_id.ToIndex()) + ")");
            }
        }
        const std::uint32_t begin = offsets_[var_id.ToIndex()];
        const std::uint32_t end = offsets_[var_id.ToIndex() + 1];
        return NodeIdRange(std::span<const std::uint32_t>(node_ids_.data() + begin, end - begin), ToNodeId{});
    }

   private:
    std::vector<std::uint32_t> offsets_{0};
    std::vector<std::uint32_t> node_ids_;
};

template <class R>
concept UniformRealSource = requires(R& rng, const double lo, const double hi) {
    { rng.DrawReal(lo, hi) } -> std::convertible_to<double>;
};

template <class InSpecT>
struct NodeInputsOf;

template <class InSpecT>
using NodeInputsT = typename NodeInputsOf<InSpecT>::type;

template <class WorkSpecT>
struct NodeWorksOf;

template <class... T>
struct NodeWorksOf<WorkSpec<WorkHandle<T>...>> {
    using type = std::tuple<WorkRef<T>...>;
};

template <class F, class InSpecT>
concept ConstrFn =
    std::is_invocable_r_v<bool, const std::decay_t<F>&, const VarAccessor&, PropagationMode, NodeInputsT<InSpecT>>;

template <class F, class InSpecT>
concept MoveContractFn = std::is_invocable_r_v<std::optional<std::string>, const std::decay_t<F>&, const VarAccessor&,
                                               PropagationMode, NodeInputsT<InSpecT>>;

template <class D, class InSpecT>
concept ViolatedKeysLister = std::is_invocable_r_v<std::vector<ViolatedKeyRecord>, const std::decay_t<D>&,
                                                   const VarAccessor&, NodeInputsT<InSpecT>>;

template <class F, class InSpecT, class OutSpecT, class WorkSpecT>
concept InvariantFn = std::is_invocable_v<const std::decay_t<F>&, VarAccessor&, PropagationMode, NodeInputsT<InSpecT>,
                                          const VarRefUtility::SpecRefsT<VarWriteRef, OutSpecT>&,
                                          const typename NodeWorksOf<WorkSpecT>::type&>;

}  // namespace detail

/**
 * @brief 制約ノードの偽のキーをキー番号の昇順に列挙する診断関数の型。
 *
 * 初期伝播か解の取り込みの失敗、または (Debug で) Move の契約の破れを報告するときだけ、失敗した状態を巻き戻す前に
 * 呼ばれる。
 */
using ViolatedKeysFn = std::function<std::vector<detail::ViolatedKeyRecord>(ModelState&)>;

/**
 * @brief ノードの定義・依存解析・選出重みを管理する。
 * @invariant 登録したノードの定義 (ノード・ラベル・登録時の選出重み) は Compile() と DiscardCompiled() で変わらない。
 * @invariant コンパイル前だけ Add*Node でノードを登録でき、コンパイルの産物 (トポロジカル順序・隣接・辺数) は空である。
 * @invariant コンパイル後は GetTopoNodeIdOrder() の長さがノード数に等しい。
 */
class NodeDefManager {
   private:
    struct CompiledGraph {
        detail::VarNodeAdjacency var_producer_node_ids;
        detail::VarNodeAdjacency var_consumer_node_ids;
        raden::util::IdVector<NodeId, std::vector<NodeId>> downstream_node_ids;
        std::size_t num_edges = 0;
        std::vector<NodeId> topo_node_id_order;
        raden::util::IdVector<NodeId, std::size_t> topo_order_nos;
        std::vector<NodeId> selectable_node_ids;
        std::vector<double> selectable_weight_prefix;
        double total_selection_weight = 0.0;
        raden::util::IdVector<VarId, bool> is_mutable_decision_var;
    };

   public:
    explicit NodeDefManager(const ModelId& model_id) : model_id_(model_id) {}

    NodeDefManager(const NodeDefManager&) = delete;
    NodeDefManager& operator=(const NodeDefManager&) = delete;
    NodeDefManager(NodeDefManager&&) = delete;
    NodeDefManager& operator=(NodeDefManager&&) = delete;

    /**
     * @brief 操作 (Move) ノードを登録する。同一変数に対し複数定義可能。
     * @param func Move 実行時の関数オブジェクト。入力参照は追跡入力・覗き見入力の順に連結して渡される。
     *   ムーブ計画のリプレイ (`ModelState::Move(const OperationManager&)`) は本関数を呼ばず、記録したルートの操作を
     *   そのまま適用する。
     * @throws raden::util::Exception コンパイル済みの場合、ラベルが空の場合、選出重みが負・NaN・±Inf の場合、
     *         出力変数が重複するか Invariant の出力である場合、または追跡・覗き見入力に自身の出力変数が含まれる場合。
     */
    template <class F, class... TrackVar, class... PeekVar, class... OutputVar, class... WorkVar>
    NodeHandle<NodeType::Move> AddMoveNode(Label label, double selection_weight,
                                           const TrackSpec<TrackVar...>& track_vars,
                                           const PeekSpec<PeekVar...>& peek_vars,
                                           const OutSpec<OutputVar...>& output_vars,
                                           const WorkSpec<WorkVar...>& work_vars, F&& func);

    /**
     * @brief 修正 (Repair) ノードを登録する。
     * @param func Repair 実行時の関数オブジェクト (Move と同形)。
     *   ムーブ計画のリプレイと ImportSolution 経由の再初期化は func を呼ばず、派生操作履歴か Solution に保存された
     *   出力値をそのまま採用する。func の rng の消費と作業変数の書き換えは、探索経路 (Move からの差分伝播) で
     *   だけ起きる。
     * @throws raden::util::Exception コンパイル済みの場合、ラベルが空の場合、または出力変数が重複するか
     *         Repair・Choice・Invariant の出力である場合 (Move の出力とは共有できる)。
     */
    template <class F, class... InputVar, class... OutputVar, class... WorkVar>
    NodeHandle<NodeType::Repair> AddRepairNode(Label label, const InSpec<InputVar...>& input_vars,
                                               const OutSpec<OutputVar...>& output_vars,
                                               const WorkSpec<WorkVar...>& work_vars, F&& func);

    /**
     * @brief 選択 (Choice) ノードを登録する。
     * @param func 1 候補試行
     *   `(VarAccessor&, rng, input_refs, output_refs, work_refs, attempt_no) -> ChoiceAttemptResult`。
     *   attempt_no 番目の候補を選んで出力変数へ書き込み Applied を返す。書き込んだ候補が最後の候補なら
     *   AppliedAndExhausted を返してよい (choice point を閉じる)。書き込まずに次の候補へ進むなら
     *   Rejected、候補が尽きたなら Exhausted を返す。走査戦略 (順序・上限) は本関数の責務であり、
     *   attempt_no == 0 の呼び出しで作業変数上の走査状態を必ず初期化し直すこと (バックトラックによる
     *   再訪では choice point ごとに attempt_no が 0 から振り直される)。Rejected / Exhausted は出力変数へ
     *   書き込む前に返すこと (Debug では違反を検出する)。
     * @note Repair と同様に、ムーブ計画のリプレイと ImportSolution 経由の再初期化は func を呼ばず、派生操作履歴か
     *   Solution に保存された出力値をそのまま採用する。func の rng・作業変数の消費は探索経路でだけ起きる。
     * @throws raden::util::Exception コンパイル済みの場合、ラベルが空の場合、または出力変数が重複するか
     *         Repair・Choice・Invariant の出力である場合 (Move の出力とは共有できる)。
     */
    template <class F, class... InputVar, class... OutputVar, class... WorkVar>
    NodeHandle<NodeType::Choice> AddChoiceNode(Label label, const InSpec<InputVar...>& input_vars,
                                               const OutSpec<OutputVar...>& output_vars,
                                               const WorkSpec<WorkVar...>& work_vars, F&& func);

    /**
     * @brief 選択ノードの 1 候補試行の実行体を返す。
     * @pre node_id が選択ノードとして登録済みであること。
     * @throws raden::util::Exception (Debug 限定) node_id が範囲外または選択ノードでない場合。
     */
    const ChoiceAttemptFn& GetChoiceAttemptFn(NodeId node_id) const noexcept(!raden::kIsDebug) {
        const ChoiceAttemptFn* attempt_fn = TryGetChoiceAttemptFn(node_id);
        if constexpr (raden::kIsDebug) {
            if (attempt_fn == nullptr) [[unlikely]] {
                throw raden::util::Exception("選択ノードの実行体が登録されていません。 ノード：" +
                                                 FormatNodeRef(node_id));
            }
        }
        return *attempt_fn;
    }

    /**
     * @brief 選択ノードの 1 候補試行の実行体を探す。
     * @return 選択ノードならその実行体、それ以外なら nullptr。
     * @throws raden::util::Exception Debug ビルドのみ。node_id が範囲外の場合。
     */
    const ChoiceAttemptFn* TryGetChoiceAttemptFn(NodeId node_id) const {
        const std::uint32_t slot = choice_slots_[node_id];
        return (slot == kNoChoiceSlot) ? nullptr : &choice_attempt_fns_[slot];
    }

    /**
     * @brief 制約 (Constr) ノードを登録する。
     * @throws raden::util::Exception コンパイル済みの場合、またはラベルが空の場合。
     */
    template <class F, class... ReadVar>
        requires detail::ConstrFn<F, InSpec<ReadVar...>>
    NodeHandle<NodeType::Constr> AddConstrNode(Label label, const InSpec<ReadVar...>& input_vars, F&& func);

    /**
     * @brief 偽のキーを列挙する診断関数付きで制約 (Constr) ノードを登録する。
     * @param violated_keys 偽のキーをキー番号の昇順に返す。
     * @throws raden::util::Exception コンパイル済みの場合、またはラベルが空の場合。
     */
    template <class F, class D, class... ReadVar>
        requires detail::ConstrFn<F, InSpec<ReadVar...>> && detail::ViolatedKeysLister<D, InSpec<ReadVar...>>
    NodeHandle<NodeType::Constr> AddConstrNode(Label label, const InSpec<ReadVar...>& input_vars, F&& func,
                                               D&& violated_keys);

    /**
     * @brief Move の契約のノードを登録する。種別は制約 (Constr) で、偽でも伝播を止めず、破れを ModelState へ記録する。
     * @param find_violation nullopt を返せば適合、値を返せば破れで、値は説明 (空でもよい)。
     * @throws raden::util::Exception コンパイル済みの場合、またはラベルが空の場合。
     */
    template <class F, class... ReadVar>
        requires detail::MoveContractFn<F, InSpec<ReadVar...>>
    NodeHandle<NodeType::Constr> AddMoveContractNode(Label label, const InSpec<ReadVar...>& input_vars,
                                                     F&& find_violation);

    /**
     * @brief 偽のキーを列挙する診断関数付きで Move の契約のノードを登録する。
     * @param find_violation 3 引数版と同じ。
     * @param violated_keys 偽のキーをキー番号の昇順に返す。
     * @throws raden::util::Exception コンパイル済みの場合、またはラベルが空の場合。
     */
    template <class F, class D, class... ReadVar>
        requires detail::MoveContractFn<F, InSpec<ReadVar...>> && detail::ViolatedKeysLister<D, InSpec<ReadVar...>>
    NodeHandle<NodeType::Constr> AddMoveContractNode(Label label, const InSpec<ReadVar...>& input_vars,
                                                     F&& find_violation, D&& violated_keys);

    /**
     * @brief 制約ノードの偽のキーを列挙する診断関数を探す。
     * @return 診断関数を持つ制約ノードならその関数、それ以外なら nullptr。
     */
    const ViolatedKeysFn* TryGetViolatedKeysFn(const NodeId node_id) const {
        const auto it = violated_keys_fns_.find(node_id);
        return (it == violated_keys_fns_.end()) ? nullptr : &it->second;
    }

    /** @brief ノードが Move の契約 (`AddMoveContractNode`) かを返す。 */
    bool IsMoveContract(const NodeId node_id) const { return move_contract_node_ids_.contains(node_id); }

    /**
     * @brief 不変量 (Invariant) ノードを登録する。
     * @param func 購読の張り替えは入力記述子が行い、関数は購読に触れない。
     * @throws raden::util::Exception コンパイル済みの場合、ラベルが空の場合、または出力変数が重複するか
     *         既にいずれかのノードの出力である場合。
     */
    template <class F, class... ReadVar, class... WriteVar, class... WorkVar>
        requires detail::InvariantFn<F, InSpec<ReadVar...>, OutSpec<WriteVar...>, WorkSpec<WorkVar...>>
    NodeHandle<NodeType::Invariant> AddInvariantNode(Label label, const InSpec<ReadVar...>& input_vars,
                                                     const OutSpec<WriteVar...>& output_vars,
                                                     const WorkSpec<WorkVar...>& work_vars, F&& func);

    template <class T>
    bool HasProducerOfType(const Var<T>& output_var, NodeType type) const {
        return HasProducerOfTypeImpl(output_var.GetVarId(), type);
    }

    /**
     * @brief 変数が派生変数の生産者 (Invariant) を持つかを判定する。
     */
    bool HasDerivedProducer(VarId var_id) const { return HasProducerOfTypeImpl(var_id, NodeType::Invariant); }

    /**
     * @brief 出力変数の列が、並びまで出力と一致する既存の type=K 種別ノードがあるかを判定する。
     * @return 空の列は false。既存ノードの出力が要求の上位集合である場合と、同じ集合でも並びが違う場合も false。
     * @complexity 平均 O(N) (N は出力変数の数)。
     */
    template <NodeType K, class OutputVarLike>
    bool HasExactProducer(const OutputVarLike& output_vars) const {
        return FindExactProducer<K>(detail::VarUtility::CollectVarIds(output_vars)).has_value();
    }

    /**
     * @brief 冪等取得で再利用する既存の type=K 種別ノードを探す。
     *
     * 一致の判定は `HasExactProducer<K>` と同じ。入力変数は並びと重複数を問わず集合で比べる。
     * @return 出力が一致するノードが無ければ nullopt。
     * @throws raden::util::Exception 出力が一致するノードの入力構成が今回の要求と一致しない場合。
     * @complexity 平均 O(N log N + M) (N は既存ノードと要求の入力辺の総数、M は出力変数の数)。
     */
    template <NodeType K, class InputVarLike, class OutputVarLike>
    std::optional<NodeHandle<K>> FindReusableProducer(const InputVarLike& input_vars,
                                                      const OutputVarLike& output_vars) const {
        const std::optional<NodeId> node_id = FindExactProducer<K>(detail::VarUtility::CollectVarIds(output_vars));
        if (!node_id) return std::nullopt;
        if (SortedUnique(nodes_[*node_id].GetInputVarIds()) !=
            SortedUnique(detail::VarUtility::CollectVarIds(input_vars))) [[unlikely]] {
            throw raden::util::Exception(
                "既存ノードの再利用要求が登録済み定義と一致しません。"
                "同一の出力変数名 (冪等性キー) に対して異なる入力構成のノードを登録しようとしています。"
                "冪等性キーの合成に識別子の織り込み漏れがある可能性があります。"
                "(NodeId=" +
                std::to_string(node_id->ToIndex()) + ")");
        }
        return MakeNodeHandle<K>(*node_id);
    }

    /**
     * @brief 可変決定変数 ID 群 (Move / Repair / Choice の出力変数) を昇順・重複なしで返す。
     *
     * 探索が値を書き換える決定変数であり、解に保存すべき変数と一致する。Move も追随ノードも張らずに値を固定した
     * 決定変数は含まない。
     * @pre コンパイル済みであること (未コンパイルでは空)。
     * @complexity O(変数数)
     */
    std::vector<VarId> GetMutableDecisionVarIds() const {
        std::vector<VarId> ids;
        for (const VarId var_id : compiled_graph_.is_mutable_decision_var.GetKeys()) {
            if (compiled_graph_.is_mutable_decision_var[var_id]) ids.push_back(var_id);
        }
        return ids;
    }

    const raden::util::IdVector<NodeId, Node>& GetNodes() const noexcept { return nodes_; }

    /**
     * @brief 指定ノードを返す。
     * @pre node_id が登録済みであること。
     * @throws raden::util::Exception Debug ビルドのみ。node_id が範囲外の場合。
     */
    const Node& GetNode(NodeId node_id) const noexcept(!raden::kIsDebug) { return nodes_[node_id]; }

    /**
     * @brief 全ノードの登録時の選出確率重みを返す。
     * @return Move 以外のノードの重みは 0.0。コンパイルで変わらない。
     */
    const raden::util::IdVector<NodeId, double>& GetSelectionWeights() const noexcept { return selection_weights_; }

    /**
     * @brief 選出できる Move (正の選出重みを持つ Move) が 1 つ以上あるか返す。
     * @pre コンパイル済みであること。
     */
    bool HasSelectableMove() const noexcept { return compiled_graph_.total_selection_weight > 0.0; }

    /**
     * @brief 指定ノードの名前 (表示名) を返す。
     * @return SetName で付けた名前、付けていなければラベルへの const 参照。
     * @pre node_id が登録済みであること。
     * @throws raden::util::Exception Debug ビルドのみ。node_id が範囲外の場合。
     */
    const std::string& GetNodeName(NodeId node_id) const noexcept(!raden::kIsDebug) { return node_names_[node_id]; }

    /**
     * @brief 指定ノードの登録時のラベルを返す。
     * @pre node_id が登録済みであること。
     * @throws raden::util::Exception Debug ビルドのみ。node_id が範囲外の場合。
     */
    const std::string& GetNodeLabel(NodeId node_id) const noexcept(!raden::kIsDebug) {
        return node_labels_[node_id];
    }

    /**
     * @brief 指定ノードの説明 (人が読む文) を返す。
     * @return 付けていなければ空。
     * @pre node_id が登録済みであること。
     */
    std::string_view GetNodeDescription(const NodeId node_id) const noexcept {
        const auto it = node_descriptions_.find(node_id);
        return it == node_descriptions_.end() ? std::string_view{} : std::string_view{it->second};
    }

    /**
     * @brief ノードに名前 (表示名) と説明を組で付ける。既存の名前と説明は上書きされ、説明を省けば説明は無しになる。
     *
     * 名前は表示専用で、一意でなくてよく、同一性やノードの検索には使わない。
     * @throws raden::util::Exception ハンドルのノードが未登録/範囲外、コンパイル済み、または名前が空の場合。
     */
    template <NodeType K>
    void SetName(const NodeHandle<K> node_handle, std::string name, std::string description = {}) {
        detail::ThrowIfCompiled(compiled_, __func__);
        const NodeId node_id = node_handle.GetNodeId();
        if (node_id.IsUndefined() || !(node_id.ToIndex() < nodes_.size())) [[unlikely]] {
            throw raden::util::Exception("名前を付けるノードが登録されていません。");
        }
        if (name.empty()) [[unlikely]] {
            throw raden::util::Exception("ノードの名前が空です。");
        }
        node_names_[node_id] = std::move(name);
        expr_labels_.erase(node_id);
        if (description.empty()) {
            node_descriptions_.erase(node_id);
        } else {
            node_descriptions_.insert_or_assign(node_id, std::move(description));
        }
    }

    /**
     * @brief 式から作ったノードの名前の材料を付ける。既存のものは上書きされる。
     *
     * ノードの名前 (`GetNodeName`) とラベルは変わらない。`SetName` で名前を付けると消える。
     * @throws raden::util::Exception node_id が未登録/範囲外、コンパイル済み、または parts が空の場合。
     */
    void SetExprLabel(const NodeId node_id, std::vector<detail::ExprLabelPart> parts) {
        detail::ThrowIfCompiled(compiled_, __func__);
        if (node_id.IsUndefined() || !(node_id.ToIndex() < nodes_.size())) [[unlikely]] {
            throw raden::util::Exception("式の名前を付けるノードが登録されていません。");
        }
        if (parts.empty()) [[unlikely]] {
            throw raden::util::Exception("ノードの式の名前が空です。");
        }
        expr_labels_[node_id] = std::move(parts);
    }

    /**
     * @brief 式から作ったノードの名前の材料を返す。
     * @return `SetExprLabel` で付けた後に `SetName` で名前を付けていないノードは、付けた材料。それ以外は空。
     */
    std::span<const detail::ExprLabelPart> GetExprLabel(const NodeId node_id) const noexcept {
        const auto it = expr_labels_.find(node_id);
        if (it == expr_labels_.end()) return {};
        return it->second;
    }

    /**
     * @brief ノードの参照表示 (ID・種別・名前) を合成する。
     * @return `[Node <id>] <種別の小文字>/<名前>` の形の文字列。
     * @throws raden::util::Exception node_id が未定義、または範囲外の場合。
     */
    std::string FormatNodeRef(NodeId node_id) const {
        return "[Node " + std::to_string(node_id.ToIndex()) + "] " +
               std::string(ToLowerString(nodes_.at(node_id).GetNodeType())) + "/" + node_names_.at(node_id);
    }

    /**
     * @brief トポロジカル順序のノード ID 列を返す。
     * @return 入力の生産者がすべて並んだノードのうち、(種別の順位 Move < Constr < Repair < Choice < Invariant,
     *         NodeId) の最小のものから順に並べるので、同じ定義からは同じ列になる。
     */
    const std::vector<NodeId>& GetTopoNodeIdOrder() const noexcept { return compiled_graph_.topo_node_id_order; }

    /**
     * @brief 指定ノードのトポロジカル順序番号を返す。
     * @pre コンパイル済みであり node_id が登録済みであること。
     * @throws raden::util::Exception Debug ビルドのみ。node_id が範囲外の場合。
     */
    std::size_t GetTopoOrderNo(NodeId node_id) const noexcept(!raden::kIsDebug) {
        return compiled_graph_.topo_order_nos[node_id];
    }

    /**
     * @brief 変数ごとの生産者ノード群 (Move 含む全種別) を返す。
     * @pre コンパイル済みであること。
     */
    const detail::VarNodeAdjacency& GetVarProducerNodeIds() const noexcept {
        return compiled_graph_.var_producer_node_ids;
    }

    /**
     * @brief 指定変数の生産者ノード群 (Move 含む全種別) を返す。
     * @return 昇順・重複排除済み。
     * @pre コンパイル済みであり var_id が範囲内であること。
     * @throws raden::util::Exception Debug ビルドのみ。var_id が範囲外の場合。
     * @complexity O(1)
     */
    detail::NodeIdRange GetVarProducerNodeIds(VarId var_id) const noexcept(!raden::kIsDebug) {
        return compiled_graph_.var_producer_node_ids[var_id];
    }

    /**
     * @brief 指定変数の消費者ノード群を返す。
     * @return 昇順・重複排除済み。
     * @pre コンパイル済みであり var_id が範囲内であること。
     * @throws raden::util::Exception Debug ビルドのみ。var_id が範囲外の場合。
     * @complexity O(1)
     */
    detail::NodeIdRange GetVarConsumerNodeIds(VarId var_id) const noexcept(!raden::kIsDebug) {
        return compiled_graph_.var_consumer_node_ids[var_id];
    }

    /**
     * @brief ノード定義をコンパイルし、トポロジカル順序と選出重みを確定する。
     * @post コンパイル済み状態になる。例外を送出した場合はコンパイル前のまま変わらない。
     * @throws raden::util::Exception 既にコンパイル済みの場合。
     * @throws raden::util::Exception ノードの入力変数と出力変数に同一の変数がある場合。
     * @throws raden::util::Exception ノードが参照する変数 ID が var_size 以上の場合 (Release でも検査する)。
     * @throws raden::util::Exception 変数とノードの依存の対の数、またはノード ID が 32 ビットに収まらない場合。
     * @throws raden::util::Exception Move の伝播が同一変数を出力する追随ノード (Repair / Choice) へ
     *         到達し得る場合。
     * @throws raden::util::Exception Track を持つ Move の出力変数に Track 変数を入力とする追随ノードが無い場合。
     * @throws raden::util::Exception Peek で読み取る変数への追随が追随ノードで構成されている場合。
     * @throws raden::util::Exception 変数の依存関係に循環がある場合。
     * @note ノードか Move が 1 つも無い (または Move が全て重み 0 の) 構成は拒否しない。選出できる Move があるかは
     *       HasSelectableMove() が返す。
     */
    void Compile(std::size_t var_size) {
        detail::ThrowIfCompiled(compiled_, __func__);
        ThrowIfNodeInputOutputOverlap();
        CompiledGraph graph;
        BuildStaticDependencyGraph(graph, var_size);
        ThrowIfMoveFollowerSharedOutputReachable(graph);
        ThrowIfMoveTrackPeekMismatchFollowers(graph);
        BuildTopoNodeIdOrder(graph);
        CalcSelectionWeightPrefix(graph);
        CollectMutableDecisionVarIds(graph, var_size);
        compiled_graph_ = std::move(graph);
        compiled_ = true;
    }

    /**
     * @brief コンパイルの産物を捨て、コンパイル前に戻す。
     * @post コンパイル前の状態になり、コンパイルの産物は空になる。定義 (登録したノードと登録時の選出重み) は残る。
     *       未コンパイルで呼んだ場合は何も変わらない。
     * @complexity O(産物の大きさ) (解放)。
     */
    void DiscardCompiled() noexcept {
        compiled_graph_ = CompiledGraph{};
        compiled_ = false;
    }

    /**
     * @brief 選出重みに基づきルートノード ID を確率的に選出する。
     * @pre コンパイル済みで、選出できる Move があること (`HasSelectableMove()`)。
     * @post 選ぶノードは、乱数の値ごとに、全ノードの登録時の選出重みを NodeId の順に累積して引いた場合と同じ
     *       (重み 0 のノードは選ばない)。
     * @throws raden::util::Exception (Debug 限定) コンパイル前、または選出できる Move が無い場合。
     * @complexity O(log M) (M は正の選出重みを持つ Move の数)
     */
    NodeId SelectRootNodeId(detail::UniformRealSource auto& rng) const {
        if constexpr (raden::kIsDebug) {
            detail::ThrowIfUncompiled(compiled_, __func__);
            if (!HasSelectableMove()) [[unlikely]] {
                throw raden::util::Exception("選出できる Move が無いため、ルートノードを選出できません。");
            }
        }

        const std::vector<double>& prefix = compiled_graph_.selectable_weight_prefix;
        const double total = compiled_graph_.total_selection_weight;
        const double r = rng.DrawReal(0.0, total);
        auto it = std::upper_bound(prefix.begin(), prefix.end(), r);
        if (it == prefix.end()) [[unlikely]] {
            it = std::lower_bound(prefix.begin(), prefix.end(), total);
        }
        return compiled_graph_.selectable_node_ids[static_cast<std::size_t>(it - prefix.begin())];
    }

    /**
     * @brief 依存グラフの辺数を返す。
     *
     * 辺は、ある変数を出力するノード p とその変数を入力に持つノード c が異なるときの p → c で、同じ組は変数をまたいでも
     * 1 本と数える (Move の Track / Peek はノードの入力に載らないので辺を作らない)。
     * @pre Compile 済みであること (未 Compile では 0)。
     */
    std::size_t GetEdgeCount() const noexcept { return compiled_graph_.num_edges; }

   private:
    template <class G, class... ReadVar>
    NodeHandle<NodeType::Constr> AddConstrNodeImpl(Label label, const InSpec<ReadVar...>& input_vars, G&& eval);

    template <class D, class... ReadVar>
    void RegisterViolatedKeysFn(NodeId node_id, const InSpec<ReadVar...>& input_vars, D&& violated_keys);

    template <NodeType Kind, class... OutputVar>
    std::vector<VarId> CheckOperationOutputs(const OutSpec<OutputVar...>& output_vars, const char* func_name) const {
        static_assert((IsVarLikeV<OutputVar> && ...),
                      "モデルに登録された変数以外を関数の出力変数に取ることはできません。");
        static_assert(
            (OperationOutput<OutputVar> && ...),
            "近傍操作 (操作履歴) に対応しない型 (operator== と決定的ハッシュを持たない型、Invariant 出力専用の型) "
            "を操作ノード (Move / Repair / Choice) の出力変数に取ることはできません。");
        detail::ThrowIfCompiled(compiled_, func_name);
        auto output_var_ids = detail::VarUtility::CollectVarIds(output_vars);
        ThrowIfDuplicateOutputVarIds(output_var_ids);
        ThrowIfProducerConflict(output_var_ids, Kind);
        return output_var_ids;
    }

    template <NodeType Kind, class InputRefs, class OutputRefs, class F>
    NodeHandle<Kind> AddOperationNodeImpl(double selection_weight, std::vector<VarId> input_var_ids,
                                          std::vector<VarId> output_var_ids, InputRefs input_refs,
                                          OutputRefs output_refs, F&& func, Label label,
                                          std::vector<VarId> move_track_var_ids = {},
                                          std::vector<VarId> move_peek_var_ids = {});

    void ThrowIfNodeInputOutputOverlap() const {
        std::vector<VarId> sorted_output_var_ids;
        for (const auto node_id : nodes_.GetKeys()) {
            const auto& node = nodes_[node_id];
            const std::vector<VarId>& output_var_ids = node.GetOutputVarIds();
            if (output_var_ids.empty()) continue;

            sorted_output_var_ids.assign(output_var_ids.begin(), output_var_ids.end());
            std::sort(sorted_output_var_ids.begin(), sorted_output_var_ids.end());
            for (const VarId input_var_id : node.GetInputVarIds()) {
                if (std::binary_search(sorted_output_var_ids.begin(), sorted_output_var_ids.end(), input_var_id))
                    [[unlikely]] {
                    throw raden::util::Exception("入力変数と出力変数に同一変数が含まれています。 ノード：" +
                                                     FormatNodeRef(node_id));
                }
            }
        }
    }

    void BuildStaticDependencyGraph(CompiledGraph& graph, std::size_t var_size) const {
        std::vector<std::pair<VarId, NodeId>> producer_pairs;
        std::vector<std::pair<VarId, NodeId>> consumer_pairs;
        for (const auto node_id : nodes_.GetKeys()) {
            const auto& node = nodes_[node_id];
            for (const VarId input_var_id : node.GetInputVarIds()) {
                consumer_pairs.emplace_back(input_var_id, node_id);
            }
            for (const VarId output_var_id : node.GetOutputVarIds()) {
                producer_pairs.emplace_back(output_var_id, node_id);
            }
        }
        graph.var_producer_node_ids = detail::VarNodeAdjacency(var_size, std::move(producer_pairs));
        graph.var_consumer_node_ids = detail::VarNodeAdjacency(var_size, std::move(consumer_pairs));

        graph.downstream_node_ids.resize(nodes_.size(), {});
        for (std::size_t index = 0; index < var_size; ++index) {
            const VarId var_id = VarId::FromIndex(index);
            const detail::NodeIdRange producers = graph.var_producer_node_ids[var_id];
            const detail::NodeIdRange consumers = graph.var_consumer_node_ids[var_id];

            for (const NodeId producer_node_id : producers) {
                for (const NodeId consumer_node_id : consumers) {
                    if (producer_node_id != consumer_node_id) {
                        graph.downstream_node_ids[producer_node_id].push_back(consumer_node_id);
                    }
                }
            }
        }

        for (const NodeId node_id : nodes_.GetKeys()) {
            raden::util::Unique(graph.downstream_node_ids[node_id]);
        }

        graph.num_edges = 0;
        for (const NodeId node_id : nodes_.GetKeys()) {
            graph.num_edges += graph.downstream_node_ids[node_id].size();
        }
    }

    void ThrowIfMoveFollowerSharedOutputReachable(const CompiledGraph& graph) const {
        std::unordered_set<VarId> candidate_var_ids;
        for (const auto& [var_id, mask] : producer_types_) {
            const bool has_follower = mask.test(static_cast<std::size_t>(NodeType::Repair)) ||
                                      mask.test(static_cast<std::size_t>(NodeType::Choice));
            if (mask.test(static_cast<std::size_t>(NodeType::Move)) && has_follower) {
                candidate_var_ids.insert(var_id);
            }
        }
        if (candidate_var_ids.empty()) return;

        raden::util::IdVector<VarId, bool> is_move_output(graph.var_consumer_node_ids.size(), false);
        raden::util::IdVector<NodeId, bool> visited(nodes_.size(), false);
        std::vector<NodeId> visited_node_ids;
        std::vector<NodeId> stack;
        for (const auto move_node_id : nodes_.GetKeys()) {
            const Node& move_node = nodes_[move_node_id];
            if (move_node.GetNodeType() != NodeType::Move) continue;

            const std::vector<VarId>& move_outputs = move_node.GetOutputVarIds();
            const bool has_candidate = std::any_of(move_outputs.begin(), move_outputs.end(),
                                                   [&](VarId id) { return candidate_var_ids.contains(id); });
            if (!has_candidate) continue;

            for (const VarId output_var_id : move_outputs) is_move_output[output_var_id] = true;

            const auto visit = [&](const NodeId node_id) {
                visited[node_id] = true;
                visited_node_ids.push_back(node_id);
            };
            const auto push_consumers = [&](const std::vector<VarId>& output_var_ids) {
                for (const VarId output_var_id : output_var_ids) {
                    for (const NodeId child_id : graph.var_consumer_node_ids[output_var_id]) {
                        if (!visited[child_id]) {
                            visit(child_id);
                            stack.push_back(child_id);
                        }
                    }
                }
            };
            visit(move_node_id);
            push_consumers(move_outputs);

            while (!stack.empty()) {
                const NodeId node_id = stack.back();
                stack.pop_back();
                const Node& node = nodes_[node_id];

                if (detail::IsFollowerType(node.GetNodeType())) {
                    for (const VarId follower_output_id : node.GetOutputVarIds()) {
                        if (is_move_output[follower_output_id]) [[unlikely]] {
                            throw raden::util::Exception(
                                "Move の伝播で、同一変数を出力する Repair / Choice が発火し得ます。同一変数への"
                                "書き込みは 1 回の伝播で Move か Repair / Choice のどちらか一方に限定してください。"
                                " Move ノード：" +
                                FormatNodeRef(move_node_id) + " 追随ノード：" + FormatNodeRef(node_id) +
                                "（VarId=" + std::to_string(follower_output_id.ToIndex()) + "）");
                        }
                    }
                }

                push_consumers(node.GetOutputVarIds());
            }

            for (const VarId output_var_id : move_outputs) is_move_output[output_var_id] = false;
            for (const NodeId node_id : visited_node_ids) visited[node_id] = false;
            visited_node_ids.clear();
        }
    }

    std::optional<NodeId> FindFollowerProducer(VarId var_id) const {
        const auto it = single_producer_node_ids_.find(var_id);
        if (it == single_producer_node_ids_.end() || !detail::IsFollowerType(nodes_[it->second].GetNodeType())) {
            return std::nullopt;
        }
        return it->second;
    }

    void ThrowIfMoveTrackPeekMismatchFollowers(const CompiledGraph& graph) const {
        if (move_track_var_ids_.empty() && move_peek_var_ids_.empty()) return;

        raden::util::IdVector<VarId, std::optional<VarId>> followed_via(graph.var_consumer_node_ids.size());
        raden::util::IdVector<NodeId, bool> marked(nodes_.size(), false);
        std::vector<NodeId> marked_follower_ids;
        for (const auto node_id : nodes_.GetKeys()) {
            const auto track_it = move_track_var_ids_.find(node_id);
            const auto peek_it = move_peek_var_ids_.find(node_id);
            if (track_it == move_track_var_ids_.end() && peek_it == move_peek_var_ids_.end()) continue;

            for (const VarId out_id : nodes_[node_id].GetOutputVarIds()) {
                const std::optional<NodeId> follower_id = FindFollowerProducer(out_id);
                if (!follower_id.has_value() || marked[*follower_id]) continue;
                marked[*follower_id] = true;
                marked_follower_ids.push_back(*follower_id);
                for (const VarId input_id : nodes_[*follower_id].GetInputVarIds()) {
                    if (!followed_via[input_id].has_value()) followed_via[input_id] = out_id;
                }
            }

            if (track_it != move_track_var_ids_.end()) {
                for (const VarId track_id : track_it->second) {
                    if (!followed_via[track_id].has_value()) [[unlikely]] {
                        throw raden::util::Exception(
                            "Move が Track で変数を読み取っていますが、その変数を入力に持ち Move の出力変数を書く "
                            "Repair / Choice がありません。Track した変数の変化に出力を追随させる Repair / Choice を"
                            "登録するか、追随が不要な場合は Peek を使用してください。 Move ノード：" +
                            FormatNodeRef(node_id) + "（TrackVarId=" + std::to_string(track_id.ToIndex()) + "）");
                    }
                }
            }
            if (peek_it != move_peek_var_ids_.end()) {
                for (const VarId peek_id : peek_it->second) {
                    if (followed_via[peek_id].has_value()) [[unlikely]] {
                        const VarId out_id = *followed_via[peek_id];
                        throw raden::util::Exception(
                            "Move が Peek で読み取る変数への追随が、出力変数を修復する Repair / Choice で構成されて"
                            "います。宣言と実態を一致させるため Track を使用してください。 Move ノード：" +
                            FormatNodeRef(node_id) + " 追随ノード：" + FormatNodeRef(*FindFollowerProducer(out_id)) +
                            "（PeekVarId=" + std::to_string(peek_id.ToIndex()) +
                            ", OutVarId=" + std::to_string(out_id.ToIndex()) + "）");
                    }
                }
            }

            for (const NodeId follower_id : marked_follower_ids) {
                marked[follower_id] = false;
                for (const VarId input_id : nodes_[follower_id].GetInputVarIds()) followed_via[input_id].reset();
            }
            marked_follower_ids.clear();
        }
    }

    void BuildTopoNodeIdOrder(CompiledGraph& graph) const {
        const std::size_t node_size = nodes_.size();

        raden::util::IdVector<NodeId, std::size_t> indegree(node_size, 0);
        for (const NodeId parent_node_id : nodes_.GetKeys()) {
            for (const NodeId child_node_id : graph.downstream_node_ids[parent_node_id]) {
                ++indegree[child_node_id];
            }
        }

        struct TopoQueueItem {
            int tie_break_rank;
            NodeId node_id;
        };
        struct TopoQueueComparator {
            bool operator()(const TopoQueueItem& a, const TopoQueueItem& b) const {
                if (a.tie_break_rank != b.tie_break_rank) return a.tie_break_rank > b.tie_break_rank;
                return a.node_id.ToIndex() > b.node_id.ToIndex();
            }
        };
        std::priority_queue<TopoQueueItem, std::vector<TopoQueueItem>, TopoQueueComparator> node_queue;

        for (const auto node_id : nodes_.GetKeys()) {
            if (indegree[node_id] == 0) {
                node_queue.push(TopoQueueItem{detail::TopoTieBreakRank(nodes_[node_id].GetNodeType()), node_id});
            }
        }

        std::vector<NodeId>& order = graph.topo_node_id_order;
        order.reserve(node_size);
        graph.topo_order_nos.resize(node_size, {});
        while (!node_queue.empty()) {
            const NodeId node_id = node_queue.top().node_id;
            node_queue.pop();
            graph.topo_order_nos[node_id] = order.size();
            order.push_back(node_id);

            for (const NodeId next_node_id : graph.downstream_node_ids[node_id]) {
                if (--indegree[next_node_id] == 0) {
                    node_queue.push(
                        TopoQueueItem{detail::TopoTieBreakRank(nodes_[next_node_id].GetNodeType()), next_node_id});
                }
            }
        }

        if (order.size() != node_size) [[unlikely]] {
            throw raden::util::Exception("変数の依存関係に循環があります。設計を見直してください。");
        }
    }

    void CalcSelectionWeightPrefix(CompiledGraph& graph) const {
        for (const auto node_id : nodes_.GetKeys()) {
            const double weight = selection_weights_[node_id];
            if (!(weight > 0.0)) continue;
            graph.total_selection_weight += weight;
            graph.selectable_node_ids.push_back(node_id);
            graph.selectable_weight_prefix.push_back(graph.total_selection_weight);
        }
    }

    bool HasProducerOfTypeImpl(VarId id, NodeType type) const {
        const auto it = producer_types_.find(id);
        return it != producer_types_.end() && it->second.test(static_cast<std::size_t>(type));
    }

    static void ThrowIfDuplicateOutputVarIds(const std::vector<VarId>& output_var_ids) {
        if (output_var_ids.size() < 2) return;
        std::vector<VarId> sorted_ids = output_var_ids;
        std::sort(sorted_ids.begin(), sorted_ids.end());
        const auto it = std::adjacent_find(sorted_ids.begin(), sorted_ids.end());
        if (it != sorted_ids.end()) [[unlikely]] {
            throw raden::util::Exception(
                "ノードの出力変数に重複があります（VarId=" + std::to_string(it->ToIndex()) +
                "）。同一変数を出力仕様へ 2 度指定することはできません。");
        }
    }

    void ThrowIfProducerConflict(const std::vector<VarId>& output_var_ids, NodeType incoming) const {
        for (const VarId id : output_var_ids) {
            const auto it = producer_types_.find(id);
            if (it == producer_types_.end()) continue;
            const std::bitset<kNodeTypeCount>& mask = it->second;
            for (std::size_t i = 0; i < kNodeTypeCount; ++i) {
                if (mask.test(i) && detail::IsProducerConflict(static_cast<NodeType>(i), incoming)) [[unlikely]] {
                    throw raden::util::Exception(
                        "出力変数が既にノード定義済みです（VarId=" + std::to_string(id.ToIndex()) +
                        "）。"
                        "重複登録を許可する場合は GetOrAdd 版を使用してください。");
                }
            }
        }
    }

    static void ThrowIfMoveReadsOwnOutput(const std::vector<VarId>& track_var_ids,
                                          const std::vector<VarId>& peek_var_ids,
                                          const std::vector<VarId>& output_var_ids) {
        if (track_var_ids.empty() && peek_var_ids.empty()) return;
        std::vector<VarId> sorted_output_var_ids(output_var_ids.begin(), output_var_ids.end());
        std::sort(sorted_output_var_ids.begin(), sorted_output_var_ids.end());
        const auto throw_if_any_output = [&](const std::vector<VarId>& read_var_ids) {
            for (const VarId id : read_var_ids) {
                if (std::binary_search(sorted_output_var_ids.begin(), sorted_output_var_ids.end(), id)) [[unlikely]] {
                    throw raden::util::Exception(
                        "Move の読み取り仕様に自身の出力変数が含まれています。出力変数の現在値は出力参照から"
                        "読み取れるため、Track / Peek に指定する必要はありません。（VarId=" +
                        std::to_string(id.ToIndex()) + "）");
                }
            }
        };
        throw_if_any_output(track_var_ids);
        throw_if_any_output(peek_var_ids);
    }

    void CollectMutableDecisionVarIds(CompiledGraph& graph, const std::size_t var_size) const {
        graph.is_mutable_decision_var.resize(var_size, false);
        for (const auto& node : nodes_) {
            if (node.GetNodeType() == NodeType::Move || detail::IsFollowerType(node.GetNodeType())) {
                for (const VarId var_id : node.GetOutputVarIds()) graph.is_mutable_decision_var[var_id] = true;
            }
        }
    }

    void MarkProducerVarIds(const std::vector<VarId>& output_var_ids, NodeType type) {
        for (const VarId id : output_var_ids) {
            producer_types_[id].set(static_cast<std::size_t>(type));
        }
    }

    void RecordSingleProducerNodeIds(const std::vector<VarId>& output_var_ids, NodeId node_id) {
        for (const VarId id : output_var_ids) {
            single_producer_node_ids_[id] = node_id;
        }
    }

    static std::vector<VarId> SortedUnique(std::vector<VarId> ids) {
        std::sort(ids.begin(), ids.end());
        ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
        return ids;
    }

    template <NodeType K>
    NodeHandle<K> MakeNodeHandle(NodeId node_id) const noexcept {
        return NodeHandle<K>(node_id, model_id_);
    }

    template <NodeType K>
    std::optional<NodeId> FindExactProducer(const std::vector<VarId>& ids) const {
        static_assert(K == NodeType::Invariant || detail::IsFollowerType(K),
                      "生産者の照合は Invariant / Repair / Choice のみ対応 (Move は複数生産者許容)");
        if (ids.empty()) return std::nullopt;
        const auto it = single_producer_node_ids_.find(ids.front());
        if (it == single_producer_node_ids_.end()) return std::nullopt;
        const Node& node = nodes_[it->second];
        if (node.GetNodeType() != K || node.GetOutputVarIds() != ids) return std::nullopt;
        return it->second;
    }

    static constexpr std::uint32_t kNoChoiceSlot = std::numeric_limits<std::uint32_t>::max();

    void RegisterNode(const NodeId node_id, Node node, const Label label, const double selection_weight,
                      std::vector<VarId> move_track_var_ids = {}, std::vector<VarId> move_peek_var_ids = {}) {
        if (label.Text().empty()) [[unlikely]] {
            throw raden::util::Exception("ノードのラベルが空です。");
        }
        if (node_id.ToIndex() != nodes_.size()) [[unlikely]] {
            throw raden::util::Exception("ノード ID が登録順と一致しません。 ノード：" + std::string(label.Text()));
        }
        if (!move_track_var_ids.empty()) move_track_var_ids_.emplace(node_id, std::move(move_track_var_ids));
        if (!move_peek_var_ids.empty()) move_peek_var_ids_.emplace(node_id, std::move(move_peek_var_ids));
        nodes_.push_back(std::move(node));
        node_names_.emplace_back(label.Text());
        node_labels_.emplace_back(label.Text());
        selection_weights_.push_back(selection_weight);
        choice_slots_.push_back(kNoChoiceSlot);
    }

    void RegisterChoiceAttemptFn(const NodeId node_id, ChoiceAttemptFn attempt_fn) {
        choice_slots_[node_id] = static_cast<std::uint32_t>(choice_attempt_fns_.size());
        choice_attempt_fns_.push_back(std::move(attempt_fn));
    }

    ModelId model_id_;
    raden::util::IdVector<NodeId, Node> nodes_;
    raden::util::IdVector<NodeId, std::string> node_labels_;
    raden::util::IdVector<NodeId, std::string> node_names_;
    std::unordered_map<NodeId, std::vector<detail::ExprLabelPart>> expr_labels_;
    std::unordered_map<NodeId, std::string> node_descriptions_;
    raden::util::IdVector<NodeId, double> selection_weights_;
    std::unordered_map<VarId, std::bitset<kNodeTypeCount>> producer_types_;
    std::unordered_map<VarId, NodeId> single_producer_node_ids_;
    raden::util::IdVector<NodeId, std::uint32_t> choice_slots_;
    std::vector<ChoiceAttemptFn> choice_attempt_fns_;
    std::unordered_map<NodeId, ViolatedKeysFn> violated_keys_fns_;
    std::unordered_set<NodeId> move_contract_node_ids_;
    std::unordered_map<NodeId, std::vector<VarId>> move_track_var_ids_;
    std::unordered_map<NodeId, std::vector<VarId>> move_peek_var_ids_;
    CompiledGraph compiled_graph_;
    bool compiled_ = false;
};

}  // namespace raden::cbls

#endif  // RADEN_CBLS_NODE_DEF_MANAGER_H
