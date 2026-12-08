#ifndef RADEN_CBLS_SUBSCRIPTION_MANAGER_H
#define RADEN_CBLS_SUBSCRIPTION_MANAGER_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#include "raden/cbls/input_slot.h"
#include "raden/cbls/node.h"
#include "raden/cbls/var_impl.h"
#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/id_vector.h"

namespace raden::testing {
class TestAccessor;
}  // namespace raden::testing

namespace raden::cbls {

namespace detail {

template <class Id>
class SlotEdge {
   public:
    SlotEdge(Id id, InputSlot slot) noexcept : id_(static_cast<std::uint32_t>(id.ToIndex())), slot_(slot) {}

    Id GetId() const noexcept { return Id::FromIndex(id_); }
    InputSlot GetSlot() const noexcept { return slot_; }

    bool operator==(const SlotEdge&) const noexcept = default;
    auto operator<=>(const SlotEdge&) const noexcept = default;

   private:
    std::uint32_t id_;
    InputSlot slot_;
};

template <class Edge>
struct LinkedEdge : Edge {
    LinkedEdge(const Edge edge, const std::uint32_t partner_pos) noexcept : Edge(edge), partner(partner_pos) {}

    std::uint32_t partner;
};

template <class T>
class alignas(64) CompactEdgeList {
    static_assert(std::is_trivially_copyable_v<T> && std::is_trivially_destructible_v<T>);
    static_assert(sizeof(T) <= 16);

    static constexpr std::uint32_t kInlineEdges = 3;

   public:
    CompactEdgeList() noexcept = default;
    CompactEdgeList(const CompactEdgeList&) = delete;
    CompactEdgeList& operator=(const CompactEdgeList&) = delete;
    CompactEdgeList(CompactEdgeList&& other) noexcept : size_(other.size_), capacity_(other.capacity_) {
        std::memcpy(&storage_, &other.storage_, sizeof(storage_));
        other.size_ = 0;
        other.capacity_ = kInlineEdges;
    }
    CompactEdgeList& operator=(CompactEdgeList&& other) noexcept {
        if (this != &other) {
            Release();
            std::memcpy(&storage_, &other.storage_, sizeof(storage_));
            size_ = other.size_;
            capacity_ = other.capacity_;
            other.size_ = 0;
            other.capacity_ = kInlineEdges;
        }
        return *this;
    }
    ~CompactEdgeList() { Release(); }

    std::uint32_t size() const noexcept { return size_; }
    T& operator[](const std::uint32_t pos) noexcept { return Data()[pos]; }
    const T& operator[](const std::uint32_t pos) const noexcept { return Data()[pos]; }
    std::span<const T> Span() const noexcept { return {Data(), size_}; }

    template <class... Args>
    void emplace_back(Args&&... args) {
        if (size_ == capacity_) Grow();
        ::new (static_cast<void*>(Data() + size_)) T(std::forward<Args>(args)...);
        ++size_;
    }

    void pop_back() noexcept { --size_; }

   private:
    bool IsInline() const noexcept { return capacity_ == kInlineEdges; }
    T* Data() noexcept { return IsInline() ? std::launder(reinterpret_cast<T*>(storage_.inline_edge)) : storage_.heap; }
    const T* Data() const noexcept {
        return IsInline() ? std::launder(reinterpret_cast<const T*>(storage_.inline_edge)) : storage_.heap;
    }

    void Grow() {
        const std::uint32_t capacity = capacity_ * 2;
        T* heap = std::allocator<T>{}.allocate(capacity);
        std::memcpy(static_cast<void*>(heap), Data(), sizeof(T) * size_);
        Release();
        storage_.heap = heap;
        capacity_ = capacity;
    }

    void Release() noexcept {
        if (!IsInline()) std::allocator<T>{}.deallocate(storage_.heap, capacity_);
    }

    union Storage {
        alignas(T) std::byte inline_edge[sizeof(T) * kInlineEdges];
        T* heap;
    } storage_;
    std::uint32_t size_ = 0;
    std::uint32_t capacity_ = kInlineEdges;
};

template <class Id, class Edge>
class AdjacencyLists {
   public:
    using List = CompactEdgeList<LinkedEdge<Edge>>;

    void Resize(const std::size_t size) { lists_.resize(size); }

    std::size_t size() const noexcept { return lists_.size(); }

    std::span<const LinkedEdge<Edge>> Edges(const Id id) const noexcept(!raden::kIsDebug) {
        return lists_[id].Span();
    }

    std::uint32_t Degree(const Id id) const noexcept(!raden::kIsDebug) { return lists_[id].size(); }

    std::uint32_t PartnerAt(const Id id, const std::uint32_t pos) const noexcept(!raden::kIsDebug) {
        return lists_[id][pos].partner;
    }

    void SetPartner(const Id id, const std::uint32_t pos, const std::uint32_t partner) noexcept(!raden::kIsDebug) {
        lists_[id][pos].partner = partner;
    }

    std::uint32_t Find(const Id id, const Edge edge) const noexcept(!raden::kIsDebug) {
        const std::span<const LinkedEdge<Edge>> list = lists_[id].Span();
        const auto it = std::find_if(list.rbegin(), list.rend(), [&](const LinkedEdge<Edge>& linked) {
            return static_cast<const Edge&>(linked) == edge;
        });
        if constexpr (raden::kIsDebug) {
            if (it == list.rend()) [[unlikely]] {
                throw raden::util::Exception("購読解除に失敗しました。対象が見つかりません。");
            }
        }
        return static_cast<std::uint32_t>(list.rend() - it - 1);
    }

    template <class Other>
    void RemoveAt(const Id id, const std::uint32_t pos, Other& other) noexcept(!raden::kIsDebug) {
        List& list = lists_[id];
        const std::uint32_t last = list.size() - 1;
        if (pos != last) {
            list[pos] = list[last];
            other.SetPartner(list[pos].GetId(), list[pos].partner, pos);
        }
        list.pop_back();
    }

    void PushBack(const Id id, const Edge edge, const std::uint32_t partner) { lists_[id].emplace_back(edge, partner); }

    void Replace(const Id id, const std::uint32_t pos, const Edge edge,
                 const std::uint32_t partner) noexcept(!raden::kIsDebug) {
        ::new (static_cast<void*>(&lists_[id][pos])) LinkedEdge<Edge>(edge, partner);
    }

   private:
    raden::util::IdVector<Id, List> lists_;
};

}  // namespace detail

/** @brief 変数側から見た購読辺 (購読ノードとその入力スロット)。 */
class NodeSlot : public detail::SlotEdge<NodeId> {
   public:
    using SlotEdge::SlotEdge;
    NodeId GetNodeId() const noexcept { return GetId(); }
};

/** @brief ノード側から見た購読辺 (購読変数とその入力スロット)。 */
class VarSlot : public detail::SlotEdge<VarId> {
   public:
    using SlotEdge::SlotEdge;
    VarId GetVarId() const noexcept { return GetId(); }
};

static_assert(sizeof(detail::LinkedEdge<NodeSlot>) == 16 && sizeof(detail::LinkedEdge<VarSlot>) == 16);
static_assert(sizeof(detail::CompactEdgeList<detail::LinkedEdge<NodeSlot>>) == 64 &&
              sizeof(detail::CompactEdgeList<detail::LinkedEdge<VarSlot>>) == 64);

/**
 * @brief 変数→ノードの購読関係を管理し、操作ログで `Commit` 以後の変更を `Rollback` できる。
 * @note 購読辺は (var_id, node_id, slot) の 3 つ組で、辺の集合は多重集合として扱う。`Subscribe` は 1 本追加、
 *       `Unsubscribe` は同じ 3 つ組を 1 本だけ除去、`UnsubscribeAll` は当該ノードの全本を除去、`Rebind` は
 *       1 本の変数だけを付け替え、`Rollback` はこれらを逆順に戻す。
 * @invariant 変数 v の辺 `(n, s)` とノード n の辺 `(v, s)` は 1 対 1 に対応する。
 */
class SubscriptionManager {
   private:
    enum class OpType : std::uint32_t { Subscribe, Unsubscribe, Rebind };

    struct Operation {
        Operation(const OpType op_type, const VarId var, const NodeId node, const InputSlot edge_slot,
                  const std::uint32_t from = 0) noexcept
            : type(op_type), rebound_from(from), var_id(var), node_id(node), slot(edge_slot) {}

        OpType type;
        std::uint32_t rebound_from;
        VarId var_id;
        NodeId node_id;
        InputSlot slot;
    };
    static_assert(sizeof(Operation) == 32);

   public:
    using ChildNodeList = std::span<const detail::LinkedEdge<NodeSlot>>;
    using SubscribedVarList = std::span<const detail::LinkedEdge<VarSlot>>;

    SubscriptionManager() = default;

    /** @brief `Resize(var_size, node_size)` の後と同じ状態で構築する。 */
    explicit SubscriptionManager(std::size_t var_size, std::size_t node_size) { Resize(var_size, node_size); }

    ~SubscriptionManager() = default;

    SubscriptionManager(const SubscriptionManager&) = delete;
    SubscriptionManager& operator=(const SubscriptionManager&) = delete;
    SubscriptionManager(SubscriptionManager&&) = delete;
    SubscriptionManager& operator=(SubscriptionManager&&) = delete;

    /**
     * @brief 内部バッファをリサイズし、操作ログをクリアする。
     * @post 以後 `[0, var_size)` の変数 ID と `[0, node_size)` のノード ID にアクセス可能となる。
     * @post 操作ログがクリアされ、未確定トランザクションは破棄される (Rollback 不能になる)。
     * @throws raden::util::Exception var_size か node_size が現在の値より小さい場合 (Debug/Release とも検査)。
     * @complexity O(var_size + node_size)
     */
    void Resize(std::size_t var_size, std::size_t node_size) {
        if (!(child_nodes_.size() <= var_size && subscribed_vars_.size() <= node_size)) [[unlikely]] {
            throw raden::util::Exception("SubscriptionManager::Resize では縮小できません。");
        }
        child_nodes_.Resize(var_size);
        subscribed_vars_.Resize(node_size);
        if constexpr (raden::kIsDebug) {
            debug_static_inputs_.resize(node_size);
        }
        operations_.clear();
    }

    /**
     * @brief 購読を自分で張るノードの静的入力を宣言する (購読は張らない)。
     * @note 宣言した変数の集合は、Debug ビルドで `Subscribe` の subset 契約の検査に使う。
     * @param input_var_ids 重複可。
     * @pre node_id と input_var_ids の全 ID が `Resize` 済みの範囲内であること。
     * @complexity O(|input_var_ids| log|input_var_ids|) (Debug のみ。Release は何もしない)
     */
    void DeclareStaticInputs(NodeId node_id, const std::vector<VarId>& input_var_ids) {
        if constexpr (raden::kIsDebug) {
            debug_static_inputs_[node_id] = SortedUnique(input_var_ids);
        }
    }

    /**
     * @brief ノードの静的入力を宣言し、各変数への初期購読 (スロット無し。起動だけを運ぶ) を登録する (操作ログなし)。
     * @param input_var_ids 重複可。変数ごとに 1 本だけ張る。
     * @pre node_id と input_var_ids の全 ID が `Resize` 済みの範囲内であること。
     * @post 宣言した変数の集合は `DeclareStaticInputs` と同じく subset 契約の検査に使う。
     * @post 操作ログに残らず、`Rollback` で取り消されない。
     * @complexity O(|input_var_ids| log|input_var_ids|) (一意化のソートが支配的)
     */
    void InitializeSubscriptions(NodeId node_id, const std::vector<VarId>& input_var_ids) {
        std::vector<VarId> var_ids = SortedUnique(input_var_ids);
        for (const VarId var_id : var_ids) {
            Append(var_id, node_id, kNoInputSlot);
        }
        if constexpr (raden::kIsDebug) {
            debug_static_inputs_[node_id] = std::move(var_ids);
        }
    }

    /**
     * @brief 購読を追加する。
     * @pre 両 ID が `Resize` 済みの範囲内であること。
     * @pre var_id は node_id の静的入力 (`DeclareStaticInputs` / `InitializeSubscriptions` で宣言した変数の集合) の
     *      要素であること (subset 契約)。破ると通知が黙って失われる。
     * @post 操作ログに Subscribe が 1 件追記され、`Rollback` で取り消し可能になる。
     * @throws raden::util::Exception Debug ビルドで var_id が node_id の静的入力の subset 外の場合。
     *         Release では検査しない。
     * @complexity O(1) 償却 (両隣接リストの末尾への追加)。Debug は静的入力集合の二分探索を伴う。
     */
    void Subscribe(VarId var_id, NodeId node_id, InputSlot slot = kNoInputSlot) {
        CheckStaticInput(var_id, node_id);
        Append(var_id, node_id, slot);
        operations_.emplace_back(OpType::Subscribe, var_id, node_id, slot);
    }

    /**
     * @brief 購読する変数を付け替える (同じノード・同じスロットのまま、old_var_id の辺を new_var_id の辺にする)。
     * @param new_var_id old_var_id と同じでもよい。
     * @pre (old_var_id, node_id, slot) の購読が現に存在すること。
     * @pre new_var_id は node_id の静的入力の要素であること (`Subscribe` の subset 契約と同じ)。
     * @post 辺の多重集合は `Unsubscribe(old_var_id, node_id, slot)` の後に `Subscribe(new_var_id, node_id, slot)` を
     *       呼んだときと同じになる。操作ログに 1 件追記され、`Rollback` で取り消し可能になる。
     * @throws raden::util::Exception Debug ビルドで付け替え元の辺が見つからない場合、または new_var_id が静的入力の
     *         subset 外の場合。Release では検査しない。
     * @complexity O(min(deg(old_var_id), deg(node_id))) (辺を短い方のリストで探す。付け替えは O(1) 償却)。
     */
    void Rebind(VarId old_var_id, VarId new_var_id, NodeId node_id, InputSlot slot) {
        CheckStaticInput(new_var_id, node_id);
        Retarget(old_var_id, new_var_id, node_id, slot);
        operations_.emplace_back(OpType::Rebind, new_var_id, node_id, slot,
                                 static_cast<std::uint32_t>(old_var_id.ToIndex()));
    }

    /**
     * @brief 購読を解除する。
     * @pre (var_id, node_id, slot) の購読が現に存在すること。
     * @post 重複購読があれば 1 本だけ除去される。操作ログに Unsubscribe が 1 件追記され、`Rollback` で取り消し
     *       可能になる。
     * @throws raden::util::Exception Debug ビルドで対象購読が見つからない場合。
     * @complexity O(min(deg(var_id), deg(node_id))) (辺を短い方のリストで探す)。
     */
    void Unsubscribe(VarId var_id, NodeId node_id, InputSlot slot = kNoInputSlot) {
        Remove(var_id, node_id, slot);
        operations_.emplace_back(OpType::Unsubscribe, var_id, node_id, slot);
    }

    /**
     * @brief 指定ノードの全購読を解除する。
     * @pre node_id が `Resize` 済みの範囲内であること。
     * @post ノードの購読辺が空になり、解除した購読数だけ操作ログに Unsubscribe が追記される。
     * @throws raden::util::Exception Debug ビルドで node_id が範囲外の場合。
     * @complexity O(deg(node_id))
     */
    void UnsubscribeAll(NodeId node_id) {
        while (subscribed_vars_.Degree(node_id) > 0) {
            const std::uint32_t node_pos = subscribed_vars_.Degree(node_id) - 1;
            const VarSlot edge = subscribed_vars_.Edges(node_id)[node_pos];
            const std::uint32_t var_pos = subscribed_vars_.PartnerAt(node_id, node_pos);
            operations_.emplace_back(OpType::Unsubscribe, edge.GetVarId(), node_id, edge.GetSlot());
            Unlink(edge.GetVarId(), node_id, var_pos, node_pos);
        }
    }

    /**
     * @brief 指定変数を購読している辺 (ノードとスロット) 群を返す。
     * @return 次にこの変数の購読を変えるか `Resize` を呼ぶまで有効。要素順は保証されない。
     * @throws raden::util::Exception Debug ビルドで var_id が未定義または範囲外の場合。
     * @complexity O(1)
     */
    ChildNodeList GetChildNodes(VarId var_id) const noexcept(!raden::kIsDebug) {
        return child_nodes_.Edges(var_id);
    }

    /**
     * @brief 指定ノードが購読している辺 (変数とスロット) 群を返す。
     * @return 次にこのノードの購読を変えるか `Resize` を呼ぶまで有効。要素順は保証されない。
     * @throws raden::util::Exception Debug ビルドで node_id が未定義または範囲外の場合。
     * @complexity O(1)
     */
    SubscribedVarList GetSubscribedVars(NodeId node_id) const noexcept(!raden::kIsDebug) {
        return subscribed_vars_.Edges(node_id);
    }

    /**
     * @brief 操作ログをクリアし、現在の状態を確定する。
     * @post 以後の `Rollback` は本呼び出し時点を超えて遡れない (以前の操作は取り消し不能になる)。
     * @complexity O(|operations_|)
     */
    void Commit() { operations_.clear(); }

    /**
     * @brief 操作ログを逆順に適用し、状態を復元する。
     * @post 直近の `Commit` / `Resize` 時点の購読状態 (辺の多重集合) に戻り、操作ログが空になる。リストの並びは
     *       戻さない。
     * @throws raden::util::Exception Debug ビルドで整合性違反を検出した場合。
     * @complexity `RollbackTo(0)` に同じ。
     */
    void Rollback() { RollbackTo(0); }

    /** @brief 操作ログの現在長を返す (`RollbackTo` の checkpoint 用)。 */
    std::size_t GetOperationCount() const noexcept { return operations_.size(); }

    /**
     * @brief 操作ログを指定長まで逆順に取り消し、checkpoint 時点の購読状態へ復元する。
     * @param operation_count checkpoint 開設時点に `GetOperationCount()` が返した値。
     * @post 操作ログの長さが operation_count になり、それ以後の購読変更が取り消される (辺の多重集合が
     *       checkpoint 時点に戻る)。リストの並びは戻さない。
     * @throws raden::util::Exception Debug ビルドで operation_count が現在のログ長を超える場合、
     *         または整合性違反を検出した場合。
     * @complexity O(Σ min(deg(var), deg(node)))。Σ は取り消す Subscribe と Rebind にわたる (辺を短い方のリストで
     *             探す。Unsubscribe の取り消しは末尾への追加で O(1) 償却)。
     */
    void RollbackTo(std::size_t operation_count) {
        if constexpr (raden::kIsDebug) {
            if (!(operation_count <= operations_.size())) [[unlikely]] {
                throw raden::util::Exception("checkpoint の操作ログ長が現在の操作ログ長を超えています。");
            }
        }
        while (operations_.size() > operation_count) {
            const Operation op = operations_.back();
            operations_.pop_back();

            switch (op.type) {
                case OpType::Subscribe:
                    Remove(op.var_id, op.node_id, op.slot);
                    break;
                case OpType::Unsubscribe:
                    Append(op.var_id, op.node_id, op.slot);
                    break;
                case OpType::Rebind:
                    Retarget(op.var_id, VarId::FromIndex(op.rebound_from), op.node_id, op.slot);
                    break;
            }
        }
    }

   private:
    friend class ::raden::testing::TestAccessor;

    static std::vector<VarId> SortedUnique(std::vector<VarId> var_ids) {
        std::sort(var_ids.begin(), var_ids.end());
        var_ids.erase(std::unique(var_ids.begin(), var_ids.end()), var_ids.end());
        return var_ids;
    }

    void CheckStaticInput(const VarId var_id, const NodeId node_id) const noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            const std::vector<VarId>& static_inputs = debug_static_inputs_[node_id];
            if (!std::binary_search(static_inputs.begin(), static_inputs.end(), var_id)) [[unlikely]] {
                throw raden::util::Exception(
                    "動的 Subscribe 先が自ノードの静的入力の subset ではありません。静的入力に無い変数を購読すると"
                    "通知が silent に失われます。");
            }
        }
    }

    void Append(const VarId var_id, const NodeId node_id, const InputSlot slot) {
        const std::uint32_t var_pos = child_nodes_.Degree(var_id);
        const std::uint32_t node_pos = subscribed_vars_.Degree(node_id);
        child_nodes_.PushBack(var_id, NodeSlot{node_id, slot}, node_pos);
        subscribed_vars_.PushBack(node_id, VarSlot{var_id, slot}, var_pos);
    }

    void Unlink(const VarId var_id, const NodeId node_id, const std::uint32_t var_pos,
                const std::uint32_t node_pos) noexcept(!raden::kIsDebug) {
        child_nodes_.RemoveAt(var_id, var_pos, subscribed_vars_);
        subscribed_vars_.RemoveAt(node_id, node_pos, child_nodes_);
    }

    void Remove(const VarId var_id, const NodeId node_id, const InputSlot slot) noexcept(!raden::kIsDebug) {
        if (child_nodes_.Degree(var_id) <= subscribed_vars_.Degree(node_id)) {
            const std::uint32_t var_pos = child_nodes_.Find(var_id, NodeSlot{node_id, slot});
            Unlink(var_id, node_id, var_pos, child_nodes_.PartnerAt(var_id, var_pos));
        } else {
            const std::uint32_t node_pos = subscribed_vars_.Find(node_id, VarSlot{var_id, slot});
            Unlink(var_id, node_id, subscribed_vars_.PartnerAt(node_id, node_pos), node_pos);
        }
    }

    void Retarget(const VarId from, const VarId to, const NodeId node_id, const InputSlot slot) {
        std::uint32_t var_pos;
        std::uint32_t node_pos;
        if (child_nodes_.Degree(from) <= subscribed_vars_.Degree(node_id)) {
            var_pos = child_nodes_.Find(from, NodeSlot{node_id, slot});
            node_pos = child_nodes_.PartnerAt(from, var_pos);
        } else {
            node_pos = subscribed_vars_.Find(node_id, VarSlot{from, slot});
            var_pos = subscribed_vars_.PartnerAt(node_id, node_pos);
        }
        child_nodes_.RemoveAt(from, var_pos, subscribed_vars_);
        const std::uint32_t to_pos = child_nodes_.Degree(to);
        child_nodes_.PushBack(to, NodeSlot{node_id, slot}, node_pos);
        subscribed_vars_.Replace(node_id, node_pos, VarSlot{to, slot}, to_pos);
    }

    detail::AdjacencyLists<VarId, NodeSlot> child_nodes_;
    detail::AdjacencyLists<NodeId, VarSlot> subscribed_vars_;
    std::vector<Operation> operations_;
    raden::util::IdVector<NodeId, std::vector<VarId>> debug_static_inputs_;
};

namespace detail {

class Subscriber {
   public:
    explicit Subscriber(SubscriptionManager& manager, NodeId node_id) : manager_(manager), node_id_(node_id) {}

    void Subscribe(VarId var_id, InputSlot slot = kNoInputSlot) { manager_.Subscribe(var_id, node_id_, slot); }

    void Unsubscribe(VarId var_id, InputSlot slot = kNoInputSlot) { manager_.Unsubscribe(var_id, node_id_, slot); }

    void Rebind(VarId old_var_id, VarId new_var_id, InputSlot slot) {
        manager_.Rebind(old_var_id, new_var_id, node_id_, slot);
    }

    void UnsubscribeAll() { manager_.UnsubscribeAll(node_id_); }

   private:
    SubscriptionManager& manager_;
    NodeId node_id_;
};

}  // namespace detail

}  // namespace raden::cbls

#endif  // RADEN_CBLS_SUBSCRIPTION_MANAGER_H
