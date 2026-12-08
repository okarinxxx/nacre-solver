#ifndef NACRE_CBLS_DYNAMIC_GRAPH_H
#define NACRE_CBLS_DYNAMIC_GRAPH_H

#include <algorithm>
#include <ostream>
#include <ranges>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/cbls/detail/history_var_impl.h"
#include "nacre/cbls/sequence.h"
#include "nacre/cbls/var.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/cbls/var_impl.h"
#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/strong_id.h"

namespace nacre {
namespace testing {
class TestAccessor;
}
namespace cbls {

/**
 * @brief 多重辺なし・辺順不同の動的有向グラフ。
 *
 * 辺の追加・削除と Resize によるノードの追加は、Rollback で直近の Commit / Rollback 時点へ巻き戻せる。
 *
 * @invariant 辺 (a → b) は GetToNodeIds(a) と GetFromNodeIds(b) の両方に現れ、片方だけには現れない。
 * @invariant 多重辺を持たない。各 (始点, 終点) の組は高々 1 個。
 * @note 追加・削除は O(degree)。密グラフ (次数が O(N)) では支配的になる。
 */
template <nacre::util::StrongIdType NodeId>
class DynamicGraph {
   private:
    enum class EdgeOperationType { Add, Erase };

    struct EdgeOperation {
        EdgeOperationType type;
        NodeId node_id1;
        NodeId node_id2;

        EdgeOperation(EdgeOperationType type_, NodeId node_id1_, NodeId node_id2_)
            : type(type_), node_id1(node_id1_), node_id2(node_id2_) {}
    };

   public:
    DynamicGraph() = default;

    /** @brief コピーは独立した値であり、巻き戻し義務 (Rollback 対象であること) は引き継がない。 */
    DynamicGraph(const DynamicGraph& other)
        : forward_graph_(other.forward_graph_),
          reverse_graph_(other.reverse_graph_),
          edge_operations_(other.edge_operations_) {}

    /**
     * @brief 巻き戻し義務を負う値からはムーブできない (値を取り出すならコピーする)。
     * @throws nacre::util::Exception other が巻き戻し義務を負っている場合。
     */
    DynamicGraph(DynamicGraph&& other)
        : forward_graph_(std::move(CheckMovable(other).forward_graph_)),
          reverse_graph_(std::move(other.reverse_graph_)),
          edge_operations_(std::move(other.edge_operations_)) {}

    /**
     * @brief 巻き戻し義務を負う値へは丸ごと代入できない (全構築で作り直すなら VarAccessor::RebuildValue を使う)。
     * @throws nacre::util::Exception 巻き戻し義務を負っている場合。
     */
    DynamicGraph& operator=(const DynamicGraph& other) {
        CheckAssignable();
        Assign(other);
        edge_operations_ = other.edge_operations_;
        return *this;
    }

    /**
     * @brief 隣接リストを写さずに移す。代入先の検査はコピー代入と、ムーブ元の検査はムーブ構築と同じ。
     * @throws nacre::util::Exception 自身か other が巻き戻し義務を負っている場合。
     */
    DynamicGraph& operator=(DynamicGraph&& other) {
        CheckAssignable();
        CheckMovable(other);
        forward_graph_ = std::move(other.forward_graph_);
        reverse_graph_ = std::move(other.reverse_graph_);
        edge_operations_ = std::move(other.edge_operations_);
        rollback_node_size_ = forward_graph_.size();
        return *this;
    }

    ~DynamicGraph() = default;

    /**
     * @brief ノード数を指定してバッファをリサイズする。
     * @post 順逆両グラフのノード数が node_size に揃う。操作ログは保持され、Rollback は
     *       本呼び出しをまたいで、ノード数も含めて直近の Commit / Rollback 時点まで巻き戻せる。
     * @throws nacre::util::Exception 現在サイズより小さい node_size を指定した場合。
     * @complexity O(node_size)
     */
    void Resize(std::size_t node_size) {
        if (!(forward_graph_.size() <= node_size)) [[unlikely]] {
            throw nacre::util::Exception(
                "DynamicGraph::Resize は縮小をサポートしません。current=" + std::to_string(forward_graph_.size()) +
                " requested=" + std::to_string(node_size));
        }
        forward_graph_.resize(node_size);
        reverse_graph_.resize(node_size);
        edge_operations_.reserve(node_size);
    }

    /**
     * @brief 各ノードのリストの要素順は保証されない (辺の削除と Rollback で変わり、同じ辺の集合でも並びは操作の
     *        履歴に依る)。
     */
    const auto& GetForwardGraph() const noexcept { return forward_graph_; }

    /**
     * @brief 各ノードのリストの要素順は保証されない (辺の削除と Rollback で変わり、同じ辺の集合でも並びは操作の
     *        履歴に依る)。
     */
    const auto& GetReverseGraph() const noexcept { return reverse_graph_; }

    std::size_t GetNodeSize() const noexcept { return forward_graph_.size(); }

    /**
     * @brief 有向辺 (node_id → to_node_id) を追加する。
     * @return 追加に成功すれば true。既に辺が存在する場合は false。
     * @post 追加成功なら、後続の Rollback の巻き戻し対象になる。辺が既存で false を返す場合は対象にならない。
     * @throws nacre::util::Exception ノード ID が範囲外の場合（Debug ビルドのみ検査）。
     * @complexity O(degree(node_id))。
     */
    bool AddEdge(NodeId node_id, NodeId to_node_id) { return AddEdgeImpl<true>(node_id, to_node_id); }

    /**
     * @brief 有向辺 (node_id → to_node_id) を削除する。
     * @return 削除に成功すれば true。辺が存在しない場合は false。
     * @post 削除成功なら、後続の Rollback の巻き戻し対象になる。辺が無く false を返す場合は対象にならない。
     * @throws nacre::util::Exception ノード ID が範囲外、または逆方向グラフとの不整合がある場合
     *         （Debug ビルドのみ検査）。
     * @complexity O(outdegree(node_id) + indegree(to_node_id))
     */
    bool EraseEdge(NodeId node_id, NodeId to_node_id) { return EraseEdgeImpl<true>(node_id, to_node_id); }

    /**
     * @brief 指定ノードから出る隣接ノード ID 群を返す。
     * @return 次のグラフ変更まで有効。要素順は保証されない (同じ辺の集合でも並びは操作の履歴に
     *         依る)。
     * @throws nacre::util::Exception ノード ID が範囲外の場合（Debug ビルドのみ検査）。
     */
    const std::vector<NodeId>& GetToNodeIds(NodeId node_id) const noexcept(!nacre::kIsDebug) {
        CheckNodeId(node_id);
        return forward_graph_[node_id];
    }

    /**
     * @brief 指定ノードへ入る隣接ノード ID 群を返す。
     * @return 次のグラフ変更まで有効。要素順は保証されない (同じ辺の集合でも並びは操作の履歴に
     *         依る)。
     * @throws nacre::util::Exception ノード ID が範囲外の場合（Debug ビルドのみ検査）。
     */
    const std::vector<NodeId>& GetFromNodeIds(NodeId node_id) const noexcept(!nacre::kIsDebug) {
        CheckNodeId(node_id);
        return reverse_graph_[node_id];
    }

    /**
     * @brief 指定ノードから出る全辺を削除する。
     * @post 削除した辺は Rollback で復元できる。
     * @throws nacre::util::Exception ノード ID が範囲外、または逆方向グラフとの不整合がある場合
     *         （Debug ビルドのみ検査）。
     * @complexity O(Σ indegree(out_node))。
     */
    void ClearToEdges(NodeId node_id) {
        CheckNodeId(node_id);

        std::vector<NodeId>& out_node_ids = forward_graph_[node_id];
        for (const NodeId out_node_id : out_node_ids) {
            std::vector<NodeId>& in_node_ids = reverse_graph_[out_node_id];
            auto it = std::find(in_node_ids.begin(), in_node_ids.end(), node_id);

            if constexpr (nacre::kIsDebug) {
                if (it == in_node_ids.end()) [[unlikely]] {
                    throw nacre::util::Exception("reverse_graph_のエッジ削除に失敗しました。");
                }
            }

            *it = in_node_ids.back();
            in_node_ids.pop_back();

            edge_operations_.emplace_back(EdgeOperationType::Erase, node_id, out_node_id);
        }

        out_node_ids.clear();
    }

    /**
     * @brief 指定ノードへ入る全辺を削除する。
     * @post 削除した辺は Rollback で復元できる。
     * @throws nacre::util::Exception ノード ID が範囲外、または順方向グラフとの不整合がある場合
     *         （Debug ビルドのみ検査）。
     * @complexity O(Σ outdegree(in_node))。
     */
    void ClearFromEdges(NodeId node_id) {
        CheckNodeId(node_id);

        std::vector<NodeId>& in_node_ids = reverse_graph_[node_id];
        for (const NodeId in_node_id : in_node_ids) {
            std::vector<NodeId>& out_node_ids = forward_graph_[in_node_id];
            auto it = std::find(out_node_ids.begin(), out_node_ids.end(), node_id);

            if constexpr (nacre::kIsDebug) {
                if (it == out_node_ids.end()) [[unlikely]] {
                    throw nacre::util::Exception("forward_graph_のエッジ削除に失敗しました。");
                }
            }

            *it = out_node_ids.back();
            out_node_ids.pop_back();

            edge_operations_.emplace_back(EdgeOperationType::Erase, in_node_id, node_id);
        }

        in_node_ids.clear();
    }

    void ClearEdges(NodeId node_id) {
        ClearToEdges(node_id);
        ClearFromEdges(node_id);
    }

    void ClearEdges() {
        for (const NodeId node_id : forward_graph_.GetKeys()) {
            ClearEdges(node_id);
        }
    }

    friend std::ostream& operator<<(std::ostream& os, const DynamicGraph<NodeId>& graph) {
        for (const auto node_id : graph.forward_graph_.GetKeys()) {
            os << node_id << " -> ";
            for (const auto& edge : graph.forward_graph_[node_id]) {
                os << "[" << edge << "]";
            }
            os << "\n";
        }
        return os;
    }

    /**
     * @brief 辺の順序に依存せずにグラフ構造を比べる。
     * @complexity O(Σ degree²)
     */
    bool operator==(const DynamicGraph<NodeId>& other) const {
        if (forward_graph_.size() != other.forward_graph_.size()) return false;
        for (const NodeId id : forward_graph_.GetKeys()) {
            const std::vector<NodeId>& lhs = forward_graph_[id];
            const std::vector<NodeId>& rhs = other.forward_graph_[id];
            if (lhs.size() != rhs.size()) return false;
            if (!std::ranges::is_permutation(lhs, rhs)) return false;
        }
        return true;
    }
    friend bool CustomNearEqual(std::type_identity<DynamicGraph>, const DynamicGraph& a, const DynamicGraph& b) {
        return a == b;
    }

   private:
    friend class detail::HistoryVarImpl<VarImpl<DynamicGraph<NodeId>>, DynamicGraph<NodeId>>;
    friend class ::nacre::testing::TestAccessor;

    void BeginTransaction() {
        edge_operations_.clear();
        rollback_node_size_ = forward_graph_.size();
        in_transaction_ = true;
    }

    DynamicGraph& Assign(const DynamicGraph& other) {
        forward_graph_ = other.forward_graph_;
        reverse_graph_ = other.reverse_graph_;
        edge_operations_.clear();
        rollback_node_size_ = forward_graph_.size();
        return *this;
    }

    void Commit() {
        edge_operations_.clear();
        in_transaction_ = false;
    }

    void Rollback() {
        if (!in_transaction_) return;

        while (!edge_operations_.empty()) {
            const EdgeOperation operation = edge_operations_.back();
            edge_operations_.pop_back();

            if (operation.type == EdgeOperationType::Add) {
                [[maybe_unused]] const bool success = EraseEdgeImpl<false>(operation.node_id1, operation.node_id2);

                if constexpr (nacre::kIsDebug) {
                    if (!success) [[unlikely]] {
                        throw nacre::util::Exception("エッジ削除に失敗しました。");
                    }
                }
            } else {
                [[maybe_unused]] const bool success = AddEdgeImpl<false>(operation.node_id1, operation.node_id2);

                if constexpr (nacre::kIsDebug) {
                    if (!success) [[unlikely]] {
                        throw nacre::util::Exception("エッジ追加に失敗しました。");
                    }
                }
            }
        }
        forward_graph_.resize(rollback_node_size_);
        reverse_graph_.resize(rollback_node_size_);

        in_transaction_ = false;
    }

    void CheckAssignable() const {
        if (in_transaction_) [[unlikely]] {
            throw nacre::util::Exception(
                "巻き戻し義務を負う値へは丸ごと代入できません。"
                "全構築で値全体を作り直す場合は VarAccessor::RebuildValue を使用してください。");
        }
    }

    static DynamicGraph& CheckMovable(DynamicGraph& other) {
        if (other.in_transaction_) [[unlikely]] {
            throw nacre::util::Exception(
                "巻き戻し義務を負う値からはムーブできません。"
                "値を取り出す場合はコピーしてください。");
        }
        return other;
    }

    template <bool record_operation>
    bool AddEdgeImpl(NodeId node_id, NodeId to_node_id) {
        CheckNodeId(node_id);
        CheckNodeId(to_node_id);

        for (const NodeId out_node_id : forward_graph_[node_id]) {
            if (out_node_id == to_node_id) {
                return false;
            }
        }

        forward_graph_[node_id].emplace_back(to_node_id);
        reverse_graph_[to_node_id].emplace_back(node_id);

        if constexpr (record_operation) {
            edge_operations_.emplace_back(EdgeOperationType::Add, node_id, to_node_id);
        }
        return true;
    }
    template <bool record_operation>
    bool EraseEdgeImpl(NodeId node_id, NodeId to_node_id) noexcept(!nacre::kIsDebug && !record_operation) {
        CheckNodeId(node_id);
        CheckNodeId(to_node_id);

        std::vector<NodeId>& out_node_ids = forward_graph_[node_id];
        for (auto it = out_node_ids.begin(); it != out_node_ids.end(); ++it) {
            if (*it == to_node_id) {
                *it = out_node_ids.back();
                out_node_ids.pop_back();

                [[maybe_unused]] bool success = false;
                std::vector<NodeId>& in_node_ids = reverse_graph_[to_node_id];
                for (auto rev_it = in_node_ids.begin(); rev_it != in_node_ids.end(); ++rev_it) {
                    if (*rev_it == node_id) {
                        *rev_it = in_node_ids.back();
                        in_node_ids.pop_back();
                        success = true;
                        break;
                    }
                }

                if constexpr (nacre::kIsDebug) {
                    if (!success) [[unlikely]] {
                        throw nacre::util::Exception("reverse_graph_のエッジ削除に失敗しました。");
                    }
                }

                if constexpr (record_operation) {
                    edge_operations_.emplace_back(EdgeOperationType::Erase, node_id, to_node_id);
                }
                return true;
            }
        }
        return false;
    }

    void CheckNodeId([[maybe_unused]] NodeId node_id) const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            if (!forward_graph_.contains(node_id)) [[unlikely]] {
                throw nacre::util::Exception("指定されたノードIDがグラフに存在しません。node_id=" +
                                                 node_id.ToString());
            }
        }
    }

    nacre::util::IdVector<NodeId, std::vector<NodeId>> forward_graph_;
    nacre::util::IdVector<NodeId, std::vector<NodeId>> reverse_graph_;
    std::vector<EdgeOperation> edge_operations_;
    std::size_t rollback_node_size_ = 0;
    bool in_transaction_ = false;
};

template <class NodeId>
class VarImpl<DynamicGraph<NodeId>>
    : public detail::HistoryVarImpl<VarImpl<DynamicGraph<NodeId>>, DynamicGraph<NodeId>> {
    using Base = detail::HistoryVarImpl<VarImpl<DynamicGraph<NodeId>>, DynamicGraph<NodeId>>;

   public:
    VarImpl() = default;

    explicit VarImpl(const DynamicGraph<NodeId>& value) : Base(value) {}
};

template <nacre::util::StrongIdType NodeId>
struct VarAccessorCapability<nacre::cbls::DynamicGraph<NodeId>> {
    static constexpr bool kSettable = false;
    static constexpr bool kHasPrev = false;
    static constexpr bool kHasChanged = false;
    static constexpr bool kMutable = true;
};

}  // namespace cbls

}  // namespace nacre

#endif  // NACRE_CBLS_DYNAMIC_GRAPH_H
