#ifndef NACRE_UTIL_EPOCH_FLAG_SET_H
#define NACRE_UTIL_EPOCH_FLAG_SET_H

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/strong_id.h"

namespace nacre::util {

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

    void Set(const Index index) noexcept(!nacre::kIsDebug) { flags_[Position(index)] = epoch_; }

    void Reset(const Index index) noexcept(!nacre::kIsDebug) { flags_[Position(index)] = 0; }

    [[nodiscard]] bool Test(const Index index) const noexcept(!nacre::kIsDebug) {
        return flags_[Position(index)] == epoch_;
    }

    struct RawMarks {
        std::uint32_t* flags;
        std::uint32_t epoch;
    };
    RawMarks Raw() noexcept { return {flags_.data(), epoch_}; }

   private:
    std::size_t Position(const Index index) const noexcept(!nacre::kIsDebug) {
        if constexpr (StrongIdType<Index>) {
            if constexpr (nacre::kIsDebug) nacre::util::CheckInvalid(index, flags_.size());
            return index.ToIndex();
        } else {
            const auto position = static_cast<std::size_t>(index);
            if constexpr (nacre::kIsDebug) nacre::util::CheckInvalid(position, flags_.size());
            return position;
        }
    }

    std::uint32_t epoch_ = 1;
    std::vector<std::uint32_t> flags_;
};

}  // namespace nacre::util

#endif  // NACRE_UTIL_EPOCH_FLAG_SET_H
