#ifndef RADEN_CBLS_DETAIL_DEPENDENCY_DIAGNOSTICS_H
#define RADEN_CBLS_DETAIL_DEPENDENCY_DIAGNOSTICS_H

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "raden/cbls/model_definition.h"
#include "raden/cbls/model_state.h"
#include "raden/cbls/node.h"
#include "raden/cbls/tuning.h"
#include "raden/util/id_vector.h"

namespace raden::cbls::detail {

inline std::size_t DistinctSubscriberCount(const SubscriptionManager::ChildNodeList& edges) {
    std::vector<NodeId> node_ids;
    node_ids.reserve(edges.size());
    for (const NodeSlot& edge : edges) node_ids.push_back(edge.GetNodeId());
    std::sort(node_ids.begin(), node_ids.end());
    return static_cast<std::size_t>(std::unique(node_ids.begin(), node_ids.end()) - node_ids.begin());
}

inline raden::util::IdVector<VarId, bool> ChangeableVarsOf(const NodeDefManager& node_def_manager,
                                                               const VarDefManager& var_def_manager) {
    raden::util::IdVector<VarId, bool> changeable_vars(var_def_manager.GetVarCount(), false);
    std::vector<VarId> worklist;
    const auto mark_changeable = [&](const VarId var_id) {
        if (!changeable_vars[var_id]) {
            changeable_vars[var_id] = true;
            worklist.push_back(var_id);
        }
    };
    const auto& nodes = node_def_manager.GetNodes();
    const auto& selection_weights = node_def_manager.GetSelectionWeights();
    for (const NodeId node_id : nodes.GetKeys()) {
        if (nodes[node_id].GetNodeType() != NodeType::Move || !(selection_weights[node_id] > 0.0)) continue;
        for (const VarId var_id : nodes[node_id].GetOutputVarIds()) mark_changeable(var_id);
    }
    raden::util::IdVector<NodeId, bool> visited_nodes(nodes.size(), false);
    while (!worklist.empty()) {
        const VarId var_id = worklist.back();
        worklist.pop_back();
        for (const NodeId consumer_node_id : node_def_manager.GetVarConsumerNodeIds(var_id)) {
            if (visited_nodes[consumer_node_id] || nodes[consumer_node_id].GetNodeType() == NodeType::Move) continue;
            visited_nodes[consumer_node_id] = true;
            for (const VarId output_var_id : nodes[consumer_node_id].GetOutputVarIds()) {
                mark_changeable(output_var_id);
            }
        }
    }
    return changeable_vars;
}

inline void WarnIfDependencyConcentrated(const ModelDefinition& model_definition, const ModelState& model_state,
                                         spdlog::logger& logger) {
    const NodeDefManager& node_def_manager = model_definition.GetNodeDefManager();
    const VarDefManager& var_def_manager = model_definition.GetVarDefManager();

    const auto changeable_vars = ChangeableVarsOf(node_def_manager, var_def_manager);

    const SubscriptionManager& subscription_manager = model_state.GetSubscriptionManager();
    std::size_t concentrated_var_count = 0;
    std::size_t max_subscriber_count = 0;
    std::optional<VarId> max_subscribed_var_id;
    for (const VarId var_id : changeable_vars.GetKeys()) {
        if (!changeable_vars[var_id]) continue;
        const std::size_t subscriber_count = DistinctSubscriberCount(subscription_manager.GetChildNodes(var_id));
        if (subscriber_count <= kDependencyConcentrationThreshold) continue;
        ++concentrated_var_count;
        if (subscriber_count > max_subscriber_count) {
            max_subscriber_count = subscriber_count;
            max_subscribed_var_id = var_id;
        }
    }

    if (concentrated_var_count == 0) return;
    logger.warn(
        "警告: 依存が集中しています。初期解の時点で {} 個を超えるノードから購読される変数が {} 個あります "
        "(最大: {} が {} ノード)。該当する変数が 1 回変わるたび同数のノードが起動します。変数配列を"
        "丸ごと多数のノードへ入力していないか確認し、各ノードが必要とする要素だけを入力にしてください。",
        kDependencyConcentrationThreshold, concentrated_var_count, var_def_manager.GetName(*max_subscribed_var_id),
        max_subscriber_count);
}

}  // namespace raden::cbls::detail

#endif  // RADEN_CBLS_DETAIL_DEPENDENCY_DIAGNOSTICS_H
