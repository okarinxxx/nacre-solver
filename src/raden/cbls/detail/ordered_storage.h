#ifndef RADEN_CBLS_DETAIL_ORDERED_STORAGE_H
#define RADEN_CBLS_DETAIL_ORDERED_STORAGE_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "raden/cbls/key_space.h"
#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/func.h"
#include "raden/util/id_vector.h"
#include "raden/util/strong_id.h"

namespace raden::cbls::detail {
struct NoRecorder {
    template <class... Args>
    void Move(Args&&...) const noexcept {}
    template <class... Args>
    void MoveRange(Args&&...) const noexcept {}
    template <class... Args>
    void Swap(Args&&...) const noexcept {}
    template <class... Args>
    void Reverse(Args&&...) const noexcept {}
    template <class... Args>
    void Insert(Args&&...) const noexcept {}
    template <class... Args>
    void Erase(Args&&...) const noexcept {}
    template <class... Args>
    void InsertRange(Args&&...) const noexcept {}
    template <class... Args>
    void EraseRange(Args&&...) const noexcept {}
    template <class... Args>
    void EraseInsert(Args&&...) const noexcept {}
};

template <class T>
bool IsInPlaceReplacement(const std::span<const std::pair<std::size_t, T>> erased,
                          const std::span<const std::pair<std::size_t, T>> inserted) noexcept {
    return erased.size() == inserted.size() &&
           std::equal(erased.begin(), erased.end(), inserted.begin(),
                      [](const auto& lhs, const auto& rhs) { return lhs.first == rhs.first; });
}

template <raden::util::StrongIdType T>
class OrderedStorage {
    static constexpr std::uint32_t kNoSlot = std::numeric_limits<std::uint32_t>::max();

   public:
    static constexpr std::size_t kInvalidPos = std::numeric_limits<std::size_t>::max();

    static constexpr std::size_t kMaxElemCount = std::size_t{std::numeric_limits<std::uint32_t>::max()} - 1;

    OrderedStorage() = default;

    OrderedStorage(const KeySpace<T>& key_space, const std::vector<T>& data) : OrderedStorage(key_space.size(), data) {}

    explicit OrderedStorage(const KeySpace<T>& key_space) : OrderedStorage(key_space.size()) {}

    std::size_t size() const { return sequence_.size(); }

    bool empty() const { return sequence_.empty(); }

    std::size_t GetMaxElemCount() const { return positions_.size(); }

    void AlignElemBound(const std::size_t element_count) {
        if (!(element_count <= kMaxElemCount)) [[unlikely]] {
            throw raden::util::Exception("要素の上限が扱える上限を超えています。element_count = " +
                                             std::to_string(element_count) + " max = " + std::to_string(kMaxElemCount));
        }
        if constexpr (raden::kIsDebug) {
            for (const T& elem : sequence_) {
                if (!(elem.ToIndex() < element_count)) [[unlikely]] {
                    throw raden::util::Exception(
                        "要素の上限より大きい要素が在籍しています。elem = " + elem.ToString() +
                        " element_count = " + std::to_string(element_count));
                }
            }
        }
        positions_.resize(element_count, kNoSlot);
    }

    const T& front() const noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            raden::util::CheckEmpty(sequence_);
        }
        return sequence_.front();
    }

    const T& back() const noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            raden::util::CheckEmpty(sequence_);
        }
        return sequence_.back();
    }

    const T& operator[](std::size_t i) const noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            raden::util::CheckInvalid(i, sequence_.size());
        }
        return sequence_[i];
    }

    auto begin() const { return sequence_.begin(); }

    auto end() const { return sequence_.end(); }

    auto cbegin() const noexcept { return sequence_.cbegin(); }

    auto cend() const noexcept { return sequence_.cend(); }

    auto rbegin() const { return sequence_.rbegin(); }

    auto rend() const { return sequence_.rend(); }

    auto IteratorAt(const std::size_t i) const noexcept { return sequence_.begin() + static_cast<std::ptrdiff_t>(i); }

    bool contains(const T elem) const noexcept {
        const std::size_t elem_index = elem.ToIndex();
        if (elem_index >= positions_.size()) {
            return false;
        }
        return positions_[elem] != kNoSlot;
    }

    std::size_t GetPosition(const T& key) const noexcept(!raden::kIsDebug) {
        const std::uint32_t pos = positions_[key];
        return pos == kNoSlot ? kInvalidPos : pos;
    }

    template <class Recorder>
    void Move(std::size_t src, std::size_t dst, Recorder&& rec) {
        if constexpr (raden::kIsDebug) {
            const std::size_t n = sequence_.size();
            if (!(src < n && dst < n)) [[unlikely]] {
                throw raden::util::Exception(
                    "順列操作において、インデックスが範囲外です。size = " + std::to_string(n) +
                    " src = " + std::to_string(src) + " dst = " + std::to_string(dst));
            }
        }
        if (src == dst) return;

        auto first = sequence_.begin();
        const T moved_key = sequence_[src];
        if (src < dst) {
            std::rotate(first + src, first + src + 1, first + dst + 1);

            RenumberPositions(src, dst);
            positions_[moved_key] = static_cast<std::uint32_t>(dst);
        } else {
            std::rotate(first + dst, first + src, first + src + 1);

            RenumberPositions(dst + 1, src + 1);
            positions_[moved_key] = static_cast<std::uint32_t>(dst);
        }

        rec.Move(moved_key, src, dst);
    }

    template <class Recorder>
    void MoveRange(std::size_t src, std::size_t len, std::size_t dst, Recorder&& rec) {
        if constexpr (raden::kIsDebug) {
            const std::size_t n = sequence_.size();
            if (!(len != 0 && src < n && len <= n - src && dst <= n - len)) [[unlikely]] {
                throw raden::util::Exception("順列範囲移動において、インデックスが範囲外です。size = " +
                                                 std::to_string(n) + " src = " + std::to_string(src) +
                                                 " len = " + std::to_string(len) + " dst = " + std::to_string(dst));
            }
        }
        if (src == dst) return;
        if (len == 1) {
            Move(src, dst, std::forward<Recorder>(rec));
            return;
        }

        auto first = sequence_.begin();
        const T first_elem = sequence_[src];
        if (src < dst) {
            std::rotate(first + src, first + src + len, first + dst + len);

            RenumberPositions(src, dst + len);
        } else {
            std::rotate(first + dst, first + src, first + src + len);

            RenumberPositions(dst, src + len);
        }

        rec.MoveRange(first_elem, src, dst, len);
    }

    template <class Recorder>
    void Swap(std::size_t pos1, std::size_t pos2, Recorder&& rec) {
        if constexpr (raden::kIsDebug) {
            const std::size_t n = sequence_.size();
            if (!(pos1 < n && pos2 < n)) [[unlikely]] {
                throw raden::util::Exception(
                    "順列スワップにおいて、インデックスが範囲外です。size = " + std::to_string(n) +
                    " pos1 = " + std::to_string(pos1) + " pos2 = " + std::to_string(pos2));
            }
        }
        if (pos1 == pos2) return;

        const T elem1 = sequence_[pos1];
        const T elem2 = sequence_[pos2];
        std::swap(sequence_[pos1], sequence_[pos2]);
        positions_[elem1] = static_cast<std::uint32_t>(pos2);
        positions_[elem2] = static_cast<std::uint32_t>(pos1);

        rec.Swap(elem1, elem2, pos1, pos2);
    }

    template <class Recorder>
    void Reverse(std::size_t start, std::size_t end, Recorder&& rec) {
        if constexpr (raden::kIsDebug) {
            const std::size_t n = sequence_.size();
            if (!(start < n && end < n)) [[unlikely]] {
                throw raden::util::Exception(
                    "順列反転において、インデックスが範囲外です。size = " + std::to_string(n) +
                    " start = " + std::to_string(start) + " end = " + std::to_string(end));
            }
        }
        if (start >= end) return;

        std::reverse(sequence_.begin() + start, sequence_.begin() + end + 1);
        RenumberPositions(start, end + 1);

        rec.Reverse(start, end);
    }

    template <class Recorder>
    void Insert(std::size_t index, const T elem, Recorder&& rec) {
        const std::size_t n = sequence_.size();

        if constexpr (raden::kIsDebug) {
            const std::size_t elem_index = elem.ToIndex();

            if (!(index <= n)) [[unlikely]] {
                throw raden::util::Exception("順列挿入において、インデックスが範囲外です。size = " +
                                                 std::to_string(n) + " index = " + std::to_string(index));
            }

            if (!(elem_index < positions_.size())) [[unlikely]] {
                throw raden::util::Exception("順列挿入において、要素が最大要素値を超えています。max_elem_count = " +
                                                 std::to_string(positions_.size()) +
                                                 " elem = " + raden::util::ToString(elem));
            }

            if (positions_[elem] != kNoSlot) [[unlikely]] {
                throw raden::util::Exception("順列挿入において、既に存在する要素です。elem = " +
                                                 raden::util::ToString(elem));
            }
        }

        sequence_.insert(sequence_.begin() + index, elem);

        RenumberPositions(index + 1, n + 1);

        positions_[elem] = static_cast<std::uint32_t>(index);

        rec.Insert(elem, index);
    }

    template <class Recorder>
    void Erase(const T elem, Recorder&& rec) {
        if constexpr (raden::kIsDebug) {
            const std::size_t elem_index = elem.ToIndex();

            if (!(elem_index < positions_.size())) [[unlikely]] {
                throw raden::util::Exception("順列削除において、要素が最大要素値を超えています。max_elem_count = " +
                                                 std::to_string(positions_.size()) +
                                                 " elem = " + raden::util::ToString(elem));
            }

            if (positions_[elem] == kNoSlot) [[unlikely]] {
                throw raden::util::Exception("順列削除において、存在しない要素です。elem = " +
                                                 raden::util::ToString(elem));
            }
        }

        const std::size_t index = positions_[elem];
        const std::size_t n = sequence_.size();

        sequence_.erase(sequence_.begin() + index);

        RenumberPositions(index, n - 1);

        positions_[elem] = kNoSlot;

        rec.Erase(elem, index);
    }

    template <std::forward_iterator It, class Recorder>
    void InsertRange(std::size_t index, It first, It last, Recorder&& rec) {
        const std::size_t n = sequence_.size();
        const std::size_t k = static_cast<std::size_t>(std::distance(first, last));
        if constexpr (raden::kIsDebug) {
            if (!(index <= n)) [[unlikely]] {
                throw raden::util::Exception("順列区間挿入において、インデックスが範囲外です。size = " +
                                                 std::to_string(n) + " index = " + std::to_string(index));
            }
        }
        if (k == 0) return;
        if (k == 1) {
            Insert(index, *first, std::forward<Recorder>(rec));
            return;
        }

        if constexpr (raden::kIsDebug) {
            std::vector<T> sorted(first, last);
            std::sort(sorted.begin(), sorted.end());
            if (std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end()) [[unlikely]] {
                throw raden::util::Exception("順列区間挿入において、要素列に重複があります。");
            }
            for (const T elem : sorted) {
                if (!(elem.ToIndex() < positions_.size())) [[unlikely]] {
                    throw raden::util::Exception(
                        "順列区間挿入において、要素が最大要素値を超えています。max_elem_count = " +
                        std::to_string(positions_.size()) + " elem = " + raden::util::ToString(elem));
                }
                if (positions_[elem] != kNoSlot) [[unlikely]] {
                    throw raden::util::Exception("順列区間挿入において、既に存在する要素です。elem = " +
                                                     raden::util::ToString(elem));
                }
            }
        }

        sequence_.insert(sequence_.begin() + static_cast<std::ptrdiff_t>(index), first, last);
        RenumberPositions(index, n + k);

        rec.InsertRange(index, first, last);
    }

    template <class Recorder>
    void EraseRange(std::size_t index, std::size_t length, Recorder&& rec) {
        const std::size_t n = sequence_.size();
        if constexpr (raden::kIsDebug) {
            if (!(index <= n && length <= n - index)) [[unlikely]] {
                throw raden::util::Exception("順列区間削除において、区間が範囲外です。size = " + std::to_string(n) +
                                                 " index = " + std::to_string(index) +
                                                 " length = " + std::to_string(length));
            }
        }
        if (length == 0) return;
        if (length == 1) {
            Erase(sequence_[index], std::forward<Recorder>(rec));
            return;
        }

        const auto first = sequence_.begin() + static_cast<std::ptrdiff_t>(index);
        const auto last = first + static_cast<std::ptrdiff_t>(length);
        rec.EraseRange(index, first, last);
        for (auto it = first; it != last; ++it) {
            positions_[*it] = kNoSlot;
        }
        sequence_.erase(first, last);
        RenumberPositions(index, n - length);
    }

    template <class Recorder>
    void EraseInsert(const std::span<const std::pair<std::size_t, T>> erased,
                     const std::span<const std::pair<std::size_t, T>> inserted, Recorder&& rec) {
        if (erased.size() + inserted.size() <= 1) {
            if (!erased.empty()) Erase(erased.front().second, std::forward<Recorder>(rec));
            if (!inserted.empty()) Insert(inserted.front().first, inserted.front().second, std::forward<Recorder>(rec));
            return;
        }
        const std::size_t n = sequence_.size();
        if constexpr (raden::kIsDebug) CheckEraseInsert(erased, inserted);

        if (IsInPlaceReplacement(erased, inserted)) {
            for (const auto& [index, elem] : erased) positions_[elem] = kNoSlot;
            for (const auto& [index, elem] : inserted) {
                sequence_[index] = elem;
                positions_[elem] = static_cast<std::uint32_t>(index);
            }
            rec.EraseInsert(erased, inserted);
            return;
        }

        std::size_t first_changed = n;
        if (!erased.empty()) first_changed = CompactAroundErased(erased, n);
        if (!inserted.empty()) {
            OpenGapsForInserted(inserted);
            first_changed = std::min(first_changed, inserted.front().first);
        }
        RenumberPositions(first_changed, sequence_.size());

        rec.EraseInsert(erased, inserted);
    }

    bool operator==(const OrderedStorage<T>& other) const noexcept {
        return positions_.size() == other.positions_.size() && sequence_ == other.sequence_;
    }

   protected:
    OrderedStorage(const std::size_t key_space_size, const std::vector<T>& data)
        : sequence_(data), positions_(CheckedKeySpaceSize(key_space_size), kNoSlot) {
        std::vector<bool> seen(key_space_size, false);
        for (const T elem : sequence_) {
            const std::size_t elem_index = elem.ToIndex();

            if (!(elem_index < key_space_size)) [[unlikely]] {
                throw raden::util::Exception("順列データがキー空間に属さない要素を含んでいます。key_space_size = " +
                                                 std::to_string(key_space_size) +
                                                 " elem = " + raden::util::ToString(elem));
            }

            if (seen[elem_index]) [[unlikely]] {
                throw raden::util::Exception("不正な順列データが含まれています（重複）。elem = " +
                                                 raden::util::ToString(elem));
            }
            seen[elem_index] = true;
        }

        RenumberPositions(0, sequence_.size());
    }

   private:
    explicit OrderedStorage(const std::size_t key_space_size)
        : sequence_(CheckedKeySpaceSize(key_space_size)), positions_(key_space_size) {
        for (const T key : positions_.GetKeys()) {
            sequence_[key.ToIndex()] = key;
            positions_[key] = static_cast<std::uint32_t>(key.ToIndex());
        }
    }

    void RenumberPositions(const std::size_t first, const std::size_t last) {
        // 逆引きへの書き込みが記憶域の先頭を書き換えないことを MSVC は示せないので、先頭をループの外で読む
        const T* const sequence = sequence_.data();
        std::uint32_t* const positions = positions_.data();
        for (std::size_t i = first; i < last; ++i) positions[sequence[i].ToIndex()] = static_cast<std::uint32_t>(i);
    }

    auto SequenceAt(const std::size_t i) { return sequence_.begin() + static_cast<std::ptrdiff_t>(i); }

    std::size_t CompactAroundErased(const std::span<const std::pair<std::size_t, T>> erased, const std::size_t n) {
        const std::size_t first_erased = erased.front().first;
        std::size_t write = first_erased;
        for (std::size_t e = 0; e < erased.size(); ++e) {
            positions_[erased[e].second] = kNoSlot;
            const std::size_t run_begin = erased[e].first + 1;
            const std::size_t run_end = e + 1 < erased.size() ? erased[e + 1].first : n;
            if (run_end == run_begin) continue;
            std::move(SequenceAt(run_begin), SequenceAt(run_end), SequenceAt(write));
            write += run_end - run_begin;
        }
        sequence_.resize(write);
        return first_erased;
    }

    void OpenGapsForInserted(const std::span<const std::pair<std::size_t, T>> inserted) {
        std::size_t read = sequence_.size();
        sequence_.resize(read + inserted.size());
        std::size_t write_end = sequence_.size();
        for (std::size_t j = inserted.size(); j > 0; --j) {
            const auto& [index, elem] = inserted[j - 1];
            const std::size_t count = write_end - index - 1;
            if (count > 0) {
                std::move_backward(SequenceAt(read - count), SequenceAt(read), SequenceAt(write_end));
                read -= count;
            }
            sequence_[index] = elem;
            write_end = index;
        }
    }

    static std::size_t CheckedKeySpaceSize(const std::size_t key_space_size) {
        if (!(key_space_size <= kMaxElemCount)) [[unlikely]] {
            throw raden::util::Exception(
                "順列のキー空間の要素数が上限を超えています。key_space_size = " + std::to_string(key_space_size) +
                " max = " + std::to_string(kMaxElemCount));
        }
        return key_space_size;
    }

    void CheckEraseInsert(const std::span<const std::pair<std::size_t, T>> erased,
                          const std::span<const std::pair<std::size_t, T>> inserted) const {
        const std::size_t n = sequence_.size();
        for (std::size_t i = 0; i < erased.size(); ++i) {
            const auto [index, elem] = erased[i];
            if (!((i <= 0 || erased[i - 1].first < index) && index < n && sequence_[index] == elem)) [[unlikely]] {
                throw raden::util::Exception(
                    "順列の一括削除挿入において、削除する要素の旧位置が不正です。index = " + std::to_string(index) +
                    " elem = " + raden::util::ToString(elem));
            }
        }
        std::vector<T> erased_elems;
        for (const auto& [index, elem] : erased) erased_elems.push_back(elem);
        std::sort(erased_elems.begin(), erased_elems.end());
        std::vector<T> inserted_elems;
        const std::size_t final_size = n - erased.size() + inserted.size();
        for (std::size_t i = 0; i < inserted.size(); ++i) {
            const auto [index, elem] = inserted[i];
            if (!((i <= 0 || inserted[i - 1].first < index) && index < final_size)) [[unlikely]] {
                throw raden::util::Exception("順列の一括削除挿入において、挿入位置が不正です。index = " +
                                                 std::to_string(index));
            }
            if (!(elem.ToIndex() < positions_.size())) [[unlikely]] {
                throw raden::util::Exception(
                    "順列の一括削除挿入において、要素が最大要素値を超えています。max_elem_count = " +
                    std::to_string(positions_.size()) + " elem = " + raden::util::ToString(elem));
            }
            if (positions_[elem] != kNoSlot && !std::binary_search(erased_elems.begin(), erased_elems.end(), elem))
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

    std::vector<T> sequence_;
    raden::util::IdVector<T, std::uint32_t> positions_;
};
}  // namespace raden::cbls::detail

#endif  // RADEN_CBLS_DETAIL_ORDERED_STORAGE_H
