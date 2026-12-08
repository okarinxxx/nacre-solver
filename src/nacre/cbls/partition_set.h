#ifndef NACRE_CBLS_PARTITION_SET_H
#define NACRE_CBLS_PARTITION_SET_H

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <ostream>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "nacre/cbls/detail/bitmap_set_storage.h"
#include "nacre/cbls/detail/history_var_impl.h"
#include "nacre/cbls/detail/partition_array.h"
#include "nacre/cbls/detail/set_history_storage.h"
#include "nacre/cbls/detail/set_storage.h"
#include "nacre/cbls/model_definition.h"
#include "nacre/cbls/set_op.h"
#include "nacre/cbls/var.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/cbls/var_array.h"
#include "nacre/cbls/var_array_fwd.h"
#include "nacre/cbls/var_impl.h"
#include "nacre/cbls/var_ref.h"
#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/func.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/traits.h"

namespace nacre {
namespace testing {
class TestAccessor;
}
namespace cbls {

template <nacre::util::StrongIdType T, class Storage = detail::SetStorage<T>>
class PartitionSet;

/**
 * @brief 記憶域をビット集合にした PartitionSet。
 * @complexity 1 要素の転送と所属の判定がブロックの大きさに依らない費用になり、順位の要素は O(log K)、走査は
 *             O(n + K / 4096) になる (K は要素のキー空間の大きさ)。想定規模はブロックの要素数 n = 10³〜10⁵ (典型 10⁴)。
 * @note メモリはブロック 1 つあたり約 0.19 バイト / キーで、ブロック数 × K に比例する。書き込みの多い大きなブロックに
 *       使い、ブロックが多く小さい形には使わない。作成は AddPartitionSetVarArray<BitmapPartitionSet>。
 */
template <class T>
using BitmapPartitionSet = PartitionSet<T, detail::BitmapSetStorage<T>>;

namespace detail {

template <class T>
using DefaultPartitionSet = PartitionSet<T>;

}  // namespace detail

template <nacre::util::StrongIdType T, class S>
void TransferElement(VarAccessor& var_accessor, const VarWriteRef<PartitionSet<T, S>>& from_ref,
                     const VarWriteRef<PartitionSet<T, S>>& to_ref, T elem);

template <nacre::util::StrongIdType T, class S>
void SwapElements(VarAccessor& var_accessor, const VarWriteRef<PartitionSet<T, S>>& ref_a, T elem_a,
                  const VarWriteRef<PartitionSet<T, S>>& ref_b, T elem_b);

template <nacre::util::StrongIdType T, class S>
void TransferElements(VarAccessor& var_accessor, const VarWriteRef<PartitionSet<T, S>>& from_ref,
                      const VarWriteRef<PartitionSet<T, S>>& to_ref, std::span<const T> elems);

template <template <class> class P, nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class ModelT>
    requires std::same_as<ModelT, Model>
VarArray<Key, P<T>> AddPartitionSetVarArray(ModelT& model,
                                            const nacre::util::IdVector<Key, std::vector<T>>& initial_blocks,
                                            std::string_view name = {});

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class ModelT>
    requires std::same_as<ModelT, Model>
VarArray<Key, PartitionSet<T>> AddPartitionSetVarArray(
    ModelT& model, const nacre::util::IdVector<Key, std::vector<T>>& initial_blocks, std::string_view name = {});

/**
 * @brief 分割ブロック専用の集合コンテナ。
 * @invariant 要素はソート済みかつ重複なし。
 * @invariant 同じ配列の PartitionSet 群は、生成時にモデルへ宣言されていた T のキー空間の分割を成す。
 */
template <nacre::util::StrongIdType T, class Storage>
class PartitionSet : private detail::SetHistoryStorage<T, Storage> {
    using Base = detail::SetHistoryStorage<T, Storage>;

   public:
    using value_type = T;

    /** @brief どの配列にも属さない detached 値を作る。 */
    PartitionSet() = default;

    /**
     * @brief コピー構築。
     * @note コピーは独立した値であり、巻き戻し義務 (Rollback 対象であること) は引き継がない。
     *       配列 ID は引き継ぐ。
     */
    PartitionSet(const PartitionSet& other) = default;

    /**
     * @brief ムーブ構築。
     * @throws nacre::util::Exception other が巻き戻し義務を負っている場合。
     */
    PartitionSet(PartitionSet&& other) = default;

    /**
     * @brief コピー代入。
     * @throws nacre::util::Exception 巻き戻し義務を負っている (トランザクション中の変数値である) 場合。
     *         Release でも検査する。
     * @note 全構築で値全体を作り直すときは VarAccessor::RebuildValue を使う。
     */
    PartitionSet& operator=(const PartitionSet& other) = default;

    ~PartitionSet() = default;

    using Base::back;
    using Base::begin;
    using Base::cbegin;
    using Base::cend;
    using Base::contains;
    using Base::empty;
    using Base::end;
    using Base::front;
    using Base::GetOperations;
    using Base::IteratorAt;
    using Base::Rank;
    using Base::rbegin;
    using Base::rend;
    using Base::size;
    using Base::operator[];

    /**
     * @brief 所属する配列の ID を返す。
     * @return detached 値 (デフォルト構築) は nullopt。
     */
    const std::optional<std::uint64_t>& GetArrayId() const noexcept { return array_id_; }

    friend std::ostream& operator<<(std::ostream& os, const PartitionSet& obj) {
        os << "{";
        bool first = true;
        for (const auto& i : obj) {
            if (!first) os << ", ";
            os << i;
            first = false;
        }
        os << "}";
        return os;
    }

    /**
     * @brief 等値比較演算子。
     * @return 要素と配列 ID がともに等しければ true。
     */
    bool operator==(const PartitionSet& other) const noexcept {
        return Base::operator==(other) && array_id_ == other.array_id_;
    }
    friend bool CustomNearEqual(std::type_identity<PartitionSet>, const PartitionSet& a, const PartitionSet& b) {
        return a == b;
    }

   private:
    friend class detail::HistoryVarImpl<VarImpl<PartitionSet>, PartitionSet, detail::OperationRecording::kSupported>;
    friend class ::nacre::testing::TestAccessor;
    friend struct detail::SetContainerAccess;

    template <nacre::util::StrongIdType U, class S>
    friend void TransferElement(VarAccessor& var_accessor, const VarWriteRef<PartitionSet<U, S>>& from_ref,
                                const VarWriteRef<PartitionSet<U, S>>& to_ref, U elem);
    template <nacre::util::StrongIdType U, class S>
    friend void SwapElements(VarAccessor& var_accessor, const VarWriteRef<PartitionSet<U, S>>& ref_a, U elem_a,
                             const VarWriteRef<PartitionSet<U, S>>& ref_b, U elem_b);
    template <nacre::util::StrongIdType U, class S>
    friend void TransferElements(VarAccessor& var_accessor, const VarWriteRef<PartitionSet<U, S>>& from_ref,
                                 const VarWriteRef<PartitionSet<U, S>>& to_ref, std::span<const U> elems);
    template <template <class> class P, nacre::util::StrongIdType Key, nacre::util::StrongIdType U,
              class ModelT>
        requires std::same_as<ModelT, Model>
    friend VarArray<Key, P<U>> AddPartitionSetVarArray(
        ModelT& model, const nacre::util::IdVector<Key, std::vector<U>>& initial_blocks, std::string_view name);

    PartitionSet(const std::vector<T>& data, std::uint64_t array_id) : Base(data), array_id_(array_id) {}

    PartitionSet& Assign(const PartitionSet& other) {
        Base::AssignStorage(other);
        array_id_ = other.array_id_;
        return *this;
    }

    std::optional<std::uint64_t> array_id_;
};

/**
 * @brief 要素を移動元集合から移動先集合へ移す。
 * @note 複数要素をまとめて移すときは TransferElements を使う。
 * @pre from_ref と to_ref は同じ配列の異なる集合であり、elem が移動元に存在すること。Release では未検査。
 * @throws nacre::util::Exception (Debug 限定) 2 集合が同一、配列 ID の不一致、または要素の不在。
 * @complexity O(移動元と移動先の要素数)。想定規模はブロックの要素数 = 1〜10⁵ (典型 10〜10²)。
 */
template <nacre::util::StrongIdType T, class S>
void TransferElement(VarAccessor& var_accessor, const VarWriteRef<PartitionSet<T, S>>& from_ref,
                     const VarWriteRef<PartitionSet<T, S>>& to_ref, T elem) {
    PartitionSet<T, S>& from_set = var_accessor.MutateValue(from_ref);
    PartitionSet<T, S>& to_set = var_accessor.MutateValue(to_ref);

    if constexpr (nacre::kIsDebug) detail::CheckTransferPair(from_ref, to_ref, from_set, to_set);

    from_set.Erase(elem);
    to_set.Insert(elem);
}

/**
 * @brief 2 つの集合の間で要素を 1 つずつ交換する。
 * @pre ref_a と ref_b は同じ配列の異なる集合であり、elem_a が A に、elem_b が B に存在すること。
 *      Release では未検査。
 * @throws nacre::util::Exception (Debug 限定) 2 集合が同一、配列 ID の不一致、または要素の不在。
 * @complexity O(両集合の要素数)。想定規模はブロックの要素数 = 1〜10⁵ (典型 10〜10²)。
 */
template <nacre::util::StrongIdType T, class S>
void SwapElements(VarAccessor& var_accessor, const VarWriteRef<PartitionSet<T, S>>& ref_a, T elem_a,
                  const VarWriteRef<PartitionSet<T, S>>& ref_b, T elem_b) {
    PartitionSet<T, S>& set_a = var_accessor.MutateValue(ref_a);
    PartitionSet<T, S>& set_b = var_accessor.MutateValue(ref_b);

    if constexpr (nacre::kIsDebug) detail::CheckTransferPair(ref_a, ref_b, set_a, set_b);

    set_a.Erase(elem_a);
    set_b.Erase(elem_b);
    set_a.Insert(elem_b);
    set_b.Insert(elem_a);
}

/**
 * @brief 指定した要素群を移動元集合から移動先集合へ移す。
 * @param elems 重複不可。
 * @pre from_ref と to_ref は同じ配列の異なる集合であり、elems の全要素が移動元に存在すること。
 *      Release では未検査。
 * @note elems は移動元の記憶域や、いずれかの集合の操作履歴の要素列を指していてもよい。
 * @throws nacre::util::Exception (Debug 限定) 2 集合が同一、配列 ID の不一致、または要素の不在。
 * @complexity O(|elems| log |elems| + 両集合の要素数)。想定規模はブロックの要素数 = 1〜10⁵ (典型 10〜10²)、
 *             移す要素数 |elems| = 1〜移動元の要素数 (典型 1〜10²。ブロックの要素の多くを移す呼び出しもある)。
 */
template <nacre::util::StrongIdType T, class S>
void TransferElements(VarAccessor& var_accessor, const VarWriteRef<PartitionSet<T, S>>& from_ref,
                      const VarWriteRef<PartitionSet<T, S>>& to_ref, std::span<const T> elems) {
    PartitionSet<T, S>& from_set = var_accessor.MutateValue(from_ref);
    PartitionSet<T, S>& to_set = var_accessor.MutateValue(to_ref);

    if constexpr (nacre::kIsDebug) detail::CheckTransferPair(from_ref, to_ref, from_set, to_set);

    const std::span<const T> sorted = to_set.InsertRange(elems);
    from_set.EraseCanonicalRange(sorted);
}

/**
 * @brief 分割ブロック変数配列を宣言する。
 * @tparam P ブロックの型 (`PartitionSet` か、記憶域をビット集合にした `BitmapPartitionSet`)。
 * @param initial_blocks 空ブロック可。
 * @param name 表示専用。指定すると各変数は `name[キー番号]`、空なら `v<id>`。
 * @throws nacre::util::Exception 要素 ID 型 T のキー空間が未宣言、ブロック数が 2 未満、要素が要素のキー空間の
 *         範囲外、要素が全体で重複、ブロック群が要素のキー空間を被覆していない、または
 *         ブロックのキー空間 Key が別の大きさで宣言済みの場合。
 * @complexity O(総要素数)。
 */
template <template <class> class P, nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class ModelT>
    requires std::same_as<ModelT, Model>
VarArray<Key, P<T>> AddPartitionSetVarArray(ModelT& model,
                                            const nacre::util::IdVector<Key, std::vector<T>>& initial_blocks,
                                            const std::string_view name) {
    const std::size_t block_count = initial_blocks.size();
    if (!(2 <= block_count)) [[unlikely]] {
        throw nacre::util::Exception("集合の数は2以上である必要があります。set_count = " +
                                         std::to_string(block_count));
    }

    detail::CheckPartitionCoverage(model.template GetKeySpace<T>(), initial_blocks);
    model.template DeclareKeySpace<Key>(block_count);

    const std::uint64_t array_id = detail::NextPartitionArrayId();

    nacre::util::IdVector<Key, Var<P<T>>> vars;
    for (const auto key : initial_blocks.GetKeys()) {
        vars.push_back(detail::PartitionVarEntry::AddDecisionVar(model, P<T>(initial_blocks[key], array_id),
                                                                 detail::ElementName(name, key)));
    }
    return detail::VarGroupEntry::IssueNewArrayGroup(model, std::move(vars), detail::ArrayKeySpace::Declare);
}

/**
 * @brief 既定の記憶域の PartitionSet の変数配列を宣言する。
 * @throws nacre::util::Exception ブロックの型を指定する形と同じ。
 * @complexity ブロックの型を指定する形と同じ。
 */
template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class ModelT>
    requires std::same_as<ModelT, Model>
VarArray<Key, PartitionSet<T>> AddPartitionSetVarArray(
    ModelT& model, const nacre::util::IdVector<Key, std::vector<T>>& initial_blocks, const std::string_view name) {
    return AddPartitionSetVarArray<detail::DefaultPartitionSet>(model, initial_blocks, name);
}

template <class T, class S>
class VarImpl<PartitionSet<T, S>> : public detail::HistoryVarImpl<VarImpl<PartitionSet<T, S>>, PartitionSet<T, S>,
                                                                  detail::OperationRecording::kSupported> {
    using Base =
        detail::HistoryVarImpl<VarImpl<PartitionSet<T, S>>, PartitionSet<T, S>, detail::OperationRecording::kSupported>;

   public:
    VarImpl() = default;

    explicit VarImpl(const PartitionSet<T, S>& value) : Base(value) {}
};

template <class T, class S>
struct VarAccessorCapability<PartitionSet<T, S>> {
    static constexpr bool kSettable = false;
    static constexpr bool kHasPrev = false;
    static constexpr bool kHasChanged = false;
    static constexpr bool kMutable = true;
};

}  // namespace cbls

}  // namespace nacre

#endif  // NACRE_CBLS_PARTITION_SET_H
