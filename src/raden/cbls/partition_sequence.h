#ifndef RADEN_CBLS_PARTITION_SEQUENCE_H
#define RADEN_CBLS_PARTITION_SEQUENCE_H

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
#include <utility>
#include <vector>

#include "raden/cbls/detail/history_var_impl.h"
#include "raden/cbls/detail/ordered_history_storage.h"
#include "raden/cbls/detail/partition_array.h"
#include "raden/cbls/key_space.h"
#include "raden/cbls/model_definition.h"
#include "raden/cbls/sequence_op.h"
#include "raden/cbls/var.h"
#include "raden/cbls/var_accessor.h"
#include "raden/cbls/var_array.h"
#include "raden/cbls/var_array_fwd.h"
#include "raden/cbls/var_impl.h"
#include "raden/cbls/var_ref.h"
#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/id_vector.h"
#include "raden/util/strong_id.h"

namespace raden {
namespace testing {
class TestAccessor;
}
namespace cbls {

template <raden::util::StrongIdType T, class Storage = detail::OrderedStorage<T>>
class PartitionSequence;

/**
 * @brief 記憶域を塊の列にした PartitionSequence。
 * @complexity 1 要素の出入りと移動と要素の位置は O(B + log(n / B))、添字は O(log(n / B)) (B は塊の大きさの上限)。
 *             想定規模は列の長さ n = 10³〜10⁶ (典型 10⁴)。
 * @note 書き込みの多い長い列に使う。作成は AddPartitionSequenceVarArray<ChunkedPartitionSequence>。
 */
template <class T>
using ChunkedPartitionSequence = PartitionSequence<T, detail::ChunkedOrderedStorage<T>>;

namespace detail {

template <class T>
using DefaultPartitionSequence = PartitionSequence<T>;

}  // namespace detail

template <raden::util::StrongIdType T, class S>
void TransferElement(VarAccessor& var_accessor, const VarWriteRef<PartitionSequence<T, S>>& from_ref,
                     const VarWriteRef<PartitionSequence<T, S>>& to_ref, T elem, std::size_t index);

template <raden::util::StrongIdType T, class S>
void SwapElements(VarAccessor& var_accessor, const VarWriteRef<PartitionSequence<T, S>>& ref_a, T elem_a,
                  const VarWriteRef<PartitionSequence<T, S>>& ref_b, T elem_b);

template <raden::util::StrongIdType T, class S>
void SwapElements(VarAccessor& var_accessor, const VarWriteRef<PartitionSequence<T, S>>& ref_a, T elem_a,
                  std::size_t index_a, const VarWriteRef<PartitionSequence<T, S>>& ref_b, T elem_b,
                  std::size_t index_b);

template <raden::util::StrongIdType T, class S>
void TransferSegment(VarAccessor& var_accessor, const VarWriteRef<PartitionSequence<T, S>>& from_ref, std::size_t start,
                     std::size_t length, const VarWriteRef<PartitionSequence<T, S>>& to_ref, std::size_t index);

template <template <class> class P, raden::util::StrongIdType Key, raden::util::StrongIdType T, class ModelT>
    requires std::same_as<ModelT, Model>
VarArray<Key, P<T>> AddPartitionSequenceVarArray(ModelT& model,
                                                 const raden::util::IdVector<Key, std::vector<T>>& initial_members,
                                                 std::string_view name = {});

template <raden::util::StrongIdType Key, raden::util::StrongIdType T, class ModelT>
    requires std::same_as<ModelT, Model>
VarArray<Key, PartitionSequence<T>> AddPartitionSequenceVarArray(
    ModelT& model, const raden::util::IdVector<Key, std::vector<T>>& initial_members, std::string_view name = {});

/**
 * @brief 分割を成す列の配列専用の順序コンテナ。
 * @complexity 想定規模は列の長さ n = 1〜10⁴ (典型 10²〜10³)。
 * @note 想定規模より長く書き込みの多い列は ChunkedPartitionSequence を使う。
 * @invariant 同じ配列の PartitionSequence 群は、生成時にモデルへ宣言されていた T のキー空間の分割を成す。
 */
template <raden::util::StrongIdType T, class Storage>
class PartitionSequence : private detail::OrderedHistoryStorage<T, SequenceOperations<T>, Storage> {
    using Base = detail::OrderedHistoryStorage<T, SequenceOperations<T>, Storage>;

   public:
    using value_type = T;

    /** @brief 不在の要素に GetPosition が返す位置。 */
    static constexpr std::size_t kInvalidPos = Base::kInvalidPos;

    /** @brief どの配列にも属さない detached 値を作る。 */
    PartitionSequence() = default;

    /**
     * @brief コピーは独立した値であり、巻き戻し義務 (Rollback 対象であること) は引き継がない。
     *        配列 ID は引き継ぐ。
     */
    PartitionSequence(const PartitionSequence& other) = default;

    /**
     * @brief ムーブ構築。
     * @throws raden::util::Exception other が巻き戻し義務を負っている場合。
     */
    PartitionSequence(PartitionSequence&& other) = default;

    /**
     * @brief コピー代入。
     * @throws raden::util::Exception 巻き戻し義務を負っている (トランザクション中の変数値である) 場合。
     *         Release でも検査する。
     * @note 全構築で値全体を作り直すときは VarAccessor::RebuildValue を使う。
     */
    PartitionSequence& operator=(const PartitionSequence& other) = default;

    ~PartitionSequence() = default;

    using Base::back;
    using Base::begin;
    using Base::cbegin;
    using Base::cend;
    using Base::contains;
    using Base::empty;
    using Base::end;
    using Base::front;
    using Base::GetMaxElemCount;
    using Base::GetOperations;
    using Base::GetPosition;
    using Base::IteratorAt;
    using Base::rbegin;
    using Base::rend;
    using Base::size;
    using Base::operator[];

    using Base::Move;
    using Base::MoveRange;
    using Base::Reverse;
    using Base::Swap;

    /**
     * @brief 所属する配列の ID を返す。
     * @return detached 値 (デフォルト構築) は nullopt。
     */
    const std::optional<std::uint64_t>& GetArrayId() const noexcept { return array_id_; }

    friend std::ostream& operator<<(std::ostream& os, const PartitionSequence& obj) {
        for (const auto& i : obj) {
            os << "[" << i << "]";
        }
        return os;
    }

    /** @brief 並びと配列 ID がともに等しいかを返す。 */
    bool operator==(const PartitionSequence& other) const noexcept {
        return Base::operator==(other) && array_id_ == other.array_id_;
    }
    friend bool CustomNearEqual(std::type_identity<PartitionSequence>, const PartitionSequence& a,
                                const PartitionSequence& b) {
        return a == b;
    }

   private:
    friend class detail::HistoryVarImpl<VarImpl<PartitionSequence>, PartitionSequence,
                                        detail::OperationRecording::kSupported>;
    friend class ::raden::testing::TestAccessor;

    template <raden::util::StrongIdType U, class S>
    friend void TransferElement(VarAccessor& var_accessor, const VarWriteRef<PartitionSequence<U, S>>& from_ref,
                                const VarWriteRef<PartitionSequence<U, S>>& to_ref, U elem, std::size_t index);
    template <raden::util::StrongIdType U, class S>
    friend void SwapElements(VarAccessor& var_accessor, const VarWriteRef<PartitionSequence<U, S>>& ref_a, U elem_a,
                             std::size_t index_a, const VarWriteRef<PartitionSequence<U, S>>& ref_b, U elem_b,
                             std::size_t index_b);
    template <raden::util::StrongIdType U, class S>
    friend void TransferSegment(VarAccessor& var_accessor, const VarWriteRef<PartitionSequence<U, S>>& from_ref,
                                std::size_t start, std::size_t length,
                                const VarWriteRef<PartitionSequence<U, S>>& to_ref, std::size_t index);
    template <template <class> class P, raden::util::StrongIdType Key, raden::util::StrongIdType U,
              class ModelT>
        requires std::same_as<ModelT, Model>
    friend VarArray<Key, P<U>> AddPartitionSequenceVarArray(
        ModelT& model, const raden::util::IdVector<Key, std::vector<U>>& initial_members, std::string_view name);

    PartitionSequence(const KeySpace<T>& key_space, const std::vector<T>& data, std::uint64_t array_id)
        : Base(key_space, data), array_id_(array_id) {}

    PartitionSequence& Assign(const PartitionSequence& other) {
        Base::AssignStorage(other);
        array_id_ = other.array_id_;
        return *this;
    }

    std::optional<std::uint64_t> array_id_;
};

/**
 * @brief 要素を移動元の列から移動先の列の指定位置へ移す。
 * @param index 移動先で要素が占める位置 (挿入後の座標)。
 * @pre from_ref と to_ref は同じ配列の異なる列であり、elem が移動元に存在し、index が移動先の長さ以下であること。
 *      Release では未検査。
 * @post 移動元には Erase、移動先には Insert が 1 件ずつ記録される。
 * @throws raden::util::Exception (Debug 限定) 2 つの列が同一・配列 ID の不一致、要素の不在、または位置が
 *         範囲外の場合。
 * @complexity O(移動元と移動先の長さ)。塊の列の記憶域 (ChunkedPartitionSequence) では O(B + log(n / B)) (n
 * は列の長さ、B は塊の大きさの上限)。 想定規模は列の長さ = 1〜10⁴ (典型 10²〜10³)、塊の列の記憶域では 10³〜10⁶ (典型
 * 10⁴)。
 */
template <raden::util::StrongIdType T, class S>
void TransferElement(VarAccessor& var_accessor, const VarWriteRef<PartitionSequence<T, S>>& from_ref,
                     const VarWriteRef<PartitionSequence<T, S>>& to_ref, T elem, std::size_t index) {
    PartitionSequence<T, S>& from = var_accessor.MutateValue(from_ref);
    PartitionSequence<T, S>& to = var_accessor.MutateValue(to_ref);

    if constexpr (raden::kIsDebug) detail::CheckTransferPair(from_ref, to_ref, from, to);

    from.Erase(elem);
    to.Insert(index, elem);
}

/**
 * @brief 2 つの列の要素を入れ替え、それぞれを相手の列の指定位置へ置く。
 * @param index_a elem_a が列 B で占める位置 (入れ替え後の座標)。
 * @param index_b elem_b が列 A で占める位置 (入れ替え後の座標)。
 * @pre ref_a と ref_b は同じ配列の異なる列であり、elem_a が A に、elem_b が B に存在し、index_a が B の長さ未満、
 *      index_b が A の長さ未満であること。Release では未検査。
 * @post 各列の長さは変わらない。両方の列に、削除 1 つと挿入 1 つの EraseInsert が 1 件ずつ記録される。
 * @throws raden::util::Exception (Debug 限定) 2 つの列が同一・配列 ID の不一致、要素の不在、または位置が
 *         範囲外の場合。
 * @complexity 各列で O(列の長さ − min(出す要素の位置, 置く位置))。同じ位置での差し替えなら O(1)。塊の列の記憶域
 *             (ChunkedPartitionSequence) では各列で O(B + log(n / B)) (n は列の長さ、B は塊の大きさの上限、列が 2B
 *             より短ければ O(n))、同じ位置での差し替えなら O(log(n / B))。想定規模は列の長さ = 1〜10⁴
 *             (典型 10²〜10³)、塊の列の記憶域では 10³〜10⁶ (典型 10⁴)、出す要素の位置と置く位置 = 0〜列の長さ
 *             (一様な手では小さい方が典型 列の長さ/3)。
 */
template <raden::util::StrongIdType T, class S>
void SwapElements(VarAccessor& var_accessor, const VarWriteRef<PartitionSequence<T, S>>& ref_a, T elem_a,
                  const std::size_t index_a, const VarWriteRef<PartitionSequence<T, S>>& ref_b, T elem_b,
                  const std::size_t index_b) {
    PartitionSequence<T, S>& seq_a = var_accessor.MutateValue(ref_a);
    PartitionSequence<T, S>& seq_b = var_accessor.MutateValue(ref_b);

    if constexpr (raden::kIsDebug) detail::CheckTransferPair(ref_a, ref_b, seq_a, seq_b);

    const std::pair<std::size_t, T> erased_a[] = {{seq_a.GetPosition(elem_a), elem_a}};
    const std::pair<std::size_t, T> inserted_a[] = {{index_b, elem_b}};
    const std::pair<std::size_t, T> erased_b[] = {{seq_b.GetPosition(elem_b), elem_b}};
    const std::pair<std::size_t, T> inserted_b[] = {{index_a, elem_a}};
    seq_a.EraseInsert(erased_a, inserted_a);
    seq_b.EraseInsert(erased_b, inserted_b);
}

/**
 * @brief 2 つの列の要素を、互いの位置へ入れ替える。
 * @param elem_a 列 B では elem_b の位置に入る。
 * @param elem_b 列 A では elem_a の位置に入る。
 * @pre ref_a と ref_b は同じ配列の異なる列であり、elem_a が A に、elem_b が B に存在すること。
 *      Release では未検査。
 * @post 各列では同じ位置の要素が差し替わるだけで、他の要素の位置はずれない。
 * @post 両方の列に、位置 1 つの EraseInsert が 1 件ずつ記録される。
 * @throws raden::util::Exception (Debug 限定) 2 つの列が同一・配列 ID の不一致、または要素の不在。
 * @complexity O(1)。塊の列の記憶域 (ChunkedPartitionSequence) では O(log(n / B)) (n は列の長さ、B は塊の大きさの
 *             上限)。
 */
template <raden::util::StrongIdType T, class S>
void SwapElements(VarAccessor& var_accessor, const VarWriteRef<PartitionSequence<T, S>>& ref_a, T elem_a,
                  const VarWriteRef<PartitionSequence<T, S>>& ref_b, T elem_b) {
    const std::size_t pos_a = var_accessor.GetValue(ref_a).GetPosition(elem_a);
    const std::size_t pos_b = var_accessor.GetValue(ref_b).GetPosition(elem_b);
    SwapElements(var_accessor, ref_a, elem_a, pos_b, ref_b, elem_b, pos_a);
}

/**
 * @brief 移動元の列の連続区間を、並びを保って移動先の列の指定位置へ移す。
 * @param index 移動先で区間の先頭が占める位置 (挿入後の座標)。
 * @pre from_ref と to_ref は同じ配列の異なる列であり、`start + length` が移動元の長さ以下、index が移動先の長さ
 *      以下であること。Release では未検査。
 * @post 移動先には InsertRange、移動元には EraseRange が 1 件ずつ記録される (区間が 1 要素なら Insert / Erase、
 *       空なら何も記録しない)。
 * @throws raden::util::Exception (Debug 限定) 2 つの列が同一・配列 ID の不一致、または区間・位置が範囲外の場合。
 * @complexity O(移動元と移動先の長さ + length)。塊の列の記憶域 (ChunkedPartitionSequence) では O(length + B + log(n /
 * B)) (n は列の長さ、B は塊の大きさの 上限、塊を割るか併せる手と、区間が塊を 3 つ以上またぐ手では O(length + B + n /
 * B))。 想定規模は列の長さ = 1〜10⁴ (典型 10²〜10³)、塊の列の記憶域では 10³〜10⁶ (典型 10⁴)、区間の長さ length =
 * 1〜移動元の長さ (典型 数件)。
 */
template <raden::util::StrongIdType T, class S>
void TransferSegment(VarAccessor& var_accessor, const VarWriteRef<PartitionSequence<T, S>>& from_ref, std::size_t start,
                     std::size_t length, const VarWriteRef<PartitionSequence<T, S>>& to_ref, std::size_t index) {
    PartitionSequence<T, S>& from = var_accessor.MutateValue(from_ref);
    PartitionSequence<T, S>& to = var_accessor.MutateValue(to_ref);

    if constexpr (raden::kIsDebug) {
        detail::CheckTransferPair(from_ref, to_ref, from, to);
        if (!(start + length <= from.size())) [[unlikely]] {
            throw raden::util::Exception("移す区間が移動元の範囲外です。start = " + std::to_string(start) +
                                             " length = " + std::to_string(length) +
                                             " 移動元の長さ=" + std::to_string(from.size()));
        }
    }

    const auto first = from.IteratorAt(start);
    to.InsertRangeFrom(index, first, std::next(first, static_cast<std::ptrdiff_t>(length)));
    from.EraseRange(start, length);
}

template <class T, class S>
class VarImpl<PartitionSequence<T, S>>
    : public detail::HistoryVarImpl<VarImpl<PartitionSequence<T, S>>, PartitionSequence<T, S>,
                                    detail::OperationRecording::kSupported> {
    using Base = detail::HistoryVarImpl<VarImpl<PartitionSequence<T, S>>, PartitionSequence<T, S>,
                                        detail::OperationRecording::kSupported>;

   public:
    VarImpl() = default;

    explicit VarImpl(const PartitionSequence<T, S>& value) : Base(value) {}
};

template <class T, class S>
struct VarAccessorCapability<PartitionSequence<T, S>> {
    static constexpr bool kSettable = false;
    static constexpr bool kHasPrev = false;
    static constexpr bool kHasChanged = false;
    static constexpr bool kMutable = true;
};

/**
 * @brief 分割を成す列の変数配列を宣言する。
 * @tparam P 列の型。塊の列の記憶域は ChunkedPartitionSequence を指定する
 *           (`AddPartitionSequenceVarArray<ChunkedPartitionSequence>(...)`)。連続の記憶域は P を書かない形で作る。
 * @param initial_members 各メンバーの並び。空のメンバー可。
 * @param name 表示専用。指定すると各変数は `name[キー番号]`、空なら `v<id>`。
 * @throws raden::util::Exception 要素 ID 型 T のキー空間が未宣言、メンバー数が 2 未満、要素が要素のキー空間の
 *         範囲外、要素が全体で重複、メンバー群が要素のキー空間を被覆していない、メンバーのキー空間 Key が別の大きさで
 *         宣言済み、または要素のキー空間の大きさが記憶域の上限 (連続の記憶域は 2³² − 2、塊の列の記憶域は 2³² − 3) を
 *         超える場合。
 * @complexity 時間・メモリとも O(メンバー数 × キー空間のサイズ)。メモリはメンバー 1 つあたり 4 バイト / キー。
 *   想定規模はメンバー数 × キー空間のサイズ ≤ 3 × 10⁸ で、上端は 1 組約 1.1 GiB、初期値・解状態・最良解の 3 組で
 *   約 3.4 GiB。
 */
template <template <class> class P, raden::util::StrongIdType Key, raden::util::StrongIdType T, class ModelT>
    requires std::same_as<ModelT, Model>
VarArray<Key, P<T>> AddPartitionSequenceVarArray(ModelT& model,
                                                 const raden::util::IdVector<Key, std::vector<T>>& initial_members,
                                                 const std::string_view name) {
    const std::size_t member_count = initial_members.size();
    if (!(2 <= member_count)) [[unlikely]] {
        throw raden::util::Exception("列の数は2以上である必要があります。member_count = " +
                                         std::to_string(member_count));
    }
    const KeySpace<T> elem_space = model.template GetKeySpace<T>();
    detail::CheckPartitionCoverage(elem_space, initial_members);
    model.template DeclareKeySpace<Key>(member_count);

    const std::uint64_t array_id = detail::NextPartitionArrayId();

    raden::util::IdVector<Key, Var<P<T>>> vars;
    for (const auto key : initial_members.GetKeys()) {
        vars.push_back(detail::PartitionVarEntry::AddDecisionVar(
            model, P<T>(elem_space, initial_members[key], array_id), detail::ElementName(name, key)));
    }
    return detail::VarGroupEntry::IssueNewArrayGroup(model, std::move(vars), detail::ArrayKeySpace::Declare);
}

/**
 * @brief 連続の記憶域の PartitionSequence の変数配列を宣言する。
 * @throws raden::util::Exception 列の型を指定する形と同じ。
 * @complexity 列の型を指定する形と同じ。
 */
template <raden::util::StrongIdType Key, raden::util::StrongIdType T, class ModelT>
    requires std::same_as<ModelT, Model>
VarArray<Key, PartitionSequence<T>> AddPartitionSequenceVarArray(
    ModelT& model, const raden::util::IdVector<Key, std::vector<T>>& initial_members, const std::string_view name) {
    return AddPartitionSequenceVarArray<detail::DefaultPartitionSequence>(model, initial_members, name);
}

}  // namespace cbls

}  // namespace raden

#endif  // RADEN_CBLS_PARTITION_SEQUENCE_H
