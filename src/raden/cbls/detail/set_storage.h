#ifndef RADEN_CBLS_DETAIL_SET_STORAGE_H
#define RADEN_CBLS_DETAIL_SET_STORAGE_H

#include <algorithm>
#include <cstddef>
#include <span>
#include <vector>

#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/func.h"
#include "raden/util/traits.h"

namespace raden::cbls::detail {
template <raden::util::StrongIdType T>
class SetStorage {
   public:
    SetStorage() = default;

    explicit SetStorage(const std::vector<T>& data) : data_(data) {
        std::sort(data_.begin(), data_.end());

        for (std::size_t i = 1; i < data_.size(); ++i) {
            if (data_[i - 1] == data_[i]) [[unlikely]] {
                throw raden::util::Exception("集合データに重複が含まれています。elem = " +
                                                 raden::util::ToString(data_[i]));
            }
        }
    }

    std::size_t size() const { return data_.size(); }

    bool empty() const { return data_.empty(); }

    const T& front() const noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            raden::util::CheckEmpty(data_);
        }
        return data_.front();
    }

    const T& back() const noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            raden::util::CheckEmpty(data_);
        }
        return data_.back();
    }

    const T& operator[](std::size_t i) const noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            raden::util::CheckInvalid(i, data_.size());
        }
        return data_[i];
    }

    auto begin() const { return data_.begin(); }

    auto end() const { return data_.end(); }

    auto cbegin() const noexcept { return data_.cbegin(); }

    auto cend() const noexcept { return data_.cend(); }

    auto rbegin() const { return data_.rbegin(); }

    auto rend() const { return data_.rend(); }

    auto IteratorAt(std::size_t i) const noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            raden::util::CheckInvalid(i, data_.size() + 1);
        }
        return data_.begin() + static_cast<std::ptrdiff_t>(i);
    }

    std::size_t Rank(const T elem) const noexcept { return LowerBoundIndex(elem); }

    std::size_t NthAbsent(const std::size_t rank) const noexcept {
        std::size_t lo = 0;
        std::size_t hi = data_.size();
        while (lo < hi) {
            const std::size_t mid = lo + (hi - lo) / 2;
            if (data_[mid].ToIndex() - mid <= rank) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        return rank + lo;
    }

    bool contains(const T elem) const noexcept {
        const std::size_t i = LowerBoundIndex(elem);
        return i < data_.size() && data_[i] == elem;
    }

    bool operator==(const SetStorage& other) const noexcept { return data_ == other.data_; }

    void InsertElem(const T elem) {
        auto it = data_.begin() + static_cast<std::ptrdiff_t>(LowerBoundIndex(elem));

        if constexpr (raden::kIsDebug) {
            if (it != data_.end() && *it == elem) [[unlikely]] {
                throw raden::util::Exception("集合挿入において、既に存在する要素です。elem = " +
                                                 raden::util::ToString(elem));
            }
        }

        data_.insert(it, elem);
    }

    void EraseElem(const T elem) {
        auto it = data_.begin() + static_cast<std::ptrdiff_t>(LowerBoundIndex(elem));

        if constexpr (raden::kIsDebug) {
            if (it == data_.end() || *it != elem) [[unlikely]] {
                throw raden::util::Exception("集合削除において、存在しない要素です。elem = " +
                                                 raden::util::ToString(elem));
            }
        }

        data_.erase(it);
    }

    void InsertSortedRange(std::span<const T> elems) {
        if constexpr (raden::kIsDebug) {
            if (std::adjacent_find(elems.begin(), elems.end()) != elems.end()) [[unlikely]] {
                throw raden::util::Exception("集合一括挿入において、要素列に重複があります。");
            }
            for (const T elem : elems) {
                if (std::binary_search(data_.begin(), data_.end(), elem)) [[unlikely]] {
                    throw raden::util::Exception("集合一括挿入において、既に存在する要素です。elem = " +
                                                     raden::util::ToString(elem));
                }
            }
        }

        const std::size_t n = data_.size();
        data_.resize(n + elems.size());
        T* const data = data_.data();
        std::size_t unmoved_end = n;
        std::size_t write_end = data_.size();
        for (auto it = elems.rbegin(); it != elems.rend(); ++it) {
            const T elem = *it;
            if (unmoved_end > 0 && elem < data[unmoved_end - 1]) {
                const std::size_t first_greater = GallopUpperBoundBackward(data, unmoved_end, elem);
                std::move_backward(data + first_greater, data + unmoved_end, data + write_end);
                write_end -= unmoved_end - first_greater;
                unmoved_end = first_greater;
            }
            data[--write_end] = elem;
        }
    }

    void EraseSortedRange(std::span<const T> elems) {
        if constexpr (raden::kIsDebug) {
            if (std::adjacent_find(elems.begin(), elems.end()) != elems.end()) [[unlikely]] {
                throw raden::util::Exception("集合一括削除において、要素列に重複があります。");
            }
            for (const T elem : elems) {
                if (!std::binary_search(data_.begin(), data_.end(), elem)) [[unlikely]] {
                    throw raden::util::Exception("集合一括削除において、存在しない要素です。elem = " +
                                                     raden::util::ToString(elem));
                }
            }
        }

        const std::size_t n = data_.size();
        T* const data = data_.data();
        std::size_t read = static_cast<std::size_t>(std::lower_bound(data, data + n, elems.front()) - data);
        std::size_t write = read;
        for (const T elem : elems) {
            if (data[read] != elem) {
                const std::size_t found = GallopFindForward(data, read, n, elem);
                std::move(data + read, data + found, data + write);
                write += found - read;
                read = found;
            }
            ++read;
        }
        std::move(data + read, data + n, data + write);
        data_.resize(write + (n - read));
    }

   private:
    static std::size_t GallopUpperBoundBackward(const T* data, std::size_t end, const T elem) {
        std::size_t bound = 1;
        while (bound <= end && elem < data[end - bound]) bound *= 2;
        const std::size_t first = bound > end ? 0 : end - bound;
        const std::size_t last = end - bound / 2;
        return static_cast<std::size_t>(std::upper_bound(data + first, data + last, elem) - data);
    }

    static std::size_t GallopFindForward(const T* data, std::size_t begin, std::size_t end, const T elem) {
        std::size_t bound = 1;
        while (begin + bound <= end && data[begin + bound - 1] < elem) bound *= 2;
        const std::size_t first = begin + bound / 2;
        const std::size_t last = std::min(end, begin + bound);
        return static_cast<std::size_t>(std::lower_bound(data + first, data + last, elem) - data);
    }

    std::size_t LowerBoundIndex(const T elem) const noexcept {
        std::size_t n = data_.size();
        if (n == 0) return 0;
        const T* base = data_.data();
        while (n > 1) {
            const std::size_t half = n / 2;
            base = base[half] < elem ? base + half : base;
            n -= half;
        }
        return static_cast<std::size_t>(base - data_.data()) + (*base < elem ? 1 : 0);
    }

    std::vector<T> data_;
};
}  // namespace raden::cbls::detail

#endif  // RADEN_CBLS_DETAIL_SET_STORAGE_H
