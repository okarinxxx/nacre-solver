#ifndef NACRE_CBLS_SET_OP_H
#define NACRE_CBLS_SET_OP_H

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <ranges>
#include <span>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "nacre/cbls/detail/op_log_buffer.h"
#include "nacre/cbls/detail/recorded_operation_bytes.h"
#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/func.h"
#include "nacre/util/hash.h"
#include "nacre/util/traits.h"
#include "nacre/util/variant_visitor.h"

namespace nacre::cbls {

/**
 * @brief 集合コンテナの操作履歴。
 */
template <nacre::util::StrongIdType T>
class SetOperations {
   public:
    struct InsertOp {
        T elem;
        bool operator==(const InsertOp&) const noexcept = default;
    };

    struct EraseOp {
        T elem;
        bool operator==(const EraseOp&) const noexcept = default;
    };

    /**
     * @brief 要素列の一括挿入操作。要素ごとの InsertOp を順に適用したものと等価。
     * @invariant 要素列は昇順・重複なしで、`ElemsOf` で読む。
     * @note 集合コンテナが記録する区間操作の要素数は 2 以上 (1 件は InsertOp で記録する)。
     */
    struct InsertRangeOp {
        std::size_t offset;
        std::size_t count;
        bool operator==(const InsertRangeOp&) const noexcept = default;
    };

    /**
     * @brief 要素列の一括削除操作。要素ごとの EraseOp を順に適用したものと等価。
     * @invariant 要素列は昇順・重複なしで、`ElemsOf` で読む。
     * @note 集合コンテナが記録する区間操作の要素数は 2 以上 (1 件は EraseOp で記録する)。
     */
    struct EraseRangeOp {
        std::size_t offset;
        std::size_t count;
        bool operator==(const EraseRangeOp&) const noexcept = default;
    };

    using Operation = std::variant<InsertOp, EraseOp, InsertRangeOp, EraseRangeOp>;

    SetOperations() = default;

    template <class Op>
        requires(std::same_as<Op, InsertOp> || std::same_as<Op, EraseOp>)
    void push_back(const Op& operation) {
        operations_.push_back(operation);
    }

    void EmplaceInsert(const T& elem) { operations_.emplace_back(std::in_place_type<InsertOp>, elem); }

    void EmplaceErase(const T& elem) { operations_.emplace_back(std::in_place_type<EraseOp>, elem); }

    /**
     * @brief InsertRange 操作を構築して追加する。
     * @param elems 順不同・重複なし。本ログの要素列を指していてもよい。
     * @return 記録した要素列 (昇順)。本ログへの追記・clear で失効する。
     * @complexity O(k log k)。k = |elems|。
     */
    std::span<const T> EmplaceInsertRange(std::span<const T> elems) {
        const std::size_t offset = AppendSorted(elems);
        operations_.emplace_back(std::in_place_type<InsertRangeOp>, offset, elems.size());
        return {elems_.data() + offset, elems.size()};
    }

    /**
     * @brief EraseRange 操作を構築して追加する。
     * @param elems 順不同・重複なし。本ログの要素列を指していてもよい。
     * @return 記録した要素列 (昇順)。本ログへの追記・clear で失効する。
     * @complexity O(k log k)。k = |elems|。
     */
    std::span<const T> EmplaceEraseRange(std::span<const T> elems) {
        const std::size_t offset = AppendSorted(elems);
        operations_.emplace_back(std::in_place_type<EraseRangeOp>, offset, elems.size());
        return {elems_.data() + offset, elems.size()};
    }

    /**
     * @brief 正準形 (昇順・重複なし) の要素列で EraseRange 操作を構築して追加する。整列し直さない。
     * @param elems 本ログの要素列を指していてもよい。
     * @return 記録した要素列。本ログへの追記・clear で失効する。
     * @throws nacre::util::Exception (Debug 限定) elems が昇順・重複なしでない場合。
     * @complexity O(k)。k = |elems|。
     */
    std::span<const T> EmplaceEraseCanonicalRange(std::span<const T> elems) {
        if constexpr (nacre::kIsDebug) {
            if (!std::ranges::is_sorted(elems, std::less_equal<>{})) [[unlikely]] {
                throw nacre::util::Exception(
                    "集合の区間操作の記録において、要素列が昇順・重複なしではありません。");
            }
        }
        const std::size_t offset = detail::AppendToOpBuffer(elems_, elems);
        operations_.emplace_back(std::in_place_type<EraseRangeOp>, offset, elems.size());
        return {elems_.data() + offset, elems.size()};
    }

    /**
     * @brief 区間操作の要素列を返す。
     * @param op 本ログの操作。
     * @return 挿入した要素列 (昇順)。本ログへの追記・clear で失効する。
     * @throws nacre::util::Exception (Debug 限定) op の要素列が本ログのバッファに収まらない場合
     *         (他のログの操作・clear の前の操作)。
     */
    std::span<const T> ElemsOf(const InsertRangeOp& op) const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) detail::CheckOpBufferRange(op.offset, op.count, elems_.size());
        return {elems_.data() + op.offset, op.count};
    }

    /**
     * @brief 区間操作の要素列を返す。
     * @param op 本ログの操作。
     * @return 削除した要素列 (昇順)。本ログへの追記・clear で失効する。
     * @throws nacre::util::Exception (Debug 限定) op の要素列が本ログのバッファに収まらない場合
     *         (他のログの操作・clear の前の操作)。
     */
    std::span<const T> ElemsOf(const EraseRangeOp& op) const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) detail::CheckOpBufferRange(op.offset, op.count, elems_.size());
        return {elems_.data() + op.offset, op.count};
    }

    std::size_t size() const { return operations_.size(); }

    bool empty() const { return operations_.empty(); }

    /**
     * @brief 先頭の操作を返す。
     * @throws nacre::util::Exception Debug ビルドのみ。操作列が空の場合。
     */
    const Operation& front() const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            nacre::util::CheckEmpty(operations_);
        }
        return operations_.front();
    }

    /**
     * @brief 末尾の操作を返す。
     * @throws nacre::util::Exception Debug ビルドのみ。操作列が空の場合。
     */
    const Operation& back() const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            nacre::util::CheckEmpty(operations_);
        }
        return operations_.back();
    }

    /**
     * @brief 指定位置の操作を返す。
     * @throws nacre::util::Exception Debug ビルドのみ。i が範囲外の場合。
     */
    const Operation& operator[](std::size_t i) const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            nacre::util::CheckInvalid(i, operations_.size());
        }
        return operations_[i];
    }

    bool operator==(const SetOperations<T>& other) const noexcept = default;

    auto begin() const { return operations_.begin(); }

    auto end() const { return operations_.end(); }

    auto cbegin() const noexcept { return operations_.cbegin(); }

    auto cend() const noexcept { return operations_.cend(); }

    auto rbegin() const { return operations_.rbegin(); }

    auto rend() const { return operations_.rend(); }

    void clear() {
        operations_.clear();
        elems_.clear();
    }

    /**
     * @brief 操作列のハッシュ値を返す。
     * @return 操作の種別と要素・順序に依存する値。
     * @complexity O(操作数 + 区間操作の要素数)。
     */
    std::size_t GetHash() const {
        std::uint64_t h = nacre::util::HashUInt64(operations_.size());
        for (const auto& op : operations_) h = HashOp(h, op);
        return static_cast<std::size_t>(h);
    }

    /**
     * @brief 操作列を取り消す逆の操作列のハッシュ値を返す。
     * @return 操作列を逆順に並べ、各操作を逆の操作 (Insert と Erase、InsertRange と EraseRange を互いに) に
     *         置き換えた操作列の `GetHash` に等しい値。
     * @complexity O(操作数 + 区間操作の要素数)。
     * @note アロケーションを伴わない。
     */
    std::size_t GetInverseHash() const {
        std::uint64_t h = nacre::util::HashUInt64(operations_.size());
        for (const auto& op : operations_ | std::views::reverse) h = HashOp(h, InverseOf(op));
        return static_cast<std::size_t>(h);
    }

    /**
     * @brief 操作列を、記録のバイト列の末尾へ写す。
     * @complexity O(操作数 + 区間操作の要素数)。
     */
    void AppendRecordTo(detail::RecordedOperationBytes& out) const {
        static_assert(std::is_trivially_copyable_v<Operation>, "操作は表現のまま写せる型であること。");
        out.Append(operations_.size());
        out.Append(elems_.size());
        out.Append(std::span<const Operation>(operations_));
        out.Append(std::span<const T>(elems_));
    }

    /**
     * @brief `AppendRecordTo` が写した 1 件分のバイト列から操作列を読み戻し、自身を置き換える。
     * @post 自身は写した時点の操作列と等しい (operator== が true)。
     * @throws nacre::util::Exception (Debug 限定) record が `AppendRecordTo` の 1 件分の形でない場合。
     *         末尾が欠ける場合と、末尾に余りがある場合。
     * @complexity O(操作数 + 区間操作の要素数)。
     * @note 自身の容量が足りるあいだはアロケーションを伴わない。
     */
    void AssignFromRecord(std::span<const std::byte> record) {
        detail::RecordedOperationReader reader(record);
        const auto operation_count = reader.Read<std::size_t>();
        const auto elem_count = reader.Read<std::size_t>();
        reader.ReadInto(operations_, operation_count);
        reader.ReadInto(elems_, elem_count);
        if constexpr (nacre::kIsDebug) {
            if (!reader.AtEnd()) [[unlikely]] {
                throw nacre::util::Exception("集合の操作の記録の末尾に余りがあります。");
            }
        }
    }

   private:
    std::uint64_t HashOp(std::uint64_t h, const Operation& op) const {
        return nacre::util::VisitVariant(
            op,
            [&](const InsertOp& o) {
                return nacre::util::CombineHash(
                    h, nacre::util::HashUInt64(std::uint64_t{0}, nacre::util::HashableValue(o.elem)));
            },
            [&](const EraseOp& o) {
                return nacre::util::CombineHash(
                    h, nacre::util::HashUInt64(std::uint64_t{1}, nacre::util::HashableValue(o.elem)));
            },
            [&](const InsertRangeOp& o) {
                return nacre::util::CombineHash(
                    h, nacre::util::HashUInt64(std::uint64_t{2}, nacre::util::ContentHash(ElemsOf(o)).value));
            },
            [&](const EraseRangeOp& o) {
                return nacre::util::CombineHash(
                    h, nacre::util::HashUInt64(std::uint64_t{3}, nacre::util::ContentHash(ElemsOf(o)).value));
            });
    }

    static Operation InverseOf(const Operation& op) {
        return nacre::util::VisitVariant(
            op, [](const InsertOp& o) -> Operation { return EraseOp{o.elem}; },
            [](const EraseOp& o) -> Operation { return InsertOp{o.elem}; },
            [](const InsertRangeOp& o) -> Operation { return EraseRangeOp{o.offset, o.count}; },
            [](const EraseRangeOp& o) -> Operation { return InsertRangeOp{o.offset, o.count}; });
    }

    std::size_t AppendSorted(std::span<const T> elems) {
        const std::size_t offset = detail::AppendToOpBuffer(elems_, elems);
        std::sort(elems_.begin() + static_cast<std::ptrdiff_t>(offset), elems_.end());
        return offset;
    }

    std::vector<Operation> operations_;
    std::vector<T> elems_;
};

/**
 * @brief SetOperations による差分消費が可能な集合コンテナ (Set / PartitionSet) を表す concept。
 */
template <class S>
concept SetContainer =
    nacre::util::StrongIdType<typename S::value_type> && requires(const S s, const typename S::value_type e) {
        { s.contains(e) } -> std::convertible_to<bool>;
        { s.size() } -> std::convertible_to<std::size_t>;
        { s.empty() } -> std::convertible_to<bool>;
        { s.GetOperations() } -> std::same_as<const SetOperations<typename S::value_type>&>;
        { s.begin() };
        { s.end() };
    };

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_SET_OP_H
