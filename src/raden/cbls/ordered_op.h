#ifndef RADEN_CBLS_ORDERED_OP_H
#define RADEN_CBLS_ORDERED_OP_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <span>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "raden/cbls/detail/recorded_operation_bytes.h"
#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/hash.h"
#include "raden/util/strong_id.h"

namespace raden::cbls {

template <raden::util::StrongIdType T>
struct MoveOp {
    T elem;
    std::size_t src_index;
    std::size_t dst_index;
    bool operator==(const MoveOp&) const noexcept = default;
};

template <raden::util::StrongIdType T>
struct InsertOp {
    T elem;
    std::size_t index;
    bool operator==(const InsertOp&) const noexcept = default;
};

template <raden::util::StrongIdType T>
struct EraseOp {
    T elem;
    std::size_t index;
    bool operator==(const EraseOp&) const noexcept = default;
};

template <raden::util::StrongIdType T>
struct SwapOp {
    T elem1;
    T elem2;
    std::size_t pos1;
    std::size_t pos2;
    bool operator==(const SwapOp&) const noexcept = default;
};

template <raden::util::StrongIdType T>
struct ReverseOp {
    std::size_t start;
    /** @brief 反転区間の終端で、この位置を含む */
    std::size_t end;
    bool operator==(const ReverseOp&) const noexcept = default;
};

template <raden::util::StrongIdType T>
struct MoveRangeOp {
    /** @brief セグメント先頭の要素 */
    T elem;
    /** @brief 移動元のセグメント先頭インデックス */
    std::size_t src_index;
    /** @brief 移動先のセグメント先頭インデックス */
    std::size_t dst_index;
    /** @brief 2 以上 */
    std::size_t length;
    bool operator==(const MoveRangeOp&) const noexcept = default;
};

/**
 * @brief 要素列 elems が挿入後に [index, index + count) を占める操作。
 * @note 要素ごとの InsertOp{elems[i], index + i} を i の昇順に適用したものと等価であり、要素単位に展開してよい。
 *   要素列は `SequenceOperations::ElemsOf` で読む。要素数は 2 以上 (1 件は InsertOp に正規化される)。
 */
template <raden::util::StrongIdType T>
struct InsertRangeOp {
    std::size_t index;
    /** @brief 要素列 (挿入後の並び順) の、操作ログの要素列バッファ上の開始位置 */
    std::size_t offset;
    std::size_t count;
    bool operator==(const InsertRangeOp&) const noexcept = default;
};

/**
 * @brief 削除前に [index, index + count) を占めていた要素列 elems を削除する操作。
 * @note 要素ごとの EraseOp{elems[i], index} を i の昇順に適用したものと等価であり、要素単位に展開してよい。
 *   要素列は `SequenceOperations::ElemsOf` で読む。要素数は 2 以上 (1 件は EraseOp に正規化される)。
 */
template <raden::util::StrongIdType T>
struct EraseRangeOp {
    std::size_t index;
    /** @brief 要素列 (削除前の並び順) の、操作ログの要素列バッファ上の開始位置 */
    std::size_t offset;
    std::size_t count;
    bool operator==(const EraseRangeOp&) const noexcept = default;
};

/**
 * @brief 散らばった位置の削除と挿入を 1 件にまとめた操作。
 * @note 削除列 erased の要素を旧位置の降順に EraseOp{elem, 旧位置} で削除し、続けて挿入列 inserted の要素を
 *   最終位置の昇順に InsertOp{elem, 最終位置} で挿入したものと等価であり、要素単位に展開してよい。
 *   逆操作は erased と inserted を入れ替えた EraseInsertOp。削除した要素を入れ直してもよい。
 *   2 つの列は `SequenceOperations::ErasedOf` / `InsertedOf` で読む。
 *   要素数の合計は 2 以上 (1 件は EraseOp / InsertOp に正規化される)。
 */
template <raden::util::StrongIdType T>
struct EraseInsertOp {
    /** @brief 削除列・挿入列を続けて並べた、操作ログの (位置, 要素) 列バッファ上の開始位置 */
    std::size_t offset;
    /** @brief 削除した (旧位置, 要素) の数。列は旧位置の昇順 */
    std::size_t erased_count;
    /** @brief 挿入した (最終位置, 要素) の数。列は最終位置の昇順 */
    std::size_t inserted_count;
    bool operator==(const EraseInsertOp&) const noexcept = default;
};

/** @brief 操作履歴が影響するインデックス範囲 (最終状態の座標系)。 */
struct AffectedIndexRange {
    /** @brief 操作がない場合は std::numeric_limits<std::size_t>::max() */
    std::size_t min_index;
    /** @brief 操作がない場合は 0 */
    std::size_t max_index;
    bool operator==(const AffectedIndexRange&) const noexcept = default;
};

namespace detail {

template <raden::util::StrongIdType T>
std::uint64_t HashOp(std::uint64_t h, const MoveOp<T>& op) {
    return raden::util::CombineHash(
        h, raden::util::HashUInt64(std::uint64_t{0}, raden::util::HashableValue(op.elem), op.src_index,
                                       op.dst_index));
}
template <raden::util::StrongIdType T>
std::uint64_t HashOp(std::uint64_t h, const InsertOp<T>& op) {
    return raden::util::CombineHash(
        h, raden::util::HashUInt64(std::uint64_t{1}, raden::util::HashableValue(op.elem), op.index));
}
template <raden::util::StrongIdType T>
std::uint64_t HashOp(std::uint64_t h, const EraseOp<T>& op) {
    return raden::util::CombineHash(
        h, raden::util::HashUInt64(std::uint64_t{2}, raden::util::HashableValue(op.elem), op.index));
}
template <raden::util::StrongIdType T>
std::uint64_t HashOp(std::uint64_t h, const SwapOp<T>& op) {
    const bool flip = op.pos1 > op.pos2;
    const T& low_elem = flip ? op.elem2 : op.elem1;
    const T& high_elem = flip ? op.elem1 : op.elem2;
    return raden::util::CombineHash(
        h, raden::util::HashUInt64(std::uint64_t{3}, raden::util::HashableValue(low_elem),
                                       raden::util::HashableValue(high_elem), std::min(op.pos1, op.pos2),
                                       std::max(op.pos1, op.pos2)));
}
template <raden::util::StrongIdType T>
std::uint64_t HashOp(std::uint64_t h, const ReverseOp<T>& op) {
    return raden::util::CombineHash(h, raden::util::HashUInt64(std::uint64_t{4}, op.start, op.end));
}
template <raden::util::StrongIdType T>
std::uint64_t HashOp(std::uint64_t h, const MoveRangeOp<T>& op) {
    return raden::util::CombineHash(
        h, raden::util::HashUInt64(std::uint64_t{5}, raden::util::HashableValue(op.elem), op.src_index,
                                       op.dst_index, op.length));
}
struct NoOpBuffers {
    void clear() noexcept {}
    bool operator==(const NoOpBuffers&) const noexcept = default;

    void AppendRecordTo(RecordedOperationBytes& out) const noexcept { (void)out; }

    void AssignFromRecord(RecordedOperationReader& reader) noexcept { (void)reader; }
};

template <raden::util::StrongIdType T>
struct OrderedOpBuffers {
    std::vector<T> elems;
    std::vector<std::pair<std::size_t, T>> placed;

    void clear() noexcept {
        elems.clear();
        placed.clear();
    }
    bool operator==(const OrderedOpBuffers&) const noexcept = default;

    void AppendRecordTo(RecordedOperationBytes& out) const {
        out.Append(elems.size());
        out.Append(placed.size());
        out.Append(std::span<const T>(elems));
        // std::pair は trivially copyable でないので、成分ごとに写す
        for (const auto& [index, elem] : placed) {
            out.Append(index);
            out.Append(elem);
        }
    }

    void AssignFromRecord(RecordedOperationReader& reader) {
        const auto elem_count = reader.Read<std::size_t>();
        const auto placed_count = reader.Read<std::size_t>();
        reader.ReadInto(elems, elem_count);
        placed.clear();
        for (std::size_t i = 0; i < placed_count; ++i) {
            const auto index = reader.Read<std::size_t>();
            const auto elem = reader.Read<T>();
            placed.emplace_back(index, elem);
        }
    }
};

template <raden::util::StrongIdType T>
std::uint64_t HashOp(std::uint64_t h, const InsertRangeOp<T>& op, const OrderedOpBuffers<T>& buffers) {
    const std::span<const T> elems(buffers.elems.data() + op.offset, op.count);
    return raden::util::CombineHash(
        h, raden::util::HashUInt64(std::uint64_t{6}, op.index, raden::util::ContentHash(elems).value));
}
template <raden::util::StrongIdType T>
std::uint64_t HashOp(std::uint64_t h, const EraseRangeOp<T>& op, const OrderedOpBuffers<T>& buffers) {
    const std::span<const T> elems(buffers.elems.data() + op.offset, op.count);
    return raden::util::CombineHash(
        h, raden::util::HashUInt64(std::uint64_t{7}, op.index, raden::util::ContentHash(elems).value));
}
template <raden::util::StrongIdType T>
std::uint64_t HashEraseInsert(std::uint64_t h, std::span<const std::pair<std::size_t, T>> erased,
                              std::span<const std::pair<std::size_t, T>> inserted) {
    std::uint64_t body = raden::util::HashUInt64(std::uint64_t{8}, erased.size(), inserted.size());
    for (const auto placed : {erased, inserted}) {
        for (const auto& [index, elem] : placed) {
            body = raden::util::CombineHash(
                body, raden::util::HashUInt64(index, raden::util::HashableValue(elem)));
        }
    }
    return raden::util::CombineHash(h, body);
}
template <raden::util::StrongIdType T>
std::uint64_t HashOp(std::uint64_t h, const EraseInsertOp<T>& op, const OrderedOpBuffers<T>& buffers) {
    const std::pair<std::size_t, T>* placed = buffers.placed.data() + op.offset;
    return HashEraseInsert<T>(h, {placed, op.erased_count}, {placed + op.erased_count, op.inserted_count});
}

template <class Op, class Buffers>
std::uint64_t HashOpIn(std::uint64_t h, const Op& op, const Buffers& buffers) {
    if constexpr (requires { HashOp(h, op); }) {
        return HashOp(h, op);
    } else {
        return HashOp(h, op, buffers);
    }
}

template <raden::util::StrongIdType T>
MoveOp<T> InverseOf(const MoveOp<T>& op) {
    return {op.elem, op.dst_index, op.src_index};
}
template <raden::util::StrongIdType T>
MoveRangeOp<T> InverseOf(const MoveRangeOp<T>& op) {
    return {op.elem, op.dst_index, op.src_index, op.length};
}
template <raden::util::StrongIdType T>
SwapOp<T> InverseOf(const SwapOp<T>& op) {
    return {op.elem2, op.elem1, op.pos1, op.pos2};
}
template <raden::util::StrongIdType T>
ReverseOp<T> InverseOf(const ReverseOp<T>& op) {
    return op;
}
template <raden::util::StrongIdType T>
EraseOp<T> InverseOf(const InsertOp<T>& op) {
    return {op.elem, op.index};
}
template <raden::util::StrongIdType T>
InsertOp<T> InverseOf(const EraseOp<T>& op) {
    return {op.elem, op.index};
}
template <raden::util::StrongIdType T>
EraseRangeOp<T> InverseOf(const InsertRangeOp<T>& op) {
    return {op.index, op.offset, op.count};
}
template <raden::util::StrongIdType T>
InsertRangeOp<T> InverseOf(const EraseRangeOp<T>& op) {
    return {op.index, op.offset, op.count};
}

template <class Op, class Buffers>
std::uint64_t HashInverseOp(std::uint64_t h, const Op& op, const Buffers& buffers) {
    return HashOpIn(h, InverseOf(op), buffers);
}
template <raden::util::StrongIdType T>
std::uint64_t HashInverseOp(std::uint64_t h, const EraseInsertOp<T>& op, const OrderedOpBuffers<T>& buffers) {
    const std::pair<std::size_t, T>* placed = buffers.placed.data() + op.offset;
    return HashEraseInsert<T>(h, {placed + op.erased_count, op.inserted_count}, {placed, op.erased_count});
}

template <class Buffers, class... OpTypes>
class OperationLog {
   public:
    using Operation = std::variant<OpTypes...>;

    OperationLog() = default;

    std::size_t size() const { return operations_.size(); }

    bool empty() const { return operations_.empty(); }

    const Operation& front() const noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            raden::util::CheckEmpty(operations_);
        }
        return operations_.front();
    }

    const Operation& back() const noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            raden::util::CheckEmpty(operations_);
        }
        return operations_.back();
    }

    const Operation& operator[](std::size_t i) const noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            raden::util::CheckInvalid(i, operations_.size());
        }
        return operations_[i];
    }

    bool operator==(const OperationLog& other) const noexcept = default;

    auto begin() const { return operations_.begin(); }

    auto end() const { return operations_.end(); }

    auto cbegin() const noexcept { return operations_.cbegin(); }

    auto cend() const noexcept { return operations_.cend(); }

    auto rbegin() const { return operations_.rbegin(); }

    auto rend() const { return operations_.rend(); }

    void clear() {
        operations_.clear();
        buffers_.clear();
    }

    std::size_t GetHash() const {
        std::uint64_t h = raden::util::HashUInt64(operations_.size());
        for (const auto& op : operations_) {
            h = std::visit([&](const auto& v) { return detail::HashOpIn(h, v, buffers_); }, op);
        }
        return static_cast<std::size_t>(h);
    }

    std::size_t GetInverseHash() const {
        std::uint64_t h = raden::util::HashUInt64(operations_.size());
        for (const auto& op : operations_ | std::views::reverse) {
            h = std::visit([&](const auto& v) { return detail::HashInverseOp(h, v, buffers_); }, op);
        }
        return static_cast<std::size_t>(h);
    }

    void AppendRecordTo(RecordedOperationBytes& out) const {
        static_assert(std::is_trivially_copyable_v<Operation>, "操作は表現のまま写せる型であること。");
        out.Append(operations_.size());
        out.Append(std::span<const Operation>(operations_));
        buffers_.AppendRecordTo(out);
    }

    void AssignFromRecord(std::span<const std::byte> record) {
        RecordedOperationReader reader(record);
        const auto operation_count = reader.Read<std::size_t>();
        reader.ReadInto(operations_, operation_count);
        buffers_.AssignFromRecord(reader);
        if constexpr (raden::kIsDebug) {
            if (!reader.AtEnd()) [[unlikely]] {
                throw raden::util::Exception("順序容器の操作の記録の末尾に余りがあります。");
            }
        }
    }

   protected:
    std::vector<Operation> operations_;
    Buffers buffers_;
};

}  // namespace detail

}  // namespace raden::cbls

#endif  // RADEN_CBLS_ORDERED_OP_H
