#ifndef RADEN_CBLS_DETAIL_ORDERED_HISTORY_STORAGE_H
#define RADEN_CBLS_DETAIL_ORDERED_HISTORY_STORAGE_H

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include "raden/cbls/detail/chunked_ordered_storage.h"
#include "raden/cbls/detail/ordered_storage.h"
#include "raden/cbls/key_space.h"
#include "raden/cbls/ordered_op.h"
#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/strong_id.h"
#include "raden/util/traits.h"
#include "raden/util/variant_visitor.h"

namespace raden {
namespace testing {
class TestAccessor;
}
namespace cbls::detail {
template <raden::util::StrongIdType T, class Ops, class Storage = OrderedStorage<T>>
class OrderedHistoryStorage : private Storage {
    using Base = Storage;

   public:
    static constexpr std::size_t kInvalidPos = Base::kInvalidPos;

    static constexpr bool kChangesMembership = requires { typename Ops::InsertOp; };

    using Base::back;
    using Base::begin;
    using Base::cbegin;
    using Base::cend;
    using Base::contains;
    using Base::empty;
    using Base::end;
    using Base::front;
    using Base::GetMaxElemCount;
    using Base::GetPosition;
    using Base::IteratorAt;
    using Base::rbegin;
    using Base::rend;
    using Base::size;
    using Base::operator[];

    const Ops& GetOperations() const { return operations_; }

    bool operator==(const OrderedHistoryStorage& other) const noexcept {
        return static_cast<const Base&>(*this) == static_cast<const Base&>(other);
    }

   protected:
    OrderedHistoryStorage() = default;

    explicit OrderedHistoryStorage(const std::vector<T>& data)
        requires(!kChangesMembership)
        : Base(data.size(), data) {}

    OrderedHistoryStorage(const KeySpace<T>& key_space, const std::vector<T>& data) : Base(key_space, data) {}

    explicit OrderedHistoryStorage(const KeySpace<T>& key_space) : Base(key_space) {}

    OrderedHistoryStorage(const OrderedHistoryStorage& other) : Base(other), operations_(other.operations_) {}

    OrderedHistoryStorage(OrderedHistoryStorage&& other)
        : Base(std::move(CheckMovable(other))), operations_(std::move(other.operations_)) {}

    ~OrderedHistoryStorage() = default;

    OrderedHistoryStorage& operator=(const OrderedHistoryStorage& other) {
        if (in_transaction_) [[unlikely]] {
            throw raden::util::Exception(
                "巻き戻し義務を負う値へは丸ごと代入できません。"
                "全構築で値全体を作り直す場合は VarAccessor::RebuildValue を使用してください。");
        }
        AssignStorage(other);
        operations_ = other.operations_;
        return *this;
    }

    void AssignStorage(const OrderedHistoryStorage& other) {
        Base::operator=(other);
        operations_.clear();
    }

    void Move(std::size_t src, std::size_t dst) { Base::Move(src, dst, Recorder{operations_}); }

    void MoveRange(std::size_t src, std::size_t len, std::size_t dst) {
        Base::MoveRange(src, len, dst, Recorder{operations_});
    }

    void Swap(std::size_t pos1, std::size_t pos2) { Base::Swap(pos1, pos2, Recorder{operations_}); }

    void Reverse(std::size_t start, std::size_t end) { Base::Reverse(start, end, Recorder{operations_}); }

    void Insert(std::size_t index, const T elem)
        requires kChangesMembership
    {
        Base::Insert(index, elem, Recorder{operations_});
    }

    void Erase(const T elem)
        requires kChangesMembership
    {
        Base::Erase(elem, Recorder{operations_});
    }

    void InsertRange(std::size_t index, std::span<const T> elems)
        requires kChangesMembership
    {
        Base::InsertRange(index, elems.begin(), elems.end(), Recorder{operations_});
    }

    template <std::forward_iterator It>
    void InsertRangeFrom(std::size_t index, It first, It last)
        requires kChangesMembership
    {
        Base::InsertRange(index, first, last, Recorder{operations_});
    }

    void EraseRange(std::size_t index, std::size_t length)
        requires kChangesMembership
    {
        Base::EraseRange(index, length, Recorder{operations_});
    }

    void EraseInsert(std::span<const std::pair<std::size_t, T>> erased,
                     std::span<const std::pair<std::size_t, T>> inserted)
        requires kChangesMembership
    {
        Base::EraseInsert(erased, inserted, Recorder{operations_});
    }

    void BeginTransaction() {
        operations_.clear();
        in_transaction_ = true;
    }

    void ApplyOperations(const Ops& operations_plan) {
        if constexpr (raden::kIsDebug) {
            if (&operations_plan == &operations_) [[unlikely]] {
                throw raden::util::Exception("ApplyOperations に自身の操作履歴は渡せません。");
            }
        }
        for (const auto& operation : operations_plan) {
            raden::util::VisitVariant(operation, [&]<class Op>(const Op& op) {
                if constexpr (std::same_as<Op, MoveOp<T>>) {
                    Move(op.src_index, op.dst_index);
                } else if constexpr (std::same_as<Op, SwapOp<T>>) {
                    Swap(op.pos1, op.pos2);
                } else if constexpr (std::same_as<Op, ReverseOp<T>>) {
                    Reverse(op.start, op.end);
                } else if constexpr (std::same_as<Op, MoveRangeOp<T>>) {
                    MoveRange(op.src_index, op.length, op.dst_index);
                } else if constexpr (kChangesMembership) {
                    if constexpr (std::same_as<Op, InsertOp<T>>) {
                        Insert(op.index, op.elem);
                    } else if constexpr (std::same_as<Op, EraseOp<T>>) {
                        Erase(op.elem);
                    } else if constexpr (std::same_as<Op, InsertRangeOp<T>>) {
                        InsertRange(op.index, operations_plan.ElemsOf(op));
                    } else if constexpr (std::same_as<Op, EraseRangeOp<T>>) {
                        if constexpr (raden::kIsDebug) {
                            const auto elems = operations_plan.ElemsOf(op);
                            const bool matches = op.index + op.count <= this->size() &&
                                                 std::equal(elems.begin(), elems.end(), this->IteratorAt(op.index));
                            if (!matches) [[unlikely]] {
                                throw raden::util::Exception(
                                    "順列区間削除の再現において、区間の要素列が記録と一致しません。");
                            }
                        }
                        EraseRange(op.index, op.count);
                    } else if constexpr (std::same_as<Op, EraseInsertOp<T>>) {
                        EraseInsert(operations_plan.ErasedOf(op), operations_plan.InsertedOf(op));
                    } else {
                        static_assert(raden::util::AlwaysFalseV<Op>, "未対応の操作型です。");
                    }
                } else {
                    static_assert(raden::util::AlwaysFalseV<Op>, "未対応の操作型です。");
                }
            });
        }
    }

    void Commit() {
        operations_.clear();
        in_transaction_ = false;
    }

    void Rollback() {
        if (!in_transaction_) return;

        for (const auto& operation : operations_ | std::views::reverse) {
            raden::util::VisitVariant(operation, [&]<class Op>(const Op& op) {
                if constexpr (std::same_as<Op, MoveOp<T>>) {
                    Base::Move(op.dst_index, op.src_index, NoRecorder{});
                } else if constexpr (std::same_as<Op, SwapOp<T>>) {
                    Base::Swap(op.pos1, op.pos2, NoRecorder{});
                } else if constexpr (std::same_as<Op, ReverseOp<T>>) {
                    Base::Reverse(op.start, op.end, NoRecorder{});
                } else if constexpr (std::same_as<Op, MoveRangeOp<T>>) {
                    Base::MoveRange(op.dst_index, op.length, op.src_index, NoRecorder{});
                } else if constexpr (kChangesMembership) {
                    if constexpr (std::same_as<Op, InsertOp<T>>) {
                        Base::Erase(op.elem, NoRecorder{});
                    } else if constexpr (std::same_as<Op, EraseOp<T>>) {
                        Base::Insert(op.index, op.elem, NoRecorder{});
                    } else if constexpr (std::same_as<Op, InsertRangeOp<T>>) {
                        Base::EraseRange(op.index, op.count, NoRecorder{});
                    } else if constexpr (std::same_as<Op, EraseRangeOp<T>>) {
                        const auto elems = operations_.ElemsOf(op);
                        Base::InsertRange(op.index, elems.begin(), elems.end(), NoRecorder{});
                    } else if constexpr (std::same_as<Op, EraseInsertOp<T>>) {
                        Base::EraseInsert(operations_.InsertedOf(op), operations_.ErasedOf(op), NoRecorder{});
                    } else {
                        static_assert(raden::util::AlwaysFalseV<Op>, "未対応の操作型です。");
                    }
                } else {
                    static_assert(raden::util::AlwaysFalseV<Op>, "未対応の操作型です。");
                }
            });
        }

        operations_.clear();
        in_transaction_ = false;
    }

   protected:
    void AlignElemBound(const std::size_t element_count) { Base::AlignElemBound(element_count); }

   private:
    friend class ::raden::testing::TestAccessor;

    static Base& CheckMovable(OrderedHistoryStorage& other) {
        if (other.in_transaction_) [[unlikely]] {
            throw raden::util::Exception(
                "巻き戻し義務を負う値からはムーブできません。"
                "値を取り出す場合はコピーしてください。");
        }
        return other;
    }

    struct Recorder {
        Ops& ops;
        void Move(const T& elem, std::size_t src, std::size_t dst) const { ops.EmplaceMove(elem, src, dst); }
        void MoveRange(const T& elem, std::size_t src, std::size_t dst, std::size_t length) const {
            ops.EmplaceMoveRange(elem, src, dst, length);
        }
        void Swap(const T& elem1, const T& elem2, std::size_t pos1, std::size_t pos2) const {
            ops.EmplaceSwap(elem1, elem2, pos1, pos2);
        }
        void Reverse(std::size_t start, std::size_t end) const { ops.EmplaceReverse(start, end); }
        void Insert(const T& elem, std::size_t index) const { ops.EmplaceInsert(elem, index); }
        void Erase(const T& elem, std::size_t index) const { ops.EmplaceErase(elem, index); }
        template <class It>
        void InsertRange(std::size_t index, It first, It last) const {
            ops.EmplaceInsertRange(index, std::span<const T>(first, last));
        }
        template <class It>
        void EraseRange(std::size_t index, It first, It last) const {
            ops.EmplaceEraseRange(index, std::span<const T>(first, last));
        }
        void EraseInsert(std::span<const std::pair<std::size_t, T>> erased,
                         std::span<const std::pair<std::size_t, T>> inserted) const {
            ops.EmplaceEraseInsert(erased, inserted);
        }
    };

    Ops operations_;
    bool in_transaction_ = false;
};
}  // namespace cbls::detail
}  // namespace raden

#endif  // RADEN_CBLS_DETAIL_ORDERED_HISTORY_STORAGE_H
