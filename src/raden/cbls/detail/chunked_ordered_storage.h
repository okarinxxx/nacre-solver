#ifndef RADEN_CBLS_DETAIL_CHUNKED_ORDERED_STORAGE_H
#define RADEN_CBLS_DETAIL_CHUNKED_ORDERED_STORAGE_H

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "raden/cbls/detail/ordered_storage.h"
#include "raden/cbls/key_space.h"
#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/func.h"
#include "raden/util/id_vector.h"
#include "raden/util/strong_id.h"

namespace raden::cbls::detail {

inline constexpr std::size_t kOrderedChunkCapacity = 64;

template <raden::util::StrongIdType T>
class ChunkedOrderedStorage {
    static constexpr std::size_t kCapacity = kOrderedChunkCapacity;
    static_assert(std::has_single_bit(kCapacity) && kCapacity >= 8);
    static constexpr std::uint32_t kNoChunk = std::numeric_limits<std::uint32_t>::max();
    static constexpr std::size_t kSplitHalf = kCapacity / 2;
    static constexpr std::size_t kMergeBelow = kCapacity / 4;
    static constexpr std::size_t kMergedLimit = kCapacity * 3 / 4;

   public:
    static constexpr std::size_t kInvalidPos = std::numeric_limits<std::size_t>::max();

    static constexpr std::size_t kMaxElemCount = std::size_t{std::numeric_limits<std::uint32_t>::max()} - 2;

    class const_iterator {
       public:
        using iterator_category = std::bidirectional_iterator_tag;
        using iterator_concept = std::bidirectional_iterator_tag;
        using value_type = T;
        using difference_type = std::ptrdiff_t;
        using pointer = const T*;
        using reference = const T&;

        const_iterator() = default;

        reference operator*() const noexcept { return *p_; }
        pointer operator->() const noexcept { return p_; }

        const_iterator& operator++() noexcept {
            if (++p_ == chunk_end_) {
                ++rank_;
                if (rank_ < storage_->chunk_at_rank_.size()) {
                    SetChunk();
                } else {
                    p_ = nullptr;
                    chunk_end_ = nullptr;
                }
            }
            return *this;
        }
        const_iterator operator++(int) noexcept {
            const_iterator old = *this;
            ++*this;
            return old;
        }
        const_iterator& operator--() noexcept {
            if (p_ == nullptr || p_ == storage_->ChunkBegin(storage_->chunk_at_rank_[rank_])) {
                --rank_;
                SetChunk();
                p_ = chunk_end_ - 1;
            } else {
                --p_;
            }
            return *this;
        }
        const_iterator operator--(int) noexcept {
            const_iterator old = *this;
            --*this;
            return old;
        }

        friend bool operator==(const const_iterator& lhs, const const_iterator& rhs) noexcept {
            return lhs.p_ == rhs.p_;
        }

       private:
        friend class ChunkedOrderedStorage;

        const_iterator(const ChunkedOrderedStorage* storage, const std::size_t rank, const std::size_t offset) noexcept
            : storage_(storage), rank_(rank) {
            if (rank_ < storage_->chunk_at_rank_.size()) {
                SetChunk();
                p_ += offset;
            }
        }

        void SetChunk() noexcept {
            const std::uint32_t chunk = storage_->chunk_at_rank_[rank_];
            p_ = storage_->ChunkBegin(chunk);
            chunk_end_ = p_ + storage_->chunk_size_[chunk];
        }

        const ChunkedOrderedStorage* storage_ = nullptr;
        std::size_t rank_ = 0;
        const T* p_ = nullptr;
        const T* chunk_end_ = nullptr;
    };
    using const_reverse_iterator = std::reverse_iterator<const_iterator>;

    ChunkedOrderedStorage() : chunk_of_elem_() { BuildFrom({}); }

    ChunkedOrderedStorage(const ChunkedOrderedStorage&) = default;
    ChunkedOrderedStorage& operator=(const ChunkedOrderedStorage&) = default;

    ChunkedOrderedStorage(ChunkedOrderedStorage&& other)
        : elems_(std::move(other.elems_)),
          chunk_size_(std::move(other.chunk_size_)),
          rank_of_chunk_(std::move(other.rank_of_chunk_)),
          chunk_at_rank_(std::move(other.chunk_at_rank_)),
          fenwick_(std::move(other.fenwick_)),
          free_chunks_(std::move(other.free_chunks_)),
          fenwick_top_bit_(other.fenwick_top_bit_),
          size_(other.size_),
          chunk_of_elem_(std::move(other.chunk_of_elem_)) {
        other.ResetEmpty();
    }

    ChunkedOrderedStorage& operator=(ChunkedOrderedStorage&& other) {
        if (this != &other) {
            elems_ = std::move(other.elems_);
            chunk_size_ = std::move(other.chunk_size_);
            rank_of_chunk_ = std::move(other.rank_of_chunk_);
            chunk_at_rank_ = std::move(other.chunk_at_rank_);
            fenwick_ = std::move(other.fenwick_);
            free_chunks_ = std::move(other.free_chunks_);
            fenwick_top_bit_ = other.fenwick_top_bit_;
            size_ = other.size_;
            chunk_of_elem_ = std::move(other.chunk_of_elem_);
            other.ResetEmpty();
        }
        return *this;
    }

    ~ChunkedOrderedStorage() = default;

    ChunkedOrderedStorage(const KeySpace<T>& key_space, const std::vector<T>& data)
        : ChunkedOrderedStorage(key_space.size(), data) {}

    explicit ChunkedOrderedStorage(const KeySpace<T>& key_space) : ChunkedOrderedStorage(key_space.size()) {}

    std::size_t size() const noexcept { return size_; }

    bool empty() const noexcept { return size_ == 0; }

    std::size_t GetMaxElemCount() const noexcept { return chunk_of_elem_.size(); }

    void AlignElemBound(const std::size_t element_count) {
        if (!(element_count <= kMaxElemCount)) [[unlikely]] {
            throw raden::util::Exception("要素の上限が扱える上限を超えています。element_count = " +
                                             std::to_string(element_count) + " max = " + std::to_string(kMaxElemCount));
        }
        if constexpr (raden::kIsDebug) {
            for (const T& elem : *this) {
                if (!(elem.ToIndex() < element_count)) [[unlikely]] {
                    throw raden::util::Exception(
                        "要素の上限より大きい要素が在籍しています。elem = " + elem.ToString() +
                        " element_count = " + std::to_string(element_count));
                }
            }
        }
        chunk_of_elem_.resize(element_count, kNoChunk);
    }

    const T& front() const noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) raden::util::CheckEmpty(*this);
        return *ChunkBegin(chunk_at_rank_.front());
    }

    const T& back() const noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) raden::util::CheckEmpty(*this);
        const std::uint32_t chunk = chunk_at_rank_.back();
        return ChunkBegin(chunk)[chunk_size_[chunk] - 1];
    }

    const T& operator[](const std::size_t i) const noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) raden::util::CheckInvalid(i, size_);
        const auto [rank, offset] = Locate(i);
        return ChunkBegin(chunk_at_rank_[rank])[offset];
    }

    const_iterator begin() const noexcept { return size_ == 0 ? end() : const_iterator(this, 0, 0); }

    const_iterator end() const noexcept { return const_iterator(this, chunk_at_rank_.size(), 0); }

    const_iterator cbegin() const noexcept { return begin(); }

    const_iterator cend() const noexcept { return end(); }

    const_reverse_iterator rbegin() const noexcept { return const_reverse_iterator(end()); }

    const_reverse_iterator rend() const noexcept { return const_reverse_iterator(begin()); }

    const_iterator IteratorAt(const std::size_t i) const noexcept {
        if (i >= size_) return end();
        const auto [rank, offset] = Locate(i);
        return const_iterator(this, rank, offset);
    }

    bool contains(const T elem) const noexcept {
        const std::size_t elem_index = elem.ToIndex();
        if (elem_index >= chunk_of_elem_.size()) {
            return false;
        }
        return chunk_of_elem_[elem] != kNoChunk;
    }

    std::size_t GetPosition(const T& key) const noexcept(!raden::kIsDebug) {
        const std::uint32_t chunk = chunk_of_elem_[key];
        if (chunk == kNoChunk) return kInvalidPos;
        return Prefix(rank_of_chunk_[chunk]) + OffsetIn(chunk, key);
    }

    template <class Recorder>
    void Move(const std::size_t src, const std::size_t dst, Recorder&& rec) {
        if constexpr (raden::kIsDebug) {
            if (!(src < size_ && dst < size_)) [[unlikely]] {
                throw raden::util::Exception(
                    "順列操作において、インデックスが範囲外です。size = " + std::to_string(size_) +
                    " src = " + std::to_string(src) + " dst = " + std::to_string(dst));
            }
        }
        if (src == dst) return;

        const auto [rank, offset] = Locate(src);
        const std::uint32_t chunk = chunk_at_rank_[rank];
        T* const base = ChunkBegin(chunk);
        const T moved_key = base[offset];
        const std::size_t chunk_first = src - offset;
        const bool dst_in_same_chunk = dst >= chunk_first && dst < chunk_first + chunk_size_[chunk];
        if (dst_in_same_chunk) {
            const std::size_t dst_offset = dst - chunk_first;
            if (offset < dst_offset) {
                std::rotate(base + offset, base + offset + 1, base + dst_offset + 1);
            } else {
                std::rotate(base + dst_offset, base + offset, base + offset + 1);
            }
        } else {
            EraseAt(rank, offset);
            InsertAt(dst, moved_key);
        }

        rec.Move(moved_key, src, dst);
    }

    template <class Recorder>
    void MoveRange(const std::size_t src, const std::size_t len, const std::size_t dst, Recorder&& rec) {
        if constexpr (raden::kIsDebug) {
            if (!(len != 0 && src < size_ && len <= size_ - src && dst <= size_ - len)) [[unlikely]] {
                throw raden::util::Exception("順列範囲移動において、インデックスが範囲外です。size = " +
                                                 std::to_string(size_) + " src = " + std::to_string(src) +
                                                 " len = " + std::to_string(len) + " dst = " + std::to_string(dst));
            }
        }
        if (src == dst) return;
        if (len == 1) {
            Move(src, dst, std::forward<Recorder>(rec));
            return;
        }

        const auto [rank, offset] = Locate(src);
        const std::uint32_t chunk = chunk_at_rank_[rank];
        T* const base = ChunkBegin(chunk);
        const T first_elem = base[offset];
        const std::size_t chunk_first = src - offset;
        const std::size_t rotate_begin = std::min(src, dst) - chunk_first;
        const std::size_t rotate_end = std::max(src, dst) + len - chunk_first;
        const bool rotation_in_same_chunk = std::min(src, dst) >= chunk_first && rotate_end <= chunk_size_[chunk];
        if (rotation_in_same_chunk) {
            if (src < dst) {
                std::rotate(base + rotate_begin, base + offset + len, base + rotate_end);
            } else {
                std::rotate(base + rotate_begin, base + offset, base + rotate_end);
            }
        } else {
            std::vector<T>& segment = scratch_.input;
            segment.assign(IteratorAt(src), std::next(IteratorAt(src), static_cast<std::ptrdiff_t>(len)));
            EraseRangeAt(src, len);
            InsertRangeAt(dst, std::span<const T>(segment));
        }

        rec.MoveRange(first_elem, src, dst, len);
    }

    template <class Recorder>
    void Swap(const std::size_t pos1, const std::size_t pos2, Recorder&& rec) {
        if constexpr (raden::kIsDebug) {
            if (!(pos1 < size_ && pos2 < size_)) [[unlikely]] {
                throw raden::util::Exception(
                    "順列スワップにおいて、インデックスが範囲外です。size = " + std::to_string(size_) +
                    " pos1 = " + std::to_string(pos1) + " pos2 = " + std::to_string(pos2));
            }
        }
        if (pos1 == pos2) return;

        const auto [rank1, offset1] = Locate(pos1);
        const auto [rank2, offset2] = Locate(pos2);
        T& slot1 = ChunkBegin(chunk_at_rank_[rank1])[offset1];
        T& slot2 = ChunkBegin(chunk_at_rank_[rank2])[offset2];
        const T elem1 = slot1;
        const T elem2 = slot2;
        SwapPlaced(slot1, slot2);

        rec.Swap(elem1, elem2, pos1, pos2);
    }

    template <class Recorder>
    void Reverse(const std::size_t start, const std::size_t end, Recorder&& rec) {
        if constexpr (raden::kIsDebug) {
            if (!(start < size_ && end < size_)) [[unlikely]] {
                throw raden::util::Exception(
                    "順列反転において、インデックスが範囲外です。size = " + std::to_string(size_) +
                    " start = " + std::to_string(start) + " end = " + std::to_string(end));
            }
        }
        if (start >= end) return;

        auto [lo_rank, lo_offset] = Locate(start);
        auto [hi_rank, hi_offset] = Locate(end);
        for (std::size_t k = (end - start + 1) / 2; k > 0; --k) {
            SwapPlaced(ChunkBegin(chunk_at_rank_[lo_rank])[lo_offset], ChunkBegin(chunk_at_rank_[hi_rank])[hi_offset]);
            if (++lo_offset == chunk_size_[chunk_at_rank_[lo_rank]]) {
                ++lo_rank;
                lo_offset = 0;
            }
            if (hi_offset == 0) {
                --hi_rank;
                hi_offset = chunk_size_[chunk_at_rank_[hi_rank]] - 1;
            } else {
                --hi_offset;
            }
        }

        rec.Reverse(start, end);
    }

    template <class Recorder>
    void Insert(const std::size_t index, const T elem, Recorder&& rec) {
        if constexpr (raden::kIsDebug) {
            if (!(index <= size_)) [[unlikely]] {
                throw raden::util::Exception("順列挿入において、インデックスが範囲外です。size = " +
                                                 std::to_string(size_) + " index = " + std::to_string(index));
            }

            if (!(elem.ToIndex() < chunk_of_elem_.size())) [[unlikely]] {
                throw raden::util::Exception("順列挿入において、要素が最大要素値を超えています。max_elem_count = " +
                                                 std::to_string(chunk_of_elem_.size()) +
                                                 " elem = " + raden::util::ToString(elem));
            }

            if (chunk_of_elem_[elem] != kNoChunk) [[unlikely]] {
                throw raden::util::Exception("順列挿入において、既に存在する要素です。elem = " +
                                                 raden::util::ToString(elem));
            }
        }

        InsertAt(index, elem);

        rec.Insert(elem, index);
    }

    template <class Recorder>
    void Erase(const T elem, Recorder&& rec) {
        if constexpr (raden::kIsDebug) {
            if (!(elem.ToIndex() < chunk_of_elem_.size())) [[unlikely]] {
                throw raden::util::Exception("順列削除において、要素が最大要素値を超えています。max_elem_count = " +
                                                 std::to_string(chunk_of_elem_.size()) +
                                                 " elem = " + raden::util::ToString(elem));
            }

            if (chunk_of_elem_[elem] == kNoChunk) [[unlikely]] {
                throw raden::util::Exception("順列削除において、存在しない要素です。elem = " +
                                                 raden::util::ToString(elem));
            }
        }

        const std::uint32_t chunk = chunk_of_elem_[elem];
        const std::size_t rank = rank_of_chunk_[chunk];
        const std::size_t offset = OffsetIn(chunk, elem);
        const std::size_t index = Prefix(rank) + offset;

        EraseAt(rank, offset);

        rec.Erase(elem, index);
    }

    template <std::forward_iterator It, class Recorder>
    void InsertRange(const std::size_t index, It first, It last, Recorder&& rec) {
        if constexpr (std::contiguous_iterator<It>) {
            InsertSpan(index, std::span<const T>(std::to_address(first), std::to_address(last)),
                       std::forward<Recorder>(rec));
        } else {
            std::vector<T>& elems = scratch_.input;
            elems.assign(first, last);
            InsertSpan(index, std::span<const T>(elems), std::forward<Recorder>(rec));
        }
    }

    template <class Recorder>
    void EraseRange(const std::size_t index, const std::size_t length, Recorder&& rec) {
        if constexpr (raden::kIsDebug) {
            if (!(index <= size_ && length <= size_ - index)) [[unlikely]] {
                throw raden::util::Exception(
                    "順列区間削除において、区間が範囲外です。size = " + std::to_string(size_) +
                    " index = " + std::to_string(index) + " length = " + std::to_string(length));
            }
        }
        if (length == 0) return;
        if (length == 1) {
            Erase((*this)[index], std::forward<Recorder>(rec));
            return;
        }

        if constexpr (!std::is_same_v<std::remove_cvref_t<Recorder>, NoRecorder>) {
            std::vector<T>& erased = scratch_.input;
            erased.assign(IteratorAt(index), std::next(IteratorAt(index), static_cast<std::ptrdiff_t>(length)));
            rec.EraseRange(index, erased.cbegin(), erased.cend());
        }
        EraseRangeAt(index, length);
    }

    template <class Recorder>
    void EraseInsert(const std::span<const std::pair<std::size_t, T>> erased,
                     const std::span<const std::pair<std::size_t, T>> inserted, Recorder&& rec) {
        if (erased.size() + inserted.size() <= 1) {
            if (!erased.empty()) Erase(erased.front().second, std::forward<Recorder>(rec));
            if (!inserted.empty()) Insert(inserted.front().first, inserted.front().second, std::forward<Recorder>(rec));
            return;
        }
        if constexpr (raden::kIsDebug) CheckEraseInsert(erased, inserted);

        const std::size_t per_element_shift_cost = (erased.size() + inserted.size()) * kCapacity;
        if (IsInPlaceReplacement(erased, inserted)) {
            for (const auto& [index, elem] : erased) chunk_of_elem_[elem] = kNoChunk;
            for (const auto& [index, elem] : inserted) {
                const auto [rank, offset] = Locate(index);
                const std::uint32_t chunk = chunk_at_rank_[rank];
                ChunkBegin(chunk)[offset] = elem;
                chunk_of_elem_[elem] = chunk;
            }
        } else if (per_element_shift_cost <= size_) {
            for (auto it = erased.rbegin(); it != erased.rend(); ++it) {
                const std::uint32_t chunk = chunk_of_elem_[it->second];
                EraseAt(rank_of_chunk_[chunk], OffsetIn(chunk, it->second));
            }
            for (const auto& [index, elem] : inserted) InsertAt(index, elem);
        } else {
            RebuildWithEraseInsert(erased, inserted);
        }

        rec.EraseInsert(erased, inserted);
    }

    bool operator==(const ChunkedOrderedStorage<T>& other) const noexcept {
        return chunk_of_elem_.size() == other.chunk_of_elem_.size() && size_ == other.size_ &&
               std::equal(begin(), end(), other.begin(), other.end());
    }

   protected:
    ChunkedOrderedStorage(const std::size_t key_space_size, const std::vector<T>& data)
        : chunk_of_elem_(CheckedKeySpaceSize(key_space_size), kNoChunk) {
        for (const T elem : data) {
            const std::size_t elem_index = elem.ToIndex();

            if (!(elem_index < key_space_size)) [[unlikely]] {
                throw raden::util::Exception("順列データがキー空間に属さない要素を含んでいます。key_space_size = " +
                                                 std::to_string(key_space_size) +
                                                 " elem = " + raden::util::ToString(elem));
            }

            if (chunk_of_elem_[elem] != kNoChunk) [[unlikely]] {
                throw raden::util::Exception("不正な順列データが含まれています（重複）。elem = " +
                                                 raden::util::ToString(elem));
            }
            chunk_of_elem_[elem] = 0;
        }

        BuildFrom(std::span<const T>(data));
    }

   private:
    struct Location {
        std::size_t rank;
        std::size_t offset;
    };

    struct Scratch {
        std::vector<T> input;
        std::vector<T> repack;

        Scratch() = default;
        Scratch(const Scratch&) noexcept {}
        Scratch(Scratch&&) noexcept = default;
        Scratch& operator=(const Scratch&) noexcept { return *this; }
        Scratch& operator=(Scratch&&) noexcept = default;
        ~Scratch() = default;
    };

    explicit ChunkedOrderedStorage(const std::size_t key_space_size)
        : chunk_of_elem_(CheckedKeySpaceSize(key_space_size), kNoChunk) {
        std::vector<T> identity;
        identity.reserve(key_space_size);
        for (const T key : chunk_of_elem_.GetKeys()) identity.push_back(key);
        BuildFrom(std::span<const T>(identity));
    }

    void ResetEmpty() {
        chunk_of_elem_ = raden::util::IdVector<T, std::uint32_t>();
        BuildFrom({});
    }

    static std::size_t CheckedKeySpaceSize(const std::size_t key_space_size) {
        if (!(key_space_size <= kMaxElemCount)) [[unlikely]] {
            throw raden::util::Exception(
                "順列のキー空間の要素数が上限を超えています。key_space_size = " + std::to_string(key_space_size) +
                " max = " + std::to_string(kMaxElemCount));
        }
        return key_space_size;
    }

    std::size_t OffsetIn(const std::uint32_t chunk, const T elem) const noexcept {
        const T* const base = ChunkBegin(chunk);
        return static_cast<std::size_t>(std::find(base, base + chunk_size_[chunk], elem) - base);
    }

    T* ChunkBegin(const std::uint32_t chunk) noexcept { return elems_.data() + std::size_t{chunk} * kCapacity; }
    const T* ChunkBegin(const std::uint32_t chunk) const noexcept {
        return elems_.data() + std::size_t{chunk} * kCapacity;
    }

    std::size_t Prefix(std::size_t rank) const noexcept {
        std::size_t sum = 0;
        for (; rank > 0; rank &= rank - 1) sum += fenwick_[rank];
        return sum;
    }

    void FenwickAdd(const std::size_t rank, const std::ptrdiff_t delta) noexcept {
        const std::size_t count = chunk_at_rank_.size();
        for (std::size_t i = rank + 1; i <= count; i += i & (~i + 1)) {
            fenwick_[i] = static_cast<std::uint32_t>(static_cast<std::ptrdiff_t>(fenwick_[i]) + delta);
        }
    }

    void RebuildIndex(const std::size_t from_rank) {
        const std::size_t count = chunk_at_rank_.size();
        for (std::size_t r = from_rank; r < count; ++r) {
            rank_of_chunk_[chunk_at_rank_[r]] = static_cast<std::uint32_t>(r);
        }
        fenwick_.assign(count + 1, 0);
        for (std::size_t i = 1; i <= count; ++i) {
            fenwick_[i] += chunk_size_[chunk_at_rank_[i - 1]];
            const std::size_t parent = i + (i & (~i + 1));
            if (parent <= count) fenwick_[parent] += fenwick_[i];
        }
        fenwick_top_bit_ = std::bit_floor(count);
    }

    Location Locate(std::size_t i) const noexcept {
        std::size_t rank = 0;
        const std::size_t count = chunk_at_rank_.size();
        for (std::size_t step = fenwick_top_bit_; step > 0; step >>= 1) {
            const std::size_t next = rank + step;
            if (next <= count && fenwick_[next] <= i) {
                rank = next;
                i -= fenwick_[next];
            }
        }
        return {rank, i};
    }

    Location LocateInsert(const std::size_t index) const noexcept {
        if (index == size_) return {chunk_at_rank_.size() - 1, chunk_size_[chunk_at_rank_.back()]};
        return Locate(index);
    }

    void AssignChunk(const std::uint32_t chunk, const std::size_t from, const std::size_t to) noexcept {
        const T* const base = ChunkBegin(chunk);
        std::uint32_t* const elem_chunk = chunk_of_elem_.data();
        for (std::size_t off = from; off < to; ++off) elem_chunk[base[off].ToIndex()] = chunk;
    }

    void SwapPlaced(T& lhs, T& rhs) noexcept {
        std::swap(chunk_of_elem_[lhs], chunk_of_elem_[rhs]);
        std::swap(lhs, rhs);
    }

    std::uint32_t NewChunk() {
        if (!free_chunks_.empty()) {
            const std::uint32_t chunk = free_chunks_.back();
            free_chunks_.pop_back();
            return chunk;
        }
        const auto chunk = static_cast<std::uint32_t>(chunk_size_.size());
        chunk_size_.push_back(0);
        rank_of_chunk_.push_back(0);
        elems_.resize(elems_.size() + kCapacity);
        return chunk;
    }

    void BuildFrom(const std::span<const T> seq) {
        elems_.clear();
        chunk_size_.clear();
        rank_of_chunk_.clear();
        chunk_at_rank_.clear();
        free_chunks_.clear();
        AppendChunks(seq, chunk_at_rank_);
        if (chunk_at_rank_.empty()) chunk_at_rank_.push_back(NewChunk());
        size_ = seq.size();
        RebuildIndex(0);
    }

    void AppendChunks(const std::span<const T> seq, std::vector<std::uint32_t>& out) {
        for (std::size_t pos = 0; pos < seq.size(); pos += kSplitHalf) {
            const std::size_t count = std::min(kSplitHalf, seq.size() - pos);
            const std::uint32_t chunk = NewChunk();
            std::copy_n(seq.begin() + static_cast<std::ptrdiff_t>(pos), count, ChunkBegin(chunk));
            chunk_size_[chunk] = static_cast<std::uint32_t>(count);
            AssignChunk(chunk, 0, count);
            out.push_back(chunk);
        }
    }

    void ReplaceChunks(const std::size_t first, const std::size_t last, const std::span<const T> seq) {
        for (std::size_t r = first; r < last; ++r) {
            chunk_size_[chunk_at_rank_[r]] = 0;
            free_chunks_.push_back(chunk_at_rank_[r]);
        }
        std::vector<std::uint32_t> fresh;
        AppendChunks(seq, fresh);
        chunk_at_rank_.erase(chunk_at_rank_.begin() + static_cast<std::ptrdiff_t>(first),
                             chunk_at_rank_.begin() + static_cast<std::ptrdiff_t>(last));
        chunk_at_rank_.insert(chunk_at_rank_.begin() + static_cast<std::ptrdiff_t>(first), fresh.begin(), fresh.end());
        if (chunk_at_rank_.empty()) chunk_at_rank_.push_back(NewChunk());
        RebuildIndex(first);
        if (!fresh.empty()) ShrinkFix(first);
        if (fresh.size() > 1) ShrinkFix(std::min(first + fresh.size() - 1, chunk_at_rank_.size() - 1));
        if (fresh.empty() && first > 0) ShrinkFix(first - 1);
    }

    void MergeNext(const std::size_t rank) {
        const std::uint32_t chunk = chunk_at_rank_[rank];
        const std::uint32_t next = chunk_at_rank_[rank + 1];
        const std::size_t old_size = chunk_size_[chunk];
        std::copy_n(ChunkBegin(next), chunk_size_[next], ChunkBegin(chunk) + old_size);
        chunk_size_[chunk] += chunk_size_[next];
        AssignChunk(chunk, old_size, chunk_size_[chunk]);
        RemoveChunk(rank + 1);
    }

    void RemoveChunk(const std::size_t rank) {
        const std::uint32_t chunk = chunk_at_rank_[rank];
        chunk_size_[chunk] = 0;
        free_chunks_.push_back(chunk);
        chunk_at_rank_.erase(chunk_at_rank_.begin() + static_cast<std::ptrdiff_t>(rank));
        RebuildIndex(rank);
    }

    void SplitChunk(const std::size_t rank) {
        const std::uint32_t chunk = chunk_at_rank_[rank];
        const std::uint32_t upper = NewChunk();
        const std::size_t moved = chunk_size_[chunk] - kSplitHalf;
        std::copy_n(ChunkBegin(chunk) + kSplitHalf, moved, ChunkBegin(upper));
        chunk_size_[chunk] = static_cast<std::uint32_t>(kSplitHalf);
        chunk_size_[upper] = static_cast<std::uint32_t>(moved);
        AssignChunk(upper, 0, moved);
        chunk_at_rank_.insert(chunk_at_rank_.begin() + static_cast<std::ptrdiff_t>(rank + 1), upper);
        RebuildIndex(rank + 1);
    }

    void ShrinkFix(const std::size_t rank) {
        if (chunk_at_rank_.size() == 1) return;
        const std::size_t size = chunk_size_[chunk_at_rank_[rank]];
        if (size == 0) {
            RemoveChunk(rank);
        } else if (size < kMergeBelow) {
            if (rank + 1 < chunk_at_rank_.size() && size + chunk_size_[chunk_at_rank_[rank + 1]] <= kMergedLimit) {
                MergeNext(rank);
            } else if (rank > 0 && chunk_size_[chunk_at_rank_[rank - 1]] + size <= kMergedLimit) {
                MergeNext(rank - 1);
            }
        }
    }

    void InsertAt(const std::size_t index, const T elem) {
        auto [rank, offset] = LocateInsert(index);
        if (chunk_size_[chunk_at_rank_[rank]] == kCapacity) {
            SplitChunk(rank);
            if (offset > kSplitHalf) {
                ++rank;
                offset -= kSplitHalf;
            }
        }
        const std::uint32_t chunk = chunk_at_rank_[rank];
        T* const base = ChunkBegin(chunk);
        const std::size_t old_size = chunk_size_[chunk];
        std::move_backward(base + offset, base + old_size, base + old_size + 1);
        base[offset] = elem;
        chunk_size_[chunk] = static_cast<std::uint32_t>(old_size + 1);
        chunk_of_elem_[elem] = chunk;
        FenwickAdd(rank, 1);
        ++size_;
    }

    void EraseAt(const std::size_t rank, const std::size_t offset) {
        const std::uint32_t chunk = chunk_at_rank_[rank];
        T* const base = ChunkBegin(chunk);
        const std::size_t old_size = chunk_size_[chunk];
        chunk_of_elem_[base[offset]] = kNoChunk;
        std::move(base + offset + 1, base + old_size, base + offset);
        chunk_size_[chunk] = static_cast<std::uint32_t>(old_size - 1);
        FenwickAdd(rank, -1);
        --size_;
        ShrinkFix(rank);
    }

    template <class Recorder>
    void InsertSpan(const std::size_t index, const std::span<const T> elems, Recorder&& rec) {
        if constexpr (raden::kIsDebug) {
            if (!(index <= size_)) [[unlikely]] {
                throw raden::util::Exception("順列区間挿入において、インデックスが範囲外です。size = " +
                                                 std::to_string(size_) + " index = " + std::to_string(index));
            }
        }
        if (elems.empty()) return;
        if (elems.size() == 1) {
            Insert(index, elems.front(), std::forward<Recorder>(rec));
            return;
        }
        if constexpr (raden::kIsDebug) {
            std::vector<T> sorted(elems.begin(), elems.end());
            std::sort(sorted.begin(), sorted.end());
            if (std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end()) [[unlikely]] {
                throw raden::util::Exception("順列区間挿入において、要素列に重複があります。");
            }
            for (const T elem : sorted) {
                if (!(elem.ToIndex() < chunk_of_elem_.size())) [[unlikely]] {
                    throw raden::util::Exception(
                        "順列区間挿入において、要素が最大要素値を超えています。max_elem_count = " +
                        std::to_string(chunk_of_elem_.size()) + " elem = " + raden::util::ToString(elem));
                }
                if (chunk_of_elem_[elem] != kNoChunk) [[unlikely]] {
                    throw raden::util::Exception("順列区間挿入において、既に存在する要素です。elem = " +
                                                     raden::util::ToString(elem));
                }
            }
        }

        InsertRangeAt(index, elems);

        rec.InsertRange(index, elems.begin(), elems.end());
    }

    void InsertRangeAt(const std::size_t index, const std::span<const T> elems) {
        const std::size_t k = elems.size();
        if (k == 0) return;
        auto [rank, offset] = LocateInsert(index);
        if (k <= kSplitHalf) {
            if (chunk_size_[chunk_at_rank_[rank]] + k > kCapacity) {
                SplitChunk(rank);
                if (offset > kSplitHalf) {
                    ++rank;
                    offset -= kSplitHalf;
                }
            }
            const std::uint32_t chunk = chunk_at_rank_[rank];
            T* const base = ChunkBegin(chunk);
            const std::size_t old_size = chunk_size_[chunk];
            std::move_backward(base + offset, base + old_size, base + old_size + k);
            std::copy(elems.begin(), elems.end(), base + offset);
            chunk_size_[chunk] = static_cast<std::uint32_t>(old_size + k);
            AssignChunk(chunk, offset, offset + k);
            FenwickAdd(rank, static_cast<std::ptrdiff_t>(k));
            size_ += k;
            return;
        }

        const std::uint32_t chunk = chunk_at_rank_[rank];
        const T* const base = ChunkBegin(chunk);
        std::vector<T>& seq = scratch_.repack;
        seq.assign(base, base + offset);
        seq.insert(seq.end(), elems.begin(), elems.end());
        seq.insert(seq.end(), base + offset, base + chunk_size_[chunk]);
        size_ += k;
        ReplaceChunks(rank, rank + 1, std::span<const T>(seq));
    }

    void EraseRangeAt(const std::size_t index, const std::size_t length) {
        const auto [first_rank, first_offset] = Locate(index);
        const auto [last_rank, last_offset] = Locate(index + length - 1);
        if (first_rank == last_rank) {
            const std::uint32_t chunk = chunk_at_rank_[first_rank];
            T* const base = ChunkBegin(chunk);
            const std::size_t old_size = chunk_size_[chunk];
            for (std::size_t off = first_offset; off <= last_offset; ++off) chunk_of_elem_[base[off]] = kNoChunk;
            std::move(base + last_offset + 1, base + old_size, base + first_offset);
            chunk_size_[chunk] = static_cast<std::uint32_t>(old_size - length);
            FenwickAdd(first_rank, -static_cast<std::ptrdiff_t>(length));
            size_ -= length;
            ShrinkFix(first_rank);
            return;
        }

        for (auto it = IteratorAt(index), last = std::next(it, static_cast<std::ptrdiff_t>(length)); it != last; ++it) {
            chunk_of_elem_[*it] = kNoChunk;
        }
        if (last_rank == first_rank + 1) {
            const std::uint32_t first_chunk = chunk_at_rank_[first_rank];
            const std::uint32_t last_chunk = chunk_at_rank_[last_rank];
            const std::size_t first_removed = chunk_size_[first_chunk] - first_offset;
            chunk_size_[first_chunk] = static_cast<std::uint32_t>(first_offset);
            FenwickAdd(first_rank, -static_cast<std::ptrdiff_t>(first_removed));
            T* const base = ChunkBegin(last_chunk);
            const std::size_t old_size = chunk_size_[last_chunk];
            std::move(base + last_offset + 1, base + old_size, base);
            chunk_size_[last_chunk] = static_cast<std::uint32_t>(old_size - last_offset - 1);
            FenwickAdd(last_rank, -static_cast<std::ptrdiff_t>(last_offset + 1));
            size_ -= length;
            ShrinkFix(last_rank);
            ShrinkFix(first_rank);
            return;
        }

        const T* const first_base = ChunkBegin(chunk_at_rank_[first_rank]);
        const T* const last_base = ChunkBegin(chunk_at_rank_[last_rank]);
        std::vector<T>& seq = scratch_.repack;
        seq.assign(first_base, first_base + first_offset);
        seq.insert(seq.end(), last_base + last_offset + 1, last_base + chunk_size_[chunk_at_rank_[last_rank]]);
        size_ -= length;
        ReplaceChunks(first_rank, last_rank + 1, std::span<const T>(seq));
    }

    void RebuildWithEraseInsert(const std::span<const std::pair<std::size_t, T>> erased,
                                const std::span<const std::pair<std::size_t, T>> inserted) {
        std::vector<T>& seq = scratch_.repack;
        seq.assign(begin(), end());
        for (const auto& [index, elem] : erased) chunk_of_elem_[elem] = kNoChunk;
        const auto at = [&seq](const std::size_t i) { return seq.begin() + static_cast<std::ptrdiff_t>(i); };
        if (!erased.empty()) {
            const std::size_t n = seq.size();
            std::size_t write = erased.front().first;
            for (std::size_t e = 0; e < erased.size(); ++e) {
                const std::size_t run_begin = erased[e].first + 1;
                const std::size_t run_end = e + 1 < erased.size() ? erased[e + 1].first : n;
                if (run_end == run_begin) continue;
                std::move(at(run_begin), at(run_end), at(write));
                write += run_end - run_begin;
            }
            seq.resize(write);
        }
        if (!inserted.empty()) {
            std::size_t read = seq.size();
            seq.resize(read + inserted.size());
            std::size_t write_end = seq.size();
            for (std::size_t j = inserted.size(); j > 0; --j) {
                const auto& [index, elem] = inserted[j - 1];
                const std::size_t count = write_end - index - 1;
                if (count > 0) {
                    std::move_backward(at(read - count), at(read), at(write_end));
                    read -= count;
                }
                seq[index] = elem;
                write_end = index;
            }
        }
        size_ = seq.size();
        ReplaceChunks(0, chunk_at_rank_.size(), std::span<const T>(seq));
    }

    void CheckEraseInsert(const std::span<const std::pair<std::size_t, T>> erased,
                          const std::span<const std::pair<std::size_t, T>> inserted) const {
        for (std::size_t i = 0; i < erased.size(); ++i) {
            const auto [index, elem] = erased[i];
            if (!((i <= 0 || erased[i - 1].first < index) && index < size_ && (*this)[index] == elem)) [[unlikely]] {
                throw raden::util::Exception(
                    "順列の一括削除挿入において、削除する要素の旧位置が不正です。index = " + std::to_string(index) +
                    " elem = " + raden::util::ToString(elem));
            }
        }
        std::vector<T> erased_elems;
        for (const auto& [index, elem] : erased) erased_elems.push_back(elem);
        std::sort(erased_elems.begin(), erased_elems.end());
        std::vector<T> inserted_elems;
        const std::size_t final_size = size_ - erased.size() + inserted.size();
        for (std::size_t i = 0; i < inserted.size(); ++i) {
            const auto [index, elem] = inserted[i];
            if (!((i <= 0 || inserted[i - 1].first < index) && index < final_size)) [[unlikely]] {
                throw raden::util::Exception("順列の一括削除挿入において、挿入位置が不正です。index = " +
                                                 std::to_string(index));
            }
            if (!(elem.ToIndex() < chunk_of_elem_.size())) [[unlikely]] {
                throw raden::util::Exception(
                    "順列の一括削除挿入において、要素が最大要素値を超えています。max_elem_count = " +
                    std::to_string(chunk_of_elem_.size()) + " elem = " + raden::util::ToString(elem));
            }
            if (chunk_of_elem_[elem] != kNoChunk && !std::binary_search(erased_elems.begin(), erased_elems.end(), elem))
                [[unlikely]] {
                throw raden::util::Exception("順列の一括削除挿入において、既に存在する要素です。elem = " +
                                                 raden::util::ToString(elem));
            }
            inserted_elems.push_back(elem);
        }
        std::sort(inserted_elems.begin(), inserted_elems.end());
        if (std::adjacent_find(inserted_elems.begin(), inserted_elems.end()) != inserted_elems.end()) [[unlikely]] {
            throw raden::util::Exception("順列の一括削除挿入において、挿入する要素に重複があります。");
        }
    }

    std::vector<T> elems_;
    std::vector<std::uint32_t> chunk_size_;
    std::vector<std::uint32_t> rank_of_chunk_;
    std::vector<std::uint32_t> chunk_at_rank_;
    std::vector<std::uint32_t> fenwick_;
    std::vector<std::uint32_t> free_chunks_;
    std::size_t fenwick_top_bit_ = 0;
    std::size_t size_ = 0;
    raden::util::IdVector<T, std::uint32_t> chunk_of_elem_;
    Scratch scratch_;
};

}  // namespace raden::cbls::detail

#endif  // RADEN_CBLS_DETAIL_CHUNKED_ORDERED_STORAGE_H
