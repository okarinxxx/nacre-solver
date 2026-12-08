#ifndef RADEN_CBLS_NODE_HANDLE_H
#define RADEN_CBLS_NODE_HANDLE_H

#include "raden/cbls/definition.h"
#include "raden/cbls/node.h"

namespace raden::cbls {

class NodeDefManager;

/**
 * @brief 型付きノードへの不透明なハンドル。
 * @invariant 有効なハンドルは NodeDefManager だけが発行する。デフォルト構築されたハンドルは未定義状態
 *            (NodeId::Undefined() / ModelId::Undefined()) となる。
 * @note 別モデルで発行したハンドルや、デフォルト構築のままのハンドルを Model の公開 API へ渡すと、入口で送出する。
 */
template <NodeType K>
class NodeHandle {
   public:
    static constexpr NodeType kNodeType = K;

    NodeHandle() = default;

    const NodeId& GetNodeId() const noexcept { return node_id_; }

    const ModelId& GetModelId() const noexcept { return model_id_; }

   private:
    NodeHandle(const NodeId& node_id, const ModelId& model_id) : node_id_(node_id), model_id_(model_id) {}

    friend class NodeDefManager;

    NodeId node_id_ = NodeId::Undefined();
    ModelId model_id_ = ModelId::Undefined();
};

}  // namespace raden::cbls

#endif  // RADEN_CBLS_NODE_HANDLE_H
