#ifndef RADEN_CBLS_SEQUENCE_H
#define RADEN_CBLS_SEQUENCE_H

#include <algorithm>
#include <limits>
#include <ostream>
#include <ranges>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "raden/cbls/detail/history_var_impl.h"
#include "raden/cbls/detail/ordered_history_storage.h"
#include "raden/cbls/key_space.h"
#include "raden/cbls/ordered_op.h"
#include "raden/cbls/sequence_op.h"
#include "raden/cbls/var.h"
#include "raden/cbls/var_accessor.h"
#include "raden/cbls/var_impl.h"
#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/func.h"
#include "raden/util/hash.h"
#include "raden/util/id_vector.h"
#include "raden/util/random.h"
#include "raden/util/traits.h"
#include "raden/util/variant_visitor.h"

namespace raden {
namespace testing {
class TestAccessor;
}
namespace cbls {

template <raden::util::StrongIdType T, class Storage = detail::OrderedStorage<T>>
class Sequence;

/**
 * @brief 記憶域を塊の列にした Sequence。
 * @complexity 1 要素の挿入・削除・移動と要素の位置は O(B + log(n / B))、添字は O(log(n / B)) (B は塊の大きさの上限)。
 *             想定規模は列の長さ n = 10³〜10⁶ (典型 10⁴)。
 */
template <class T>
using ChunkedSequence = Sequence<T, detail::ChunkedOrderedStorage<T>>;

namespace detail {

template <class T>
using DefaultSequence = Sequence<T>;

template <class C>
struct OrderedStorageOf;
template <class T, class S>
struct OrderedStorageOf<Sequence<T, S>> {
    using type = S;
};

}  // namespace detail

/**
 * @brief 操作履歴付きの順列コンテナ。
 * @note 列間の関係に制約はない (要素の多重所属可)。
 * @complexity 既定の記憶域では要素の位置の逆引きは O(1)。想定規模は列の長さ n = 1〜10⁴ (典型 10²〜10³)。
 */
template <raden::util::StrongIdType T, class Storage>
class Sequence : private detail::OrderedHistoryStorage<T, SequenceOperations<T>, Storage> {
    using Base = detail::OrderedHistoryStorage<T, SequenceOperations<T>, Storage>;

   public:
    using value_type = T;

    /** @brief 不在の要素に GetPosition が返す位置。 */
    static constexpr std::size_t kInvalidPos = Base::kInvalidPos;

    Sequence() = default;

    /**
     * @brief キー空間と初期データから構築する。
     * @param data キー空間の部分列でよい。
     * @throws raden::util::Exception data 内の要素がキー空間に属さない場合。
     * @throws raden::util::Exception data 内に重複要素がある場合。
     * @throws raden::util::Exception key_space.size() が記憶域の上限 (連続の記憶域は 2³² − 2、塊の列の記憶域は
     *         2³² − 3) を超える場合。
     */
    Sequence(const KeySpace<T>& key_space, const std::vector<T>& data) : Base(key_space, data) {}

    /**
     * @brief キー空間の全要素を昇順に並べた順列を構築する。
     * @post size() == key_space.size()。位置 i にキー空間の i 番目の要素が並ぶ。
     * @throws raden::util::Exception key_space.size() が記憶域の上限 (連続の記憶域は 2³² − 2、塊の列の記憶域は
     *         2³² − 3) を超える場合。
     */
    explicit Sequence(const KeySpace<T>& key_space) : Base(key_space) {}

    /** @brief コピーは独立した値であり、巻き戻し義務 (Rollback 対象であること) は引き継がない。 */
    Sequence(const Sequence& other) = default;

    /**
     * @brief ムーブ構築。
     * @throws raden::util::Exception other が巻き戻し義務を負っている場合。
     */
    Sequence(Sequence&& other) = default;

    /**
     * @brief コピー代入。
     * @throws raden::util::Exception 巻き戻し義務を負っている場合。
     * @note Release でも検査する。
     */
    Sequence& operator=(const Sequence& other) = default;

    ~Sequence() = default;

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

    using Base::Erase;
    using Base::EraseInsert;
    using Base::EraseRange;
    using Base::Insert;
    using Base::InsertRange;
    using Base::Move;
    using Base::MoveRange;
    using Base::Reverse;
    using Base::Swap;

    friend std::ostream& operator<<(std::ostream& os, const Sequence& obj) {
        for (const auto& i : obj) {
            os << "[" << i << "]";
        }
        return os;
    }

    /**
     * @brief 等値比較演算子。
     * @note 比較対象は最大要素数と順列データのみ (未コミットの操作履歴は含まない)。
     */
    bool operator==(const Sequence& other) const noexcept { return Base::operator==(other); }
    friend bool CustomNearEqual(std::type_identity<Sequence>, const Sequence& a, const Sequence& b) { return a == b; }

   private:
    friend class detail::HistoryVarImpl<VarImpl<Sequence>, Sequence, detail::OperationRecording::kSupported>;
    friend class ::raden::testing::TestAccessor;

    Sequence& Assign(const Sequence& other) {
        Base::AssignStorage(other);
        return *this;
    }

    Sequence(const Sequence& other, const std::size_t key_count) : Sequence(other) { AlignElemBound(key_count); }

    void AlignElemBound(const std::size_t element_count) { Base::AlignElemBound(element_count); }
};

template <class T, class S>
class VarImpl<Sequence<T, S>>
    : public detail::HistoryVarImpl<VarImpl<Sequence<T, S>>, Sequence<T, S>, detail::OperationRecording::kSupported> {
    using Base =
        detail::HistoryVarImpl<VarImpl<Sequence<T, S>>, Sequence<T, S>, detail::OperationRecording::kSupported>;

   public:
    VarImpl() = default;

    explicit VarImpl(const Sequence<T, S>& value) : Base(value) {}

    VarImpl(const Sequence<T, S>& value, const std::size_t key_count) : Base(value, key_count) {}
};

namespace detail {
template <class T, class S>
inline constexpr bool kHasElemBound<Sequence<T, S>> = true;
}  // namespace detail

template <class T, class S>
struct VarAccessorCapability<Sequence<T, S>> {
    static constexpr bool kSettable = false;
    static constexpr bool kHasPrev = false;
    static constexpr bool kHasChanged = false;
    static constexpr bool kMutable = true;
};

}  // namespace cbls

}  // namespace raden

#endif  // RADEN_CBLS_SEQUENCE_H