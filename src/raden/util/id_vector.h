#ifndef RADEN_UTIL_ID_VECTOR_H
#define RADEN_UTIL_ID_VECTOR_H

#include <concepts>
#include <cstddef>
#include <initializer_list>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/strong_id.h"

namespace raden::util {

/**
 * @brief `StrongId` キーの連番を生成するランダムアクセスイテレータ。
 */
template <StrongIdType Key>
class KeyRangeIterator {
   public:
    using iterator_category = std::random_access_iterator_tag;
    using value_type = Key;
    using difference_type = std::ptrdiff_t;
    using pointer = void;
    using reference = Key;

    constexpr KeyRangeIterator() noexcept = default;

    constexpr explicit KeyRangeIterator(std::size_t index) noexcept : index_(index) {}

    [[nodiscard]] constexpr Key operator*() const noexcept { return Key::FromIndex(index_); }

    constexpr KeyRangeIterator& operator++() noexcept {
        ++index_;
        return *this;
    }
    constexpr KeyRangeIterator operator++(int) noexcept {
        KeyRangeIterator tmp = *this;
        ++index_;
        return tmp;
    }
    constexpr KeyRangeIterator& operator--() noexcept {
        --index_;
        return *this;
    }
    constexpr KeyRangeIterator operator--(int) noexcept {
        KeyRangeIterator tmp = *this;
        --index_;
        return tmp;
    }

    constexpr KeyRangeIterator& operator+=(difference_type n) noexcept {
        index_ = static_cast<std::size_t>(static_cast<difference_type>(index_) + n);
        return *this;
    }
    constexpr KeyRangeIterator& operator-=(difference_type n) noexcept {
        index_ = static_cast<std::size_t>(static_cast<difference_type>(index_) - n);
        return *this;
    }

    [[nodiscard]] constexpr KeyRangeIterator operator+(difference_type n) const noexcept {
        return KeyRangeIterator(static_cast<std::size_t>(static_cast<difference_type>(index_) + n));
    }
    [[nodiscard]] constexpr KeyRangeIterator operator-(difference_type n) const noexcept {
        return KeyRangeIterator(static_cast<std::size_t>(static_cast<difference_type>(index_) - n));
    }
    [[nodiscard]] constexpr difference_type operator-(const KeyRangeIterator& other) const noexcept {
        return static_cast<difference_type>(index_) - static_cast<difference_type>(other.index_);
    }

    [[nodiscard]] constexpr Key operator[](difference_type n) const noexcept {
        return Key::FromIndex(static_cast<std::size_t>(static_cast<difference_type>(index_) + n));
    }

    [[nodiscard]] constexpr bool operator==(const KeyRangeIterator& other) const noexcept = default;
    [[nodiscard]] constexpr auto operator<=>(const KeyRangeIterator& other) const noexcept = default;

   private:
    std::size_t index_ = 0;
};

template <StrongIdType Key>
[[nodiscard]] constexpr KeyRangeIterator<Key> operator+(typename KeyRangeIterator<Key>::difference_type n,
                                                        const KeyRangeIterator<Key>& it) noexcept {
    return it + n;
}

/**
 * @brief `[0, size)` の `StrongId` キー範囲。
 */
template <StrongIdType Key>
class KeyRange {
   public:
    using iterator = KeyRangeIterator<Key>;
    using const_iterator = KeyRangeIterator<Key>;

    constexpr KeyRange() noexcept = default;

    constexpr explicit KeyRange(std::size_t size) noexcept : size_(size) {}

    [[nodiscard]] constexpr iterator begin() const noexcept { return iterator(0); }
    [[nodiscard]] constexpr iterator end() const noexcept { return iterator(size_); }
    [[nodiscard]] constexpr std::size_t size() const noexcept { return size_; }
    [[nodiscard]] constexpr bool empty() const noexcept { return size_ == 0; }

   private:
    std::size_t size_ = 0;
};

/**
 * @brief `StrongId` をキーとする型安全なベクタ。
 *
 * `Value` が `bool` の場合、`operator[]` / `at` / `front` / `back` の非 const 版と `emplace_back` はプロキシ参照を
 * 返し、const 版は `bool` 値を返す。
 *
 * @invariant 有効なキーは `[0, size())` の範囲に対応し、`Key` の整数値がそのまま内部インデックスとなる。
 * @note スレッド安全性: const 並列可、書き込みは外部同期が必要。
 */
template <StrongIdType Key, class Value>
class IdVector {
   public:
    using key_type = Key;
    using value_type = Value;
    using iterator = typename std::vector<Value>::iterator;
    using const_iterator = typename std::vector<Value>::const_iterator;
    using reference = typename std::vector<Value>::reference;
    using const_reference = typename std::vector<Value>::const_reference;

    IdVector() = default;
    ~IdVector() = default;

    IdVector(IdVector&&) noexcept(std::is_nothrow_move_constructible_v<std::vector<Value>>) = default;
    IdVector& operator=(IdVector&&) noexcept(std::is_nothrow_move_assignable_v<std::vector<Value>>) = default;

    IdVector(const IdVector&)
        requires(std::is_copy_constructible_v<Value>)
    = default;
    IdVector& operator=(const IdVector&)
        requires(std::is_copy_assignable_v<Value>)
    = default;

    explicit IdVector(std::size_t n) : datas_(n) {}

    IdVector(std::size_t n, const Value& v)
        requires(std::is_copy_constructible_v<Value>)
        : datas_(n, v) {}

    IdVector(std::initializer_list<Value> init)
        requires(std::is_copy_constructible_v<Value>)
        : datas_(init) {}

    explicit IdVector(const std::vector<Value>& v)
        requires(std::is_copy_constructible_v<Value>)
        : datas_(v) {}
    explicit IdVector(std::vector<Value>&& v) noexcept(std::is_nothrow_move_constructible_v<std::vector<Value>>)
        : datas_(std::move(v)) {}

    [[nodiscard]] std::size_t size() const noexcept { return datas_.size(); }
    [[nodiscard]] bool empty() const noexcept { return datas_.empty(); }
    void reserve(std::size_t n) { datas_.reserve(n); }
    [[nodiscard]] std::size_t capacity() const noexcept { return datas_.capacity(); }
    void shrink_to_fit() { datas_.shrink_to_fit(); }

    [[nodiscard]] auto begin() noexcept { return datas_.begin(); }
    [[nodiscard]] auto begin() const noexcept { return datas_.begin(); }
    [[nodiscard]] auto cbegin() const noexcept { return datas_.cbegin(); }
    [[nodiscard]] auto end() noexcept { return datas_.end(); }
    [[nodiscard]] auto end() const noexcept { return datas_.end(); }
    [[nodiscard]] auto cend() const noexcept { return datas_.cend(); }

    [[nodiscard]] KeyRange<Key> GetKeys() const noexcept { return KeyRange<Key>(datas_.size()); }

    /**
     * @brief 指定キーが範囲内かを判定する。
     * @param k 未定義キーは `false`。
     */
    [[nodiscard]] bool contains(Key k) const noexcept {
        if (k.IsUndefined()) return false;
        return k.ToIndex() < datas_.size();
    }

    void clear() noexcept { datas_.clear(); }

    [[nodiscard]] const std::vector<Value>& vec() const noexcept { return datas_; }

    [[nodiscard]] bool operator==(const IdVector& other) const
        requires std::equality_comparable<Value>
    {
        return datas_ == other.datas_;
    }

    [[nodiscard]] Value* data() noexcept
        requires(!std::is_same_v<Value, bool>)
    {
        return datas_.data();
    }
    [[nodiscard]] const Value* data() const noexcept
        requires(!std::is_same_v<Value, bool>)
    {
        return datas_.data();
    }
    [[nodiscard]] std::span<Value> span() noexcept
        requires(!std::is_same_v<Value, bool>)
    {
        return {datas_.data(), datas_.size()};
    }
    [[nodiscard]] std::span<const Value> span() const noexcept
        requires(!std::is_same_v<Value, bool>)
    {
        return {datas_.data(), datas_.size()};
    }

    /**
     * @brief キーによる要素アクセス。
     * @throws Exception Debug ビルドでキーが未定義または範囲外の場合。Release では送出しない。
     */
    [[nodiscard]] reference operator[](Key k) noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            raden::util::CheckInvalid(k, this->datas_.size());
        }
        return datas_[k.ToIndex()];
    }
    /** @brief const 版。
     *  @throws Exception Debug ビルドでキーが未定義または範囲外の場合。Release では送出しない。
     */
    [[nodiscard]] const_reference operator[](Key k) const noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            raden::util::CheckInvalid(k, this->datas_.size());
        }
        return datas_[k.ToIndex()];
    }

    /**
     * @brief キーによる範囲チェック付き要素アクセス。
     * @throws Exception キーが未定義、または範囲外の場合。
     */
    [[nodiscard]] reference at(Key k) {
        raden::util::CheckInvalid(k, this->datas_.size());
        return datas_[k.ToIndex()];
    }
    /** @brief const 版。
     *  @throws Exception キーが未定義、または範囲外の場合。
     */
    [[nodiscard]] const_reference at(Key k) const {
        raden::util::CheckInvalid(k, this->datas_.size());
        return datas_[k.ToIndex()];
    }

    /** @brief 先頭要素への参照を返す。
     *  @throws Exception Debug ビルドで空の場合。Release では送出しない。
     */
    [[nodiscard]] reference front() noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            raden::util::CheckEmpty(this->datas_);
        }
        return datas_.front();
    }
    /** @brief 先頭要素への const 参照を返す。
     *  @throws Exception Debug ビルドで空の場合。Release では送出しない。
     */
    [[nodiscard]] const_reference front() const noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            raden::util::CheckEmpty(this->datas_);
        }
        return datas_.front();
    }
    /** @brief 末尾要素への参照を返す。
     *  @throws Exception Debug ビルドで空の場合。Release では送出しない。
     */
    [[nodiscard]] reference back() noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            raden::util::CheckEmpty(this->datas_);
        }
        return datas_.back();
    }
    /** @brief 末尾要素への const 参照を返す。
     *  @throws Exception Debug ビルドで空の場合。Release では送出しない。
     */
    [[nodiscard]] const_reference back() const noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            raden::util::CheckEmpty(this->datas_);
        }
        return datas_.back();
    }

    void resize(std::size_t n) { datas_.resize(n); }

    void resize(std::size_t n, const Value& v)
        requires(std::is_copy_constructible_v<Value>)
    {
        datas_.resize(n, v);
    }

    void push_back(const Value& v)
        requires(std::is_copy_constructible_v<Value>)
    {
        datas_.push_back(v);
    }
    void push_back(Value&& v) { datas_.push_back(std::move(v)); }
    template <class... Args>
    reference emplace_back(Args&&... args) {
        return datas_.emplace_back(std::forward<Args>(args)...);
    }

   private:
    std::vector<Value> datas_;
};

template <class T>
struct IsIdVector : std::false_type {};
template <class Key, class Value>
struct IsIdVector<IdVector<Key, Value>> : std::true_type {};
template <class T>
inline constexpr bool IsIdVectorV = IsIdVector<std::remove_cvref_t<T>>::value;

}  // namespace raden::util

#endif  // RADEN_UTIL_ID_VECTOR_H
