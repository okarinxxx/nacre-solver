#ifndef NACRE_CBLS_SEQUENCE_OP_H
#define NACRE_CBLS_SEQUENCE_OP_H

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <limits>
#include <span>
#include <type_traits>
#include <utility>

#include "nacre/cbls/detail/op_log_buffer.h"
#include "nacre/cbls/detail/ordered_storage.h"
#include "nacre/cbls/ordered_op.h"
#include "nacre/definition.h"
#include "nacre/util/strong_id.h"
#include "nacre/util/traits.h"
#include "nacre/util/variant_visitor.h"

namespace nacre::cbls {

/**
 * @brief Sequence<T> の操作履歴。
 * @note 区間操作と EraseInsert 操作の要素列は ElemsOf / ErasedOf / InsertedOf で読む。
 */
template <nacre::util::StrongIdType T>
class SequenceOperations
    : public detail::OperationLog<detail::OrderedOpBuffers<T>, nacre::cbls::MoveOp<T>, nacre::cbls::InsertOp<T>,
                                  nacre::cbls::EraseOp<T>, nacre::cbls::SwapOp<T>,
                                  nacre::cbls::ReverseOp<T>, nacre::cbls::MoveRangeOp<T>,
                                  nacre::cbls::InsertRangeOp<T>, nacre::cbls::EraseRangeOp<T>,
                                  nacre::cbls::EraseInsertOp<T>> {
    // 修飾しない名前は下の同名のメンバ別名で意味が変わり不適格になるので、基底は名前空間で修飾する
    using Base =
        detail::OperationLog<detail::OrderedOpBuffers<T>, nacre::cbls::MoveOp<T>, nacre::cbls::InsertOp<T>,
                             nacre::cbls::EraseOp<T>, nacre::cbls::SwapOp<T>, nacre::cbls::ReverseOp<T>,
                             nacre::cbls::MoveRangeOp<T>, nacre::cbls::InsertRangeOp<T>,
                             nacre::cbls::EraseRangeOp<T>, nacre::cbls::EraseInsertOp<T>>;

   public:
    using MoveOp = nacre::cbls::MoveOp<T>;
    using InsertOp = nacre::cbls::InsertOp<T>;
    using EraseOp = nacre::cbls::EraseOp<T>;
    using SwapOp = nacre::cbls::SwapOp<T>;
    using ReverseOp = nacre::cbls::ReverseOp<T>;
    using MoveRangeOp = nacre::cbls::MoveRangeOp<T>;
    using InsertRangeOp = nacre::cbls::InsertRangeOp<T>;
    using EraseRangeOp = nacre::cbls::EraseRangeOp<T>;
    using EraseInsertOp = nacre::cbls::EraseInsertOp<T>;

    using Operation = typename Base::Operation;

    SequenceOperations() = default;

    void EmplaceMove(const T& elem, std::size_t src, std::size_t dst) {
        this->operations_.emplace_back(std::in_place_type<MoveOp>, elem, src, dst);
    }

    void EmplaceInsert(const T& elem, std::size_t index) {
        this->operations_.emplace_back(std::in_place_type<InsertOp>, elem, index);
    }

    void EmplaceErase(const T& elem, std::size_t index) {
        this->operations_.emplace_back(std::in_place_type<EraseOp>, elem, index);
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

    /**
     * @brief InsertRange 操作を構築して追加する。
     * @param elems 本ログの要素列を指していてもよい。
     */
    void EmplaceInsertRange(std::size_t index, std::span<const T> elems) {
        this->operations_.emplace_back(std::in_place_type<InsertRangeOp>, index,
                                       detail::AppendToOpBuffer(this->buffers_.elems, elems), elems.size());
    }

    /**
     * @brief EraseRange 操作を構築して追加する。
     * @param elems 本ログの要素列を指していてもよい。
     */
    void EmplaceEraseRange(std::size_t index, std::span<const T> elems) {
        this->operations_.emplace_back(std::in_place_type<EraseRangeOp>, index,
                                       detail::AppendToOpBuffer(this->buffers_.elems, elems), elems.size());
    }

    /**
     * @brief EraseInsert 操作を構築して追加する。
     * @param erased 削除した (旧位置, 要素) 列。本ログの列を指していてもよい。
     * @param inserted 挿入した (最終位置, 要素) 列。本ログの列を指していてもよい。
     */
    void EmplaceEraseInsert(std::span<const std::pair<std::size_t, T>> erased,
                            std::span<const std::pair<std::size_t, T>> inserted) {
        const std::size_t offset = detail::AppendToOpBuffer(this->buffers_.placed, std::array{erased, inserted});
        this->operations_.emplace_back(std::in_place_type<EraseInsertOp>, offset, erased.size(), inserted.size());
    }

    /**
     * @brief 区間操作の要素列を返す。
     * @param op 本ログの操作。
     * @return 挿入した要素列 (挿入後の並び順)。本ログへの追記・clear で失効する。
     * @throws nacre::util::Exception (Debug 限定) op の要素列が本ログのバッファに収まらない場合
     *         (他のログの操作・clear の前の操作)。
     */
    std::span<const T> ElemsOf(const InsertRangeOp& op) const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) detail::CheckOpBufferRange(op.offset, op.count, this->buffers_.elems.size());
        return {this->buffers_.elems.data() + op.offset, op.count};
    }

    /**
     * @brief 区間操作の要素列を返す。
     * @param op 本ログの操作。
     * @return 削除した要素列 (削除前の並び順)。本ログへの追記・clear で失効する。
     * @throws nacre::util::Exception (Debug 限定) op の要素列が本ログのバッファに収まらない場合
     *         (他のログの操作・clear の前の操作)。
     */
    std::span<const T> ElemsOf(const EraseRangeOp& op) const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) detail::CheckOpBufferRange(op.offset, op.count, this->buffers_.elems.size());
        return {this->buffers_.elems.data() + op.offset, op.count};
    }

    /**
     * @brief EraseInsert 操作の削除列を返す。
     * @param op 本ログの操作。
     * @return 削除した (旧位置, 要素) 列 (旧位置の昇順)。本ログへの追記・clear で失効する。
     * @throws nacre::util::Exception (Debug 限定) op の列が本ログのバッファに収まらない場合
     *         (他のログの操作・clear の前の操作)。
     */
    std::span<const std::pair<std::size_t, T>> ErasedOf(const EraseInsertOp& op) const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) CheckPlacedRange(op);
        return {this->buffers_.placed.data() + op.offset, op.erased_count};
    }

    /**
     * @brief EraseInsert 操作の挿入列を返す。
     * @param op 本ログの操作。
     * @return 挿入した (最終位置, 要素) 列 (最終位置の昇順)。本ログへの追記・clear で失効する。
     * @throws nacre::util::Exception (Debug 限定) op の列が本ログのバッファに収まらない場合
     *         (他のログの操作・clear の前の操作)。
     */
    std::span<const std::pair<std::size_t, T>> InsertedOf(const EraseInsertOp& op) const
        noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) CheckPlacedRange(op);
        return {this->buffers_.placed.data() + op.offset + op.erased_count, op.inserted_count};
    }

   private:
    void CheckPlacedRange(const EraseInsertOp& op) const {
        detail::CheckOpBufferRange(op.offset, op.erased_count + op.inserted_count, this->buffers_.placed.size());
    }
};

/**
 * @brief 操作履歴が影響するインデックス範囲を最終状態の座標系で返す。
 * @return 末尾要素の Erase では max_index が最終順列長に等しくなり得るため、
 *         添字として使う場合は呼び出し側で順列長にクランプすること。
 * @complexity O(操作数 + EraseInsert 操作の要素数)。
 * @note 削除位置の列と挿入位置の列が等しい EraseInsert (各位置の要素の差し替え) は、最初と最後の差し替え位置の
 *       間だけを影響範囲に含める。
 */
template <class T>
AffectedIndexRange GetAffectedIndexRange(const SequenceOperations<T>& operations) {
    using Ops = SequenceOperations<T>;
    AffectedIndexRange range{std::numeric_limits<std::size_t>::max(), 0};
    bool has_range = false;

    const auto include = [&](std::size_t lo, std::size_t hi) {
        range.min_index = std::min(range.min_index, lo);
        range.max_index = std::max(range.max_index, hi);
        has_range = true;
    };
    const auto shift_up = [&](std::size_t at, std::size_t count) {
        if (has_range) {
            if (range.min_index >= at) range.min_index += count;
            if (range.max_index >= at) range.max_index += count;
        }
    };
    const auto shift_down = [&](std::size_t at, std::size_t count) {
        if (has_range) {
            const auto shift = [&](std::size_t x) { return x >= at + count ? x - count : std::min(x, at); };
            range.min_index = shift(range.min_index);
            range.max_index = shift(range.max_index);
        }
    };

    for (const auto& operation : operations) {
        nacre::util::VisitVariant(
            operation,
            [&](const typename Ops::MoveOp& op) {
                include(std::min(op.src_index, op.dst_index), std::max(op.src_index, op.dst_index));
            },
            [&](const typename Ops::InsertOp& op) {
                shift_up(op.index, 1);
                include(op.index, op.index);
            },
            [&](const typename Ops::EraseOp& op) {
                shift_down(op.index, 1);
                include(op.index, op.index);
            },
            [&](const typename Ops::SwapOp& op) { include(std::min(op.pos1, op.pos2), std::max(op.pos1, op.pos2)); },
            [&](const typename Ops::ReverseOp& op) { include(op.start, op.end); },
            [&](const typename Ops::MoveRangeOp& op) {
                include(std::min(op.src_index, op.dst_index), std::max(op.src_index, op.dst_index) + op.length - 1);
            },
            [&](const typename Ops::InsertRangeOp& op) {
                shift_up(op.index, op.count);
                include(op.index, op.index + op.count - 1);
            },
            [&](const typename Ops::EraseRangeOp& op) {
                shift_down(op.index, op.count);
                include(op.index, op.index);
            },
            [&](const typename Ops::EraseInsertOp& op) {
                const auto erased = operations.ErasedOf(op);
                const auto inserted = operations.InsertedOf(op);
                if (!erased.empty() && detail::IsInPlaceReplacement(erased, inserted)) {
                    include(erased.front().first, erased.back().first);
                    return;
                }
                for (auto it = erased.rbegin(); it != erased.rend(); ++it) {
                    shift_down(it->first, 1);
                    include(it->first, it->first);
                }
                for (const auto& [index, elem] : inserted) {
                    shift_up(index, 1);
                    include(index, index);
                }
            });
    }
    return range;
}

namespace detail {

template <class C>
concept SequenceContainerValue = nacre::util::StrongIdType<typename C::value_type> &&
                                 requires(const C c, const typename C::value_type e, const std::size_t i) {
                                     {
                                         c.GetOperations()
                                     } -> std::same_as<const SequenceOperations<typename C::value_type>&>;
                                     { c.GetPosition(e) } -> std::convertible_to<std::size_t>;
                                     { c.GetMaxElemCount() } -> std::convertible_to<std::size_t>;
                                     { c[i] } -> std::convertible_to<typename C::value_type>;
                                     { c.contains(e) } -> std::convertible_to<bool>;
                                     { c.size() } -> std::convertible_to<std::size_t>;
                                 };

}  // namespace detail

/** @brief 差分消費が可能な可変長の順序コンテナ (Sequence / PartitionSequence)。 */
template <class C>
concept SequenceContainer = detail::SequenceContainerValue<std::remove_cvref_t<C>>;

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_SEQUENCE_OP_H
