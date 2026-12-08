#ifndef NACRE_CBLS_DETAIL_SET_HISTORY_STORAGE_H
#define NACRE_CBLS_DETAIL_SET_HISTORY_STORAGE_H

#include <cstddef>
#include <limits>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/cbls/detail/set_storage.h"
#include "nacre/cbls/set_op.h"
#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/traits.h"
#include "nacre/util/variant_visitor.h"

namespace nacre {
namespace testing {
class TestAccessor;
}
namespace cbls::detail {
template <nacre::util::StrongIdType T, class Storage = SetStorage<T>>
class SetHistoryStorage : private Storage {
    using Base = Storage;

   public:
    using Base::back;
    using Base::begin;
    using Base::cbegin;
    using Base::cend;
    using Base::contains;
    using Base::empty;
    using Base::end;
    using Base::front;
    using Base::IteratorAt;
    using Base::NthAbsent;
    using Base::Rank;
    using Base::rbegin;
    using Base::rend;
    using Base::size;
    using Base::operator[];

    const SetOperations<T>& GetOperations() const { return operations_; }

    bool operator==(const SetHistoryStorage& other) const noexcept {
        return static_cast<const Base&>(*this) == static_cast<const Base&>(other);
    }

   protected:
    SetHistoryStorage() = default;

    explicit SetHistoryStorage(const std::vector<T>& data) : Base(data) {}

    SetHistoryStorage(const std::vector<T>& data, const std::size_t key_count)
        : Base(data), elem_bound_(ElemBoundOf(key_count)) {
        ThrowIfAnyBeyondElemBound(*this);
    }

    SetHistoryStorage(const SetHistoryStorage& other, const std::size_t key_count)
        : Base(other), operations_(other.operations_), elem_bound_(ElemBoundOf(key_count)) {
        ThrowIfAnyBeyondElemBound(*this);
    }

    SetHistoryStorage(const SetHistoryStorage& other)
        : Base(other), operations_(other.operations_), elem_bound_(other.elem_bound_) {}

    SetHistoryStorage(SetHistoryStorage&& other)
        : Base(std::move(CheckMovable(other))),
          operations_(std::move(other.operations_)),
          elem_bound_(other.elem_bound_) {}

    ~SetHistoryStorage() = default;

    SetHistoryStorage& operator=(const SetHistoryStorage& other) {
        if (in_transaction_) [[unlikely]] {
            throw nacre::util::Exception(
                "巻き戻し義務を負う値へは丸ごと代入できません。"
                "全構築で値全体を作り直す場合は VarAccessor::RebuildValue を使用してください。");
        }
        AssignStorage(other);
        operations_ = other.operations_;
        return *this;
    }

    void AssignStorage(const SetHistoryStorage& other) {
        if constexpr (nacre::kIsDebug) {
            if (!(other.elem_bound_.value <= elem_bound_.value)) ThrowIfAnyBeyondElemBound(other);
        }
        static_cast<Base&>(*this) = static_cast<const Base&>(other);
        operations_.clear();
    }

    void Insert(const T elem) {
        ThrowIfBeyondElemBound(elem);
        Base::InsertElem(elem);
        operations_.EmplaceInsert(elem);
    }

    void Erase(const T elem) {
        Base::EraseElem(elem);
        operations_.EmplaceErase(elem);
    }

    std::span<const T> InsertRange(std::span<const T> elems) {
        if (elems.size() <= 1) {
            if (!elems.empty()) Insert(elems.front());
            return elems;
        }
        if constexpr (nacre::kIsDebug) {
            for (const T& elem : elems) ThrowIfBeyondElemBound(elem);
        }
        const std::span<const T> recorded = operations_.EmplaceInsertRange(elems);
        Base::InsertSortedRange(recorded);
        return recorded;
    }

    void EraseRange(std::span<const T> elems) {
        if (elems.size() <= 1) {
            if (!elems.empty()) Erase(elems.front());
            return;
        }
        Base::EraseSortedRange(operations_.EmplaceEraseRange(elems));
    }

    void EraseCanonicalRange(std::span<const T> elems) {
        if (elems.size() <= 1) {
            if (!elems.empty()) Erase(elems.front());
            return;
        }
        Base::EraseSortedRange(operations_.EmplaceEraseCanonicalRange(elems));
    }

    void BeginTransaction() {
        operations_.clear();
        in_transaction_ = true;
    }

    void ApplyOperations(const SetOperations<T>& operations_plan) {
        using Ops = SetOperations<T>;
        if constexpr (nacre::kIsDebug) {
            if (&operations_plan == &operations_) [[unlikely]] {
                throw nacre::util::Exception("ApplyOperations に自身の操作履歴は渡せません。");
            }
        }
        for (const auto& operation : operations_plan) {
            nacre::util::VisitVariant(
                operation, [&](const typename Ops::InsertOp& op) { Insert(op.elem); },
                [&](const typename Ops::EraseOp& op) { Erase(op.elem); },
                [&](const typename Ops::InsertRangeOp& op) { InsertRange(operations_plan.ElemsOf(op)); },
                [&](const typename Ops::EraseRangeOp& op) { EraseRange(operations_plan.ElemsOf(op)); });
        }
    }

    void Commit() {
        operations_.clear();
        in_transaction_ = false;
    }

    void Rollback() {
        if (!in_transaction_) return;

        using Ops = SetOperations<T>;
        for (const auto& operation : operations_ | std::views::reverse) {
            nacre::util::VisitVariant(
                operation, [&](const typename Ops::InsertOp& op) { Base::EraseElem(op.elem); },
                [&](const typename Ops::EraseOp& op) { Base::InsertElem(op.elem); },
                [&](const typename Ops::InsertRangeOp& op) { Base::EraseSortedRange(operations_.ElemsOf(op)); },
                [&](const typename Ops::EraseRangeOp& op) { Base::InsertSortedRange(operations_.ElemsOf(op)); });
        }

        operations_.clear();
        in_transaction_ = false;
    }

   private:
    friend class ::nacre::testing::TestAccessor;

    struct DebugElemBound {
        std::size_t value = std::numeric_limits<std::size_t>::max();
    };
    struct NoElemBound {};
    using ElemBound = std::conditional_t<nacre::kIsDebug, DebugElemBound, NoElemBound>;

    static ElemBound ElemBoundOf([[maybe_unused]] const std::size_t key_count) noexcept {
        if constexpr (nacre::kIsDebug) {
            return {key_count};
        } else {
            return {};
        }
    }

    void ThrowIfAnyBeyondElemBound([[maybe_unused]] const SetHistoryStorage& elems) const {
        if constexpr (nacre::kIsDebug) {
            for (const T& elem : elems) ThrowIfBeyondElemBound(elem, "構築か代入");
        }
    }

    void ThrowIfBeyondElemBound([[maybe_unused]] const T& elem,
                                [[maybe_unused]] const std::string_view operation = "挿入") const {
        if constexpr (nacre::kIsDebug) {
            if (!(elem.ToIndex() < elem_bound_.value)) [[unlikely]] {
                throw nacre::util::Exception("集合の" + std::string(operation) +
                                                 "において、要素が要素の上限 (キー空間の大きさ) 以上です。elem = " +
                                                 elem.ToString() + " 上限 = " + std::to_string(elem_bound_.value));
            }
        }
    }

    static SetHistoryStorage& CheckMovable(SetHistoryStorage& other) {
        if (other.in_transaction_) [[unlikely]] {
            throw nacre::util::Exception(
                "巻き戻し義務を負う値からはムーブできません。"
                "値を取り出す場合はコピーしてください。");
        }
        return other;
    }

    SetOperations<T> operations_;
    bool in_transaction_ = false;
    // MSVC は ABI の互換のため標準の [[no_unique_address]] を無視するので、MSVC の属性を使う
#if defined(_MSC_VER)
    [[msvc::no_unique_address]] ElemBound elem_bound_{};
#else
    [[no_unique_address]] ElemBound elem_bound_{};
#endif
};

struct SetContainerAccess {
    template <class C>
    static std::size_t NthAbsent(const C& set, const std::size_t rank) noexcept {
        return static_cast<const typename C::Base&>(set).NthAbsent(rank);
    }
};
}  // namespace cbls::detail
}  // namespace nacre

#endif  // NACRE_CBLS_DETAIL_SET_HISTORY_STORAGE_H
