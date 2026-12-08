#ifndef RADEN_CBLS_PERMUTATION_H
#define RADEN_CBLS_PERMUTATION_H

#include <algorithm>
#include <concepts>
#include <limits>
#include <ostream>
#include <type_traits>
#include <utility>
#include <vector>

#include "raden/cbls/detail/history_var_impl.h"
#include "raden/cbls/detail/ordered_history_storage.h"
#include "raden/cbls/key_space.h"
#include "raden/cbls/ordered_op.h"
#include "raden/cbls/var_accessor.h"
#include "raden/cbls/var_impl.h"
#include "raden/util/exception.h"
#include "raden/util/strong_id.h"
#include "raden/util/variant_visitor.h"

namespace raden {
namespace testing {
class TestAccessor;
}
namespace cbls {

/** @brief Permutation<T> の操作履歴。 */
template <raden::util::StrongIdType T>
class PermutationOperations
    : public detail::OperationLog<detail::NoOpBuffers, raden::cbls::MoveOp<T>, raden::cbls::SwapOp<T>,
                                  raden::cbls::ReverseOp<T>, raden::cbls::MoveRangeOp<T>> {
    // 修飾しない名前は下の同名のメンバ別名で意味が変わり不適格になるので、基底は名前空間で修飾する
    using Base = detail::OperationLog<detail::NoOpBuffers, raden::cbls::MoveOp<T>, raden::cbls::SwapOp<T>,
                                      raden::cbls::ReverseOp<T>, raden::cbls::MoveRangeOp<T>>;

   public:
    using MoveOp = raden::cbls::MoveOp<T>;
    using SwapOp = raden::cbls::SwapOp<T>;
    using ReverseOp = raden::cbls::ReverseOp<T>;
    using MoveRangeOp = raden::cbls::MoveRangeOp<T>;

    using Operation = typename Base::Operation;

    PermutationOperations() = default;

    void EmplaceMove(const T& elem, std::size_t src, std::size_t dst) {
        this->operations_.emplace_back(std::in_place_type<MoveOp>, elem, src, dst);
    }

    void EmplaceSwap(const T& elem1, const T& elem2, std::size_t pos1, std::size_t pos2) {
        this->operations_.emplace_back(std::in_place_type<SwapOp>, elem1, elem2, pos1, pos2);
    }

    void EmplaceReverse(std::size_t start, std::size_t end) {
        this->operations_.emplace_back(std::in_place_type<ReverseOp>, start, end);
    }

    /**
     * @brief MoveRange 操作を構築して追加する。
     * @param elem セグメント先頭の要素。
     * @param src 移動元のセグメント先頭インデックス。
     * @param dst 移動先のセグメント先頭インデックス。
     */
    void EmplaceMoveRange(const T& elem, std::size_t src, std::size_t dst, std::size_t length) {
        this->operations_.emplace_back(std::in_place_type<MoveRangeOp>, elem, src, dst, length);
    }
};

namespace detail {

template <class T, class Compare>
std::size_t GetBoundIndex(const PermutationOperations<T>& operations, std::size_t init_val, Compare cmp) {
    using Ops = PermutationOperations<T>;
    std::size_t result = init_val;
    for (const auto& operation : operations) {
        raden::util::VisitVariant(
            operation, [&](const typename Ops::MoveOp& op) { result = cmp(result, cmp(op.src_index, op.dst_index)); },
            [&](const typename Ops::SwapOp& op) { result = cmp(result, cmp(op.pos1, op.pos2)); },
            [&](const typename Ops::ReverseOp& op) { result = cmp(result, cmp(op.start, op.end)); },
            [&](const typename Ops::MoveRangeOp& op) {
                result = cmp(result, cmp(op.src_index, op.dst_index));
                result = cmp(result, cmp(op.src_index + op.length - 1, op.dst_index + op.length - 1));
            });
    }
    return result;
}

template <class T>
std::size_t GetMinIndex(const PermutationOperations<T>& operations) {
    return GetBoundIndex(operations, std::numeric_limits<std::size_t>::max(),
                         [](std::size_t a, std::size_t b) { return std::min(a, b); });
}

template <class T>
std::size_t GetMaxIndex(const PermutationOperations<T>& operations) {
    return GetBoundIndex(operations, std::size_t{0}, [](std::size_t a, std::size_t b) { return std::max(a, b); });
}

}  // namespace detail

/**
 * @brief 操作履歴が最終状態で影響するインデックス範囲を返す。
 * @return 操作がない場合は番兵値 {max(), 0}。
 * @complexity O(operations.size())。想定規模は 1 手の操作履歴の件数 = 1〜10² (典型は 1〜2)。
 */
template <class T>
AffectedIndexRange GetAffectedIndexRange(const PermutationOperations<T>& operations) {
    return AffectedIndexRange{detail::GetMinIndex(operations), detail::GetMaxIndex(operations)};
}

namespace detail {

template <class C>
concept PermutationContainerValue = raden::util::StrongIdType<typename C::value_type> &&
                                    requires(const C c, const typename C::value_type e, const std::size_t i) {
                                        {
                                            c.GetOperations()
                                        } -> std::same_as<const PermutationOperations<typename C::value_type>&>;
                                        { c.GetPosition(e) } -> std::convertible_to<std::size_t>;
                                        { c.GetMaxElemCount() } -> std::convertible_to<std::size_t>;
                                        { c[i] } -> std::convertible_to<typename C::value_type>;
                                        { c.contains(e) } -> std::convertible_to<bool>;
                                        { c.size() } -> std::convertible_to<std::size_t>;
                                    };

}  // namespace detail

/** @brief 差分消費が可能な固定長の順序コンテナ。 */
template <class C>
concept PermutationContainer = detail::PermutationContainerValue<std::remove_cvref_t<C>>;

template <raden::util::StrongIdType T, class Storage = detail::OrderedStorage<T>>
class Permutation;

/**
 * @brief 記憶域を塊の列にした Permutation。
 * @complexity 1 要素の移動と要素の位置は O(B + log(n / B))、添字は O(log(n / B)) (B は塊の大きさの上限)。
 *             想定規模は順列の長さ n = 10³〜10⁶ (典型 10⁴)。
 * @note 並べ替えの多い長い順列に使う。
 */
template <class T>
using ChunkedPermutation = Permutation<T, detail::ChunkedOrderedStorage<T>>;

namespace detail {

template <class T>
using DefaultPermutation = Permutation<T>;

}  // namespace detail

/**
 * @brief 操作履歴付きの固定長順列コンテナ。[0, size) の全要素をちょうど 1 回ずつ含む数学的順列 (全単射) を表す。
 * @complexity 既定の記憶域では要素の位置は O(1)。想定規模は順列の長さ n = 1〜10⁴ (典型 10²〜10³)。
 * @note 想定規模より長く並べ替えの多い順列には、記憶域を塊の列にした ChunkedPermutation を使う。
 * @invariant size() == GetMaxElemCount()。全要素の GetPosition() が常に有効。
 */
template <raden::util::StrongIdType T, class Storage>
class Permutation : private detail::OrderedHistoryStorage<T, PermutationOperations<T>, Storage> {
    using Base = detail::OrderedHistoryStorage<T, PermutationOperations<T>, Storage>;

   public:
    using value_type = T;

    Permutation() = default;

    /**
     * @brief 順列データから構築する。
     * @param data [0, data.size()) の全要素をちょうど 1 回ずつ含むこと。
     * @post size() == GetMaxElemCount() == data.size()。
     * @throws raden::util::Exception data 内の要素が data.size() 以上の場合。
     * @throws raden::util::Exception data 内に重複要素がある場合。
     * @throws raden::util::Exception data.size() が記憶域の上限 (連続の記憶域は 2³² − 2、塊の列の記憶域は
     *         2³² − 3) を超える場合。
     */
    explicit Permutation(const std::vector<T>& data) : Base(data) {}

    /**
     * @brief キー空間の全要素を昇順に並べた恒等順列を構築する。
     * @post size() == key_space.size()。位置 i にキー空間の i 番目の要素が並ぶ。
     * @throws raden::util::Exception key_space.size() が記憶域の上限 (連続の記憶域は 2³² − 2、塊の列の記憶域は
     *         2³² − 3) を超える場合。
     */
    explicit Permutation(const KeySpace<T>& key_space) : Base(key_space) {}

    /** @brief コピーは独立した値であり、巻き戻し義務 (Rollback 対象であること) は引き継がない。 */
    Permutation(const Permutation& other) = default;

    /**
     * @brief ムーブ構築。
     * @throws raden::util::Exception other が巻き戻し義務を負っている場合。
     */
    Permutation(Permutation&& other) = default;

    /**
     * @brief コピー代入。
     * @throws raden::util::Exception 巻き戻し義務を負っている (トランザクション中の変数値である) 場合。
     *         Release でも検査する。
     * @note 全構築で値全体を作り直す場合は VarAccessor::RebuildValue を使う。
     */
    Permutation& operator=(const Permutation& other) = default;

    ~Permutation() = default;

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

    friend std::ostream& operator<<(std::ostream& os, const Permutation& obj) {
        for (const auto& i : obj) {
            os << "[" << i << "]";
        }
        return os;
    }

    /**
     * @brief 等値比較演算子。
     * @note 比較対象は最大要素数と順列データのみ (未コミットの操作履歴は含まない)。
     */
    bool operator==(const Permutation& other) const noexcept { return Base::operator==(other); }
    friend bool CustomNearEqual(std::type_identity<Permutation>, const Permutation& a, const Permutation& b) {
        return a == b;
    }

   private:
    friend class detail::HistoryVarImpl<VarImpl<Permutation>, Permutation, detail::OperationRecording::kSupported>;
    friend class ::raden::testing::TestAccessor;

    Permutation& Assign(const Permutation& other) {
        Base::AssignStorage(other);
        return *this;
    }
};

template <class T, class S>
class VarImpl<Permutation<T, S>> : public detail::HistoryVarImpl<VarImpl<Permutation<T, S>>, Permutation<T, S>,
                                                                 detail::OperationRecording::kSupported> {
    using Base =
        detail::HistoryVarImpl<VarImpl<Permutation<T, S>>, Permutation<T, S>, detail::OperationRecording::kSupported>;

   public:
    VarImpl() = default;

    explicit VarImpl(const Permutation<T, S>& value) : Base(value) {}
};

template <class T, class S>
struct VarAccessorCapability<Permutation<T, S>> {
    static constexpr bool kSettable = false;
    static constexpr bool kHasPrev = false;
    static constexpr bool kHasChanged = false;
    static constexpr bool kMutable = true;
};

}  // namespace cbls

}  // namespace raden

#endif  // RADEN_CBLS_PERMUTATION_H
