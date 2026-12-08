#ifndef NACRE_CBLS_SET_H
#define NACRE_CBLS_SET_H

#include <ostream>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/cbls/detail/bitmap_set_storage.h"
#include "nacre/cbls/detail/history_var_impl.h"
#include "nacre/cbls/detail/set_history_storage.h"
#include "nacre/cbls/detail/set_storage.h"
#include "nacre/cbls/key_space.h"
#include "nacre/cbls/set_op.h"
#include "nacre/cbls/var.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/cbls/var_impl.h"
#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/traits.h"

namespace nacre {
namespace testing {
class TestAccessor;
}
namespace cbls {

template <nacre::util::StrongIdType T, class Storage = detail::SetStorage<T>>
class Set;

/**
 * @brief 記憶域をビット集合にした Set。
 * @complexity 1 要素の書き込み O(log K)、所属 O(1)、順位の要素 (`operator[]`) O(log K)、走査 O(n + K / 4096)、
 *             最小と最大 O(K / 4096) (K は要素のキー空間の大きさ)。想定規模は集合の要素数 n = 10³〜10⁵ (典型 10⁴)。
 * @note メモリは集合 1 つあたり約 0.19 バイト / キーで、要素数でなくキー空間に比例する。書き込みの多い大きな集合に
 *       使い、小さな集合が大きなキー空間に多数ある形には使わない。
 */
template <class T>
using BitmapSet = Set<T, detail::BitmapSetStorage<T>>;

namespace detail {

template <class T>
using DefaultSet = Set<T>;

template <class C>
struct SetStorageOf;
template <class T, class S>
struct SetStorageOf<Set<T, S>> {
    using type = S;
};

}  // namespace detail

/**
 * @brief 操作履歴付きの集合コンテナ。
 * @note 集合間の関係に制約はない (要素の多重所属可)。分割ブロックとしての集合は PartitionSet を使う。
 * @invariant 要素はソート済みかつ重複なし。
 */
template <nacre::util::StrongIdType T, class Storage>
class Set : private detail::SetHistoryStorage<T, Storage> {
    using Base = detail::SetHistoryStorage<T, Storage>;

   public:
    using value_type = T;

    /** @brief 要素の上限を持たない空の集合を構築する。 */
    Set() = default;

    /**
     * @brief キー空間の上の空集合を構築する。Debug ビルドでは要素の上限を key_space.size() とし、挿入と代入で検査
     *        する。モデルは、キー空間を宣言した要素型の決定変数と派生変数の値を、この上限で構築する。
     */
    explicit Set(const KeySpace<T>& key_space) : Base(std::vector<T>{}, key_space.size()) {}

    /**
     * @brief キー空間の上で、順不同のデータ列から構築する。上限は `Set(const KeySpace<T>&)` に同じ。
     * @throws nacre::util::Exception data 内に重複要素がある場合、記憶域がビット集合 (BitmapSet) で data に
     *         未定義の ID がある場合、または data にキー空間の外の要素がある場合 (Debug 限定)。
     * @complexity O(n log n)。
     */
    Set(const KeySpace<T>& key_space, const std::vector<T>& data) : Base(data, key_space.size()) {}

    /**
     * @brief 要素の上限を持たない集合を、順不同のデータ列から構築する。
     * @throws nacre::util::Exception data 内に重複要素がある場合、または記憶域がビット集合 (BitmapSet) で data に
     *         未定義の ID がある場合。
     * @complexity O(n log n)。
     */
    explicit Set(const std::vector<T>& data) : Base(data) {}

    /**
     * @brief コピーは独立した値であり、要素の上限は引き継ぎ、巻き戻し義務 (Rollback 対象であること) は
     *        引き継がない。
     */
    Set(const Set& other) = default;

    /**
     * @brief ムーブ構築。
     * @throws nacre::util::Exception other が巻き戻し義務を負っている場合。
     */
    Set(Set&& other) = default;

    /**
     * @brief コピー代入。代入先の要素の上限は変わらない。
     * @throws nacre::util::Exception 代入先が巻き戻し義務を負っている (トランザクション中の変数値である) 場合。
     *         Release でも検査する。
     * @throws nacre::util::Exception (Debug 限定) other が代入先の要素の上限以上の要素を持つ場合。
     * @note 全構築で値全体を作り直す場合は VarAccessor::RebuildValue を使う。
     */
    Set& operator=(const Set& other) = default;

    ~Set() = default;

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
     * @brief 要素を挿入する。
     * @pre elem が未存在であること。Release では検査しない。
     * @throws nacre::util::Exception (Debug 限定) elem が既に存在する場合、または elem が要素の上限以上の場合。
     * @complexity O(n)。想定規模は集合の要素数 n = 1〜10⁵ (典型 10〜10²)。
     */
    void Insert(const T& elem) { Base::Insert(elem); }

    /**
     * @brief 要素を削除する。
     * @pre elem が存在すること。Release では検査しない。
     * @throws nacre::util::Exception (Debug 限定) elem が存在しない場合。
     * @complexity O(n)。想定規模は集合の要素数 n = 1〜10⁵ (典型 10〜10²)。
     */
    void Erase(const T& elem) { Base::Erase(elem); }

    /**
     * @brief 要素列を一括挿入する。
     * @param elems 順不同でよい。本集合の操作履歴の要素列を指していてもよい。
     * @pre 各要素が未存在で、要素列内に重複がないこと。Release では検査しない。
     * @throws nacre::util::Exception (Debug 限定) 既存要素または要素列内の重複を含む場合、または要素の上限以上の
     *         要素を含む場合。
     * @complexity O(n + k log k)。想定規模は集合の要素数 n = 1〜10⁵ (典型 10〜10²)、
     *             挿入する要素数 k = 1〜n (典型 数件)。
     */
    void InsertRange(std::span<const T> elems) { Base::InsertRange(elems); }

    /**
     * @brief 要素列を一括削除する。
     * @param elems 順不同でよい。本集合の記憶域や操作履歴の要素列を指していてもよい。
     * @pre 各要素が存在し、要素列内に重複がないこと。Release では検査しない。
     * @throws nacre::util::Exception (Debug 限定) 不在要素または要素列内の重複を含む場合。
     * @complexity O(n + k log k)。想定規模は集合の要素数 n = 1〜10⁵ (典型 10〜10²)、
     *             削除する要素数 k = 1〜n (典型 数件)。
     */
    void EraseRange(std::span<const T> elems) { Base::EraseRange(elems); }

    friend std::ostream& operator<<(std::ostream& os, const Set& obj) {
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

    bool operator==(const Set& other) const noexcept { return Base::operator==(other); }
    friend bool CustomNearEqual(std::type_identity<Set>, const Set& a, const Set& b) { return a == b; }

   private:
    friend class detail::HistoryVarImpl<VarImpl<Set>, Set, detail::OperationRecording::kSupported>;
    friend class ::nacre::testing::TestAccessor;
    friend struct detail::SetContainerAccess;

    Set& Assign(const Set& other) {
        Base::AssignStorage(other);
        return *this;
    }

    Set(const Set& other, const std::size_t key_count) : Base(other, key_count) {}
};

template <class T, class S>
class VarImpl<Set<T, S>>
    : public detail::HistoryVarImpl<VarImpl<Set<T, S>>, Set<T, S>, detail::OperationRecording::kSupported> {
    using Base = detail::HistoryVarImpl<VarImpl<Set<T, S>>, Set<T, S>, detail::OperationRecording::kSupported>;

   public:
    VarImpl() = default;

    explicit VarImpl(const Set<T, S>& value) : Base(value) {}

    VarImpl(const Set<T, S>& value, const std::size_t key_count) : Base(value, key_count) {}
};

namespace detail {
template <class T, class S>
inline constexpr bool kHasElemBound<Set<T, S>> = true;
}  // namespace detail

template <class T, class S>
struct VarAccessorCapability<Set<T, S>> {
    static constexpr bool kSettable = false;
    static constexpr bool kHasPrev = false;
    static constexpr bool kHasChanged = false;
    static constexpr bool kMutable = true;
};

}  // namespace cbls

}  // namespace nacre

#endif  // NACRE_CBLS_SET_H
