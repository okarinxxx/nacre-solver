#ifndef NACRE_CBLS_OPERATION_MANAGER_H
#define NACRE_CBLS_OPERATION_MANAGER_H

#include <algorithm>
#include <boost/unordered/unordered_flat_map.hpp>
#include <cstddef>
#include <span>
#include <utility>
#include <vector>

#include "nacre/cbls/definition.h"
#include "nacre/cbls/detail/recorded_operation_bytes.h"
#include "nacre/cbls/node.h"
#include "nacre/cbls/var_impl.h"
#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/hash.h"

namespace nacre::cbls {

/**
 * @brief 近傍操作を変数 ID と組にして記録し、複製・入れ替え・ハッシュ計算を行うストレージ。
 * @invariant モデル ID は構築時に確定し、以後不変。
 * @invariant 派生操作を保持するときは、ルートノード ID が設定済みである。
 * @invariant 破棄・クリア・写し・入れ替えを経ても、残っている操作の `GetRecord` は記録したときのバイト列を返す。
 */
class OperationManager {
   public:
    struct RecordedOperation {
        VarId var_id;
        std::size_t offset;
        std::size_t size;
        /** @brief 操作のハッシュ値 (変数 ID を含まない)。ルート操作だけが持ち、派生操作は 0 */
        std::size_t hash;
        /** @brief 操作を取り消す逆遷移のハッシュ値 (変数 ID を含まない)。ルート操作だけが持ち、派生操作は 0 */
        std::size_t inverse_hash;
    };
    using OperationList = std::vector<RecordedOperation>;

    OperationManager() = delete;

    explicit OperationManager(const ModelId model_id) : model_id_(model_id) {}

    ~OperationManager() = default;

    OperationManager(const OperationManager&) = delete;
    OperationManager& operator=(const OperationManager&) = delete;
    OperationManager(OperationManager&&) = delete;
    OperationManager& operator=(OperationManager&&) = delete;

    ModelId GetModelId() const noexcept { return model_id_; }

    /**
     * @brief ルートノード ID を設定する。
     * @pre ルートノード ID が未設定であること。Release では未検査。
     * @throws nacre::util::Exception (Debug 限定) 既に設定済みの場合。
     */
    void SetRootNodeId(NodeId node_id) noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            if (!root_node_id_.IsUndefined()) [[unlikely]] {
                throw nacre::util::Exception("ルート操作のノードIDが既に登録されています。");
            }
        }
        root_node_id_ = node_id;
    }

    NodeId GetRootNodeId() const noexcept { return root_node_id_; }

    /**
     * @brief 操作を記録しなかった試行の履歴であると印を付ける。印の付いた本器はルートノード ID だけを持ち、操作計画と
     *        して再現できない。
     * @post Debug では `AreOperationsRecorded()` が false を返す。クリアで外れ、写しと入れ替えで中身とともに移る。
     *       Release では何もしない (記帳は Debug 限定)。
     */
    void MarkOperationsUnrecorded() noexcept {
        if constexpr (nacre::kIsDebug) operations_recorded_ = false;
    }

    /**
     * @brief 操作を記録した試行の履歴か返す。
     * @return `MarkOperationsUnrecorded()` の後、クリアまで false。Release では常に true (記帳は Debug 限定)。
     */
    bool AreOperationsRecorded() const noexcept { return operations_recorded_; }

    /**
     * @brief ルート操作を記録する。
     * @tparam AppendRecord `bool(detail::RecordedOperationBytes& out, detail::OperationHashes* hashes_out)`
     *         で呼べる型。操作を out の末尾へ 1 バイト以上追記して true を返すか、
     *         記録する操作が無ければ何も追記せずに false を返す。
     *         true のとき *hashes_out に操作の順方向と逆遷移のハッシュ値を入れる。
     * @return 記録したら true。append_record が false を返したら何も記録せず false。
     * @throws nacre::util::Exception (Debug 限定) append_record が true を返して 0 バイトしか追記しなかった場合、
     *         または false を返して追記した場合。
     * @complexity O(操作のバイト数) (償却)。
     * @note バイト列と記録のリストの容量が足りるあいだはアロケーションを伴わない。
     */
    template <class AppendRecord>
    bool AddRootOperation(VarId var_id, AppendRecord&& append_record) {
        const std::size_t offset = bytes_.size();
        detail::OperationHashes hashes;
        const bool appended = append_record(bytes_, &hashes);
        CheckAppendedSize(appended, offset);
        if (!appended) return false;
        root_operations_.emplace_back(var_id, offset, bytes_.size() - offset, hashes.forward, hashes.inverse);
        return true;
    }

    /**
     * @brief 派生操作を記録する。
     * @tparam AppendRecord AddRootOperation と同じ約束の追記関数の型。
     *         hashes_out には nullptr を渡す。
     * @return 記録したら true。append_record が false を返したら何も記録せず false。
     * @pre ルートノード ID が設定済みであること。Release では未検査。
     * @post true の場合、node_id に対応する派生操作リストへ末尾追加され、TryGetDerivedOperations(node_id) は
     *       非 nullptr を返す。
     * @throws nacre::util::Exception (Debug 限定) ルートノード ID が未設定の場合。
     *         append_record が AddRootOperation と同じ約束を破った場合。
     * @complexity O(操作のバイト数) (償却)。
     */
    template <class AppendRecord>
    bool AddDerivedOperation(NodeId node_id, VarId var_id, AppendRecord&& append_record) {
        if constexpr (nacre::kIsDebug) {
            if (root_node_id_.IsUndefined()) [[unlikely]] {
                throw nacre::util::Exception("ルートノードが未登録のため、派生操作を登録できません。");
            }
        }
        const std::size_t offset = bytes_.size();
        const bool appended = append_record(bytes_, static_cast<detail::OperationHashes*>(nullptr));
        CheckAppendedSize(appended, offset);
        if (!appended) return false;
        auto& ops = derived_operations_[node_id];
        if (ops.empty()) touched_nodes_.push_back(node_id);
        ops.emplace_back(var_id, offset, bytes_.size() - offset, std::size_t{0}, std::size_t{0});
        return true;
    }

    /**
     * @brief 記録した操作のバイト列を返す。
     * @param operation 本器が保持する操作 (`GetRootOperations()` か `TryGetDerivedOperations()` の要素)。
     * @return 操作 1 件分のバイト列。本器への記録・破棄・クリア・写し・入れ替えで失効する。
     * @throws nacre::util::Exception (Debug 限定) 範囲がバイト列に収まらない場合。
     */
    std::span<const std::byte> GetRecord(const RecordedOperation& operation) const noexcept(!nacre::kIsDebug) {
        return bytes_.Slice(operation.offset, operation.size);
    }

    /**
     * @brief 指定ノードの派生操作を末尾から 1 件破棄する。
     * @post 当該ノードの派生操作が 1 件減る。空になったノードは `TryGetDerivedOperations()` が
     *       nullptr を返す。
     * @throws nacre::util::Exception (Debug 限定) 当該ノードに派生操作が無い場合。
     * @complexity O(1)。
     */
    void PopDerivedOperation(NodeId node_id) {
        const auto it = derived_operations_.find(node_id);
        if constexpr (nacre::kIsDebug) {
            if (it == derived_operations_.end() || it->second.empty()) [[unlikely]] {
                throw nacre::util::Exception("破棄対象の派生操作が登録されていません。 ノード ID=" +
                                                 std::to_string(node_id.ToIndex()));
            }
        }
        const RecordedOperation& last = it->second.back();
        if (last.offset + last.size == bytes_.size()) bytes_.Truncate(last.offset);
        it->second.pop_back();
    }

    const OperationList& GetRootOperations() const noexcept { return root_operations_; }

    /** @brief 当該ノードの派生操作の列を返す。無ければ nullptr。 */
    const OperationList* TryGetDerivedOperations(NodeId node_id) const {
        const auto it = derived_operations_.find(node_id);
        if (it == derived_operations_.end() || it->second.empty()) return nullptr;
        return &it->second;
    }

    /** @brief ルートノード ID が設定済みか返す。ルート操作の記録の有無には依らない。 */
    bool HasRootOperation() const noexcept { return !root_node_id_.IsUndefined(); }

    /**
     * @brief ルートノード ID が未設定で、ルート操作も派生操作も無ければ true を返す。
     * @complexity O(前回のクリアの後に派生操作を登録したノードの数)。
     */
    bool IsEmpty() const noexcept {
        return root_node_id_.IsUndefined() && root_operations_.empty() &&
               std::ranges::all_of(touched_nodes_, [this](NodeId node_id) {
                   return derived_operations_.find(node_id)->second.empty();
               });
    }

    /**
     * @brief ルート操作の (変数 ID, 操作) の組のハッシュを合成した値を返す。
     * @note ハッシュはルート操作の並びに依存しない。同じ組が複数あっても打ち消し合わない。
     * @complexity O(N)。N は root_operations_ の要素数。
     */
    std::size_t GetOperationsHash() const { return SumRootHashes(&RecordedOperation::hash); }

    /**
     * @brief ルート操作の (変数 ID, 逆遷移) の組のハッシュを、`GetOperationsHash` と同じ形で合成した値を返す。
     * @return 各ルート操作を取り消す操作を同じ変数で記録した操作情報の `GetOperationsHash` に等しい値。
     * @note ハッシュはルート操作の並びに依存しない。
     * @complexity O(N)。N は root_operations_ の要素数。
     */
    std::size_t GetInverseOperationsHash() const { return SumRootHashes(&RecordedOperation::inverse_hash); }

    /**
     * @brief 操作情報をクリアする。
     * @post `IsEmpty()` が true。
     * @complexity O(ルート操作の数 + 前回のクリアの後に派生操作を登録したノードの数)。一度でも派生操作を登録した
     *   ノードの総数には依らない。
     * @note 確保済みのバッファは解放せずに再利用する。
     */
    void ClearOperations() {
        root_node_id_ = NodeId::Undefined();
        if constexpr (nacre::kIsDebug) operations_recorded_ = true;
        root_operations_.clear();
        for (const NodeId node_id : touched_nodes_) derived_operations_.find(node_id)->second.clear();
        touched_nodes_.clear();
        bytes_.clear();
    }

    /**
     * @brief 操作情報を他の OperationManager からディープコピーする。
     * @pre model_id_ が src と一致すること。Release では未検査。
     * @post 自身の既存の操作情報は破棄され、src と同じルートノード ID・ルート操作・派生操作・記録の有無の印を保持する。
     * @throws nacre::util::Exception (Debug 限定) モデル ID が異なる場合。
     * @complexity O(M + B + T) に自身の `ClearOperations` の費用を足したもの。M は src の全操作エントリ数
     *   (ルート + 派生)、B は src の操作のバイト数、T は src で前回のクリアの後に派生操作を登録したノードの数
     *   (派生操作を破棄し切ったノードも数える)。
     * @note 自身の容量が足りるあいだはアロケーションを伴わない。
     */
    void CopyOperations(const OperationManager& src) {
        if constexpr (nacre::kIsDebug) {
            if (model_id_ != src.model_id_) [[unlikely]] {
                throw nacre::util::Exception("モデルIDが異なるため、操作情報をコピーできません。");
            }
        }

        ClearOperations();

        bytes_ = src.bytes_;
        root_node_id_ = src.root_node_id_;
        if constexpr (nacre::kIsDebug) operations_recorded_ = src.operations_recorded_;
        root_operations_ = src.root_operations_;

        for (const NodeId node_id : src.touched_nodes_) {
            const OperationList& ops = src.derived_operations_.find(node_id)->second;
            auto& dst_ops = derived_operations_[node_id];
            if (ops.empty() || !dst_ops.empty()) continue;
            touched_nodes_.push_back(node_id);
            dst_ops = ops;
        }
    }

    /**
     * @brief 操作情報を他の OperationManager と、操作を複製せずに入れ替える。
     * @param other 入れ替える相手。自身でもよい (そのときは何もしない)。
     * @pre model_id_ が other と一致すること。Release では未検査。
     * @post 自身は呼び出し前の other のルートノード ID・ルート操作・派生操作・記録の有無の印を、other は呼び出し前の
     *       自身のものを保持する。どちらのモデル ID も変わらない。
     * @throws nacre::util::Exception (Debug 限定) モデル ID が異なる場合。
     *         送出したときは、どちらの中身も変わらない。
     * @complexity O(1)。操作の件数に依らない。
     * @note アロケーションを伴わない。
     */
    void Swap(OperationManager& other) noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            if (model_id_ != other.model_id_) [[unlikely]] {
                throw nacre::util::Exception("モデルIDが異なるため、操作情報を入れ替えられません。");
            }
        }
        std::swap(root_node_id_, other.root_node_id_);
        if constexpr (nacre::kIsDebug) std::swap(operations_recorded_, other.operations_recorded_);
        root_operations_.swap(other.root_operations_);
        derived_operations_.swap(other.derived_operations_);
        touched_nodes_.swap(other.touched_nodes_);
        bytes_.swap(other.bytes_);
    }

   private:
    std::size_t SumRootHashes(std::size_t RecordedOperation::* hash_of) const {
        std::uint64_t h = 0;
        for (const RecordedOperation& op : root_operations_) {
            h += nacre::util::HashUInt64(nacre::util::HashableValue(op.var_id),
                                             static_cast<std::uint64_t>(op.*hash_of));
        }
        return static_cast<std::size_t>(h);
    }

    void CheckAppendedSize([[maybe_unused]] bool appended, [[maybe_unused]] std::size_t offset) const
        noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            if (appended == (bytes_.size() == offset)) [[unlikely]] {
                throw nacre::util::Exception(appended
                                                     ? "操作を記録したと返したのにバイト列へ何も追記していません。"
                                                     : "操作を記録しなかったと返したのにバイト列へ追記しています。");
            }
        }
    }

    ModelId model_id_;
    NodeId root_node_id_ = NodeId::Undefined();
    bool operations_recorded_ = true;
    OperationList root_operations_;
    boost::unordered_flat_map<NodeId, OperationList> derived_operations_;
    std::vector<NodeId> touched_nodes_;
    detail::RecordedOperationBytes bytes_;
};

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_OPERATION_MANAGER_H
