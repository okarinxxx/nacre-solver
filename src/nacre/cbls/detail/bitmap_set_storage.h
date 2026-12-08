#ifndef NACRE_CBLS_DETAIL_BITMAP_SET_STORAGE_H
#define NACRE_CBLS_DETAIL_BITMAP_SET_STORAGE_H

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <span>
#include <utility>
#include <vector>

#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/func.h"
#include "nacre/util/traits.h"

namespace nacre::cbls::detail {

template <nacre::util::StrongIdType T>
class BitmapSetStorage {
   public:
    class Iterator {
       public:
        using iterator_concept = std::bidirectional_iterator_tag;
        using iterator_category = std::input_iterator_tag;
        using value_type = T;
        using difference_type = std::ptrdiff_t;
        using reference = T;
        using pointer = void;

        Iterator() = default;

        T operator*() const noexcept { return T::FromIndex(key_); }

        Iterator& operator++() noexcept {
            key_ = storage_->NextFrom(key_ + 1);
            return *this;
        }

        Iterator operator++(int) noexcept {
            Iterator before = *this;
            ++*this;
            return before;
        }

        Iterator& operator--() noexcept {
            key_ = storage_->PrevBefore(key_);
            return *this;
        }

        Iterator operator--(int) noexcept {
            Iterator before = *this;
            --*this;
            return before;
        }

        bool operator==(const Iterator& other) const noexcept { return key_ == other.key_; }

       private:
        friend class BitmapSetStorage;

        Iterator(const BitmapSetStorage* storage, std::size_t key) noexcept : storage_(storage), key_(key) {}

        const BitmapSetStorage* storage_ = nullptr;
        std::size_t key_ = kEnd;
    };

    BitmapSetStorage() = default;
    BitmapSetStorage(const BitmapSetStorage&) = default;
    BitmapSetStorage& operator=(const BitmapSetStorage&) = default;
    ~BitmapSetStorage() = default;

    BitmapSetStorage(BitmapSetStorage&& other) noexcept
        : words_(std::move(other.words_)),
          summary_(std::move(other.summary_)),
          fenwick_(std::move(other.fenwick_)),
          fenwick_top_(std::exchange(other.fenwick_top_, 0)),
          size_(std::exchange(other.size_, 0)) {
        other.EmptyMovedFrom();
    }

    BitmapSetStorage& operator=(BitmapSetStorage&& other) noexcept {
        words_ = std::move(other.words_);
        summary_ = std::move(other.summary_);
        fenwick_ = std::move(other.fenwick_);
        fenwick_top_ = std::exchange(other.fenwick_top_, 0);
        size_ = std::exchange(other.size_, 0);
        other.EmptyMovedFrom();
        return *this;
    }

    explicit BitmapSetStorage(const std::vector<T>& data) {
        std::size_t max_key = 0;
        for (const T elem : data) {
            if (elem.IsUndefined()) [[unlikely]] {
                throw nacre::util::Exception("集合データに未定義の ID が含まれています。");
            }
            max_key = std::max(max_key, elem.ToIndex());
        }
        if (!data.empty()) Reserve(max_key);
        for (const T elem : data) {
            const std::size_t k = elem.ToIndex();
            std::uint64_t& word = words_[k / kWordBits];
            const std::uint64_t bit = std::uint64_t{1} << (k % kWordBits);
            if ((word & bit) != 0) [[unlikely]] {
                throw nacre::util::Exception("集合データに重複が含まれています。elem = " +
                                                 nacre::util::ToString(elem));
            }
            word |= bit;
        }
        size_ = data.size();
        RebuildIndex();
    }

    std::size_t size() const noexcept { return size_; }

    bool empty() const noexcept { return size_ == 0; }

    T front() const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            nacre::util::CheckEmpty(*this);
        }
        return T::FromIndex(NextFrom(0));
    }

    T back() const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            nacre::util::CheckEmpty(*this);
        }
        return T::FromIndex(PrevBefore(Capacity()));
    }

    T operator[](std::size_t i) const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            nacre::util::CheckInvalid(i, size_);
        }
        return T::FromIndex(Select(i));
    }

    Iterator begin() const noexcept { return Iterator(this, empty() ? kEnd : NextFrom(0)); }

    Iterator end() const noexcept { return Iterator(this, kEnd); }

    Iterator cbegin() const noexcept { return begin(); }

    Iterator cend() const noexcept { return end(); }

    std::reverse_iterator<Iterator> rbegin() const noexcept { return std::reverse_iterator<Iterator>(end()); }

    std::reverse_iterator<Iterator> rend() const noexcept { return std::reverse_iterator<Iterator>(begin()); }

    Iterator IteratorAt(std::size_t i) const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            nacre::util::CheckInvalid(i, size_ + 1);
        }
        return i == size_ ? end() : Iterator(this, Select(i));
    }

    std::size_t Rank(const T elem) const noexcept {
        const std::size_t k = elem.ToIndex();
        if (k >= Capacity()) return size_;
        const std::size_t w = k / kWordBits;
        std::size_t rank = 0;
        for (std::size_t i = w; i != 0; i &= i - 1) rank += fenwick_[i];
        const std::uint64_t below = (std::uint64_t{1} << (k % kWordBits)) - 1;
        return rank + static_cast<std::size_t>(std::popcount(words_[w] & below));
    }

    std::size_t NthAbsent(std::size_t rank) const noexcept {
        const std::size_t absent = Capacity() - size_;
        if (rank >= absent) {
            const std::size_t rank_among_unallocated = rank - absent;
            return Capacity() + rank_among_unallocated;
        }
        std::size_t pos = 0;
        const std::size_t word_count = words_.size();
        for (std::size_t step = fenwick_top_; step != 0; step >>= 1) {
            const std::size_t next = pos + step;
            if (next > word_count) continue;
            const std::size_t zeros = step * kWordBits - fenwick_[next];
            if (zeros <= rank) {
                pos = next;
                rank -= zeros;
            }
        }
        std::uint64_t word = ~words_[pos];
        for (std::size_t j = 0; j < rank; ++j) word &= word - 1;
        return pos * kWordBits + static_cast<std::size_t>(std::countr_zero(word));
    }

    bool contains(const T elem) const noexcept {
        const std::size_t k = elem.ToIndex();
        return k < Capacity() && ((words_[k / kWordBits] >> (k % kWordBits)) & 1u) != 0;
    }

    bool operator==(const BitmapSetStorage& other) const noexcept {
        if (size_ != other.size_) return false;
        const std::size_t common = std::min(words_.size(), other.words_.size());
        if (!std::equal(words_.begin(), words_.begin() + static_cast<std::ptrdiff_t>(common), other.words_.begin())) {
            return false;
        }
        return true;
    }

    void InsertElem(const T elem) {
        if constexpr (nacre::kIsDebug) {
            if (elem.IsUndefined()) [[unlikely]] {
                throw nacre::util::Exception("集合挿入において、未定義の ID です。");
            }
            if (contains(elem)) [[unlikely]] {
                throw nacre::util::Exception("集合挿入において、既に存在する要素です。elem = " +
                                                 nacre::util::ToString(elem));
            }
        }
        const std::size_t k = elem.ToIndex();
        if (k >= Capacity()) [[unlikely]] {
            Reserve(k);
        }
        Flip(k, kInsertDelta);
    }

    void EraseElem(const T elem) {
        if constexpr (nacre::kIsDebug) {
            if (!contains(elem)) [[unlikely]] {
                throw nacre::util::Exception("集合削除において、存在しない要素です。elem = " +
                                                 nacre::util::ToString(elem));
            }
        }
        Flip(elem.ToIndex(), kEraseDelta);
    }

    void InsertSortedRange(std::span<const T> elems) {
        if constexpr (nacre::kIsDebug) {
            if (std::adjacent_find(elems.begin(), elems.end()) != elems.end()) [[unlikely]] {
                throw nacre::util::Exception("集合一括挿入において、要素列に重複があります。");
            }
            for (const T elem : elems) {
                if (elem.IsUndefined()) [[unlikely]] {
                    throw nacre::util::Exception("集合挿入において、未定義の ID です。");
                }
                if (contains(elem)) [[unlikely]] {
                    throw nacre::util::Exception("集合挿入において、既に存在する要素です。elem = " +
                                                     nacre::util::ToString(elem));
                }
            }
        }
        if (!elems.empty() && elems.back().ToIndex() >= Capacity()) Reserve(elems.back().ToIndex());
        FlipSorted(elems, kInsertDelta);
    }

    void EraseSortedRange(std::span<const T> elems) {
        if constexpr (nacre::kIsDebug) {
            if (std::adjacent_find(elems.begin(), elems.end()) != elems.end()) [[unlikely]] {
                throw nacre::util::Exception("集合一括削除において、要素列に重複があります。");
            }
            for (const T elem : elems) {
                if (!contains(elem)) [[unlikely]] {
                    throw nacre::util::Exception("集合削除において、存在しない要素です。elem = " +
                                                     nacre::util::ToString(elem));
                }
            }
        }
        FlipSorted(elems, kEraseDelta);
    }

   private:
    static constexpr std::size_t kWordBits = 64;
    static constexpr std::size_t kEnd = std::numeric_limits<std::size_t>::max();
    static constexpr int kInsertDelta = 1;
    static constexpr int kEraseDelta = -1;

    static constexpr std::size_t LowestSetBit(const std::size_t i) noexcept { return i & (~i + 1); }

    static constexpr std::uint64_t MaskUpToBit(const std::size_t bit) noexcept {
        return bit == kWordBits - 1 ? ~std::uint64_t{0} : (std::uint64_t{1} << (bit + 1)) - 1;
    }

    void EmptyMovedFrom() noexcept {
        words_.clear();
        summary_.clear();
        fenwick_.clear();
    }

    std::size_t Capacity() const noexcept { return words_.size() * kWordBits; }

    void Reserve(std::size_t k) {
        const std::size_t needed = k / kWordBits + 1;
        words_.resize(std::max(needed, 2 * words_.size()), 0);
        RebuildIndex();
    }

    void RebuildIndex() {
        const std::size_t word_count = words_.size();
        summary_.assign((word_count + kWordBits - 1) / kWordBits, 0);
        fenwick_.assign(word_count + 1, 0);
        for (std::size_t w = 0; w < word_count; ++w) {
            if (words_[w] != 0) summary_[w / kWordBits] |= std::uint64_t{1} << (w % kWordBits);
            fenwick_[w + 1] += static_cast<std::uint32_t>(std::popcount(words_[w]));
            const std::size_t parent = (w + 1) + LowestSetBit(w + 1);
            if (parent <= word_count) fenwick_[parent] += fenwick_[w + 1];
        }
        fenwick_top_ = word_count == 0 ? 0 : std::bit_floor(word_count);
    }

    void Flip(std::size_t k, int delta) noexcept {
        FlipWord(k / kWordBits, std::uint64_t{1} << (k % kWordBits), delta);
    }

    void FlipSorted(std::span<const T> elems, int delta) noexcept {
        std::size_t i = 0;
        while (i < elems.size()) {
            const std::size_t w = elems[i].ToIndex() / kWordBits;
            std::uint64_t mask = 0;
            for (; i < elems.size() && elems[i].ToIndex() / kWordBits == w; ++i) {
                mask |= std::uint64_t{1} << (elems[i].ToIndex() % kWordBits);
            }
            FlipWord(w, mask, delta);
        }
    }

    void FlipWord(std::size_t w, std::uint64_t mask, int delta) noexcept {
        const bool was_empty = words_[w] == 0;
        words_[w] ^= mask;
        if (was_empty != (words_[w] == 0)) summary_[w / kWordBits] ^= std::uint64_t{1} << (w % kWordBits);
        const int count = delta * std::popcount(mask);
        const std::size_t word_count = words_.size();
        const auto step = static_cast<std::uint32_t>(count);
        for (std::size_t i = w + 1; i <= word_count; i += LowestSetBit(i)) fenwick_[i] += step;
        size_ = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(size_) + count);
    }

    std::size_t NextFrom(std::size_t from) const noexcept {
        if (from >= Capacity()) return kEnd;
        std::size_t w = from / kWordBits;
        const std::uint64_t rest = words_[w] & (~std::uint64_t{0} << (from % kWordBits));
        if (rest != 0) return w * kWordBits + static_cast<std::size_t>(std::countr_zero(rest));
        ++w;
        std::size_t s = w / kWordBits;
        if (s >= summary_.size()) return kEnd;
        std::uint64_t bits = w % kWordBits == 0 ? summary_[s] : summary_[s] & (~std::uint64_t{0} << (w % kWordBits));
        while (bits == 0) {
            if (++s >= summary_.size()) return kEnd;
            bits = summary_[s];
        }
        const std::size_t word = s * kWordBits + static_cast<std::size_t>(std::countr_zero(bits));
        return word * kWordBits + static_cast<std::size_t>(std::countr_zero(words_[word]));
    }

    std::size_t PrevBefore(std::size_t before) const noexcept {
        if (before == kEnd || before > Capacity()) before = Capacity();
        if (before == 0) return kEnd;
        std::size_t w = (before - 1) / kWordBits;
        const std::size_t bit = (before - 1) % kWordBits;
        const std::uint64_t rest = words_[w] & MaskUpToBit(bit);
        if (rest != 0) return w * kWordBits + kWordBits - 1 - static_cast<std::size_t>(std::countl_zero(rest));
        if (w == 0) return kEnd;
        --w;
        std::size_t s = w / kWordBits;
        const std::size_t sbit = w % kWordBits;
        std::uint64_t bits = summary_[s] & MaskUpToBit(sbit);
        while (bits == 0) {
            if (s == 0) return kEnd;
            bits = summary_[--s];
        }
        const std::size_t word = s * kWordBits + kWordBits - 1 - static_cast<std::size_t>(std::countl_zero(bits));
        return word * kWordBits + kWordBits - 1 - static_cast<std::size_t>(std::countl_zero(words_[word]));
    }

    std::size_t Select(std::size_t i) const noexcept {
        std::size_t pos = 0;
        std::size_t rest = i;
        const std::size_t word_count = words_.size();
        for (std::size_t step = fenwick_top_; step != 0; step >>= 1) {
            const std::size_t next = pos + step;
            if (next <= word_count && fenwick_[next] <= rest) {
                pos = next;
                rest -= fenwick_[next];
            }
        }
        std::uint64_t word = words_[pos];
        for (std::size_t j = 0; j < rest; ++j) word &= word - 1;
        return pos * kWordBits + static_cast<std::size_t>(std::countr_zero(word));
    }

    std::vector<std::uint64_t> words_;
    std::vector<std::uint64_t> summary_;
    std::vector<std::uint32_t> fenwick_;
    std::size_t fenwick_top_ = 0;
    std::size_t size_ = 0;
};

}  // namespace nacre::cbls::detail

#endif  // NACRE_CBLS_DETAIL_BITMAP_SET_STORAGE_H
