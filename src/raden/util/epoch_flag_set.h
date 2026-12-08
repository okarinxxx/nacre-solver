#ifndef RADEN_UTIL_EPOCH_FLAG_SET_H
#define RADEN_UTIL_EPOCH_FLAG_SET_H

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/strong_id.h"

namespace raden::util {

template <class T>
concept EpochFlagIndex = StrongIdType<T> || (std::integral<T> && !std::same_as<T, bool>);

template <EpochFlagIndex Index>
class EpochFlagSet {
   public:
    EpochFlagSet() = default;

    explicit EpochFlagSet(std::size_t size) { Resize(size); }

    void Resize(std::size_t size) {
        epoch_ = 1;
        flags_.resize(size, 0);
        std::fill(flags_.begin(), flags_.end(), 0);
    }

    std::size_t Size() const noexcept { return flags_.size(); }

    void Clear() noexcept {
        if (epoch_ == std::numeric_limits<std::uint32_t>::max()) [[unlikely]] {
            epoch_ = 1;
            std::fill(flags_.begin(), flags_.end(), 0);
        } else {
            ++epoch_;
        }
    }

    void Set(const Index index) noexcept(!raden::kIsDebug) { flags_[Position(index)] = epoch_; }

    void Reset(const Index index) noexcept(!raden::kIsDebug) { flags_[Position(index)] = 0; }

    [[nodiscard]] bool Test(const Index index) const noexcept(!raden::kIsDebug) {
        return flags_[Position(index)] == epoch_;
    }

    struct RawMarks {
        std::uint32_t* flags;
        std::uint32_t epoch;
    };
    RawMarks Raw() noexcept { return {flags_.data(), epoch_}; }

   private:
    std::size_t Position(const Index index) const noexcept(!raden::kIsDebug) {
        if constexpr (StrongIdType<Index>) {
            if constexpr (raden::kIsDebug) raden::util::CheckInvalid(index, flags_.size());
            return index.ToIndex();
        } else {
            const auto position = static_cast<std::size_t>(index);
            if constexpr (raden::kIsDebug) raden::util::CheckInvalid(position, flags_.size());
            return position;
        }
    }

    std::uint32_t epoch_ = 1;
    std::vector<std::uint32_t> flags_;
};

}  // namespace raden::util

#endif  // RADEN_UTIL_EPOCH_FLAG_SET_H
