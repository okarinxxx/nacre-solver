#ifndef NACRE_CBLS_DETAIL_RECORDED_OPERATION_BYTES_H
#define NACRE_CBLS_DETAIL_RECORDED_OPERATION_BYTES_H

#include <array>
#include <bit>
#include <cstddef>
#include <cstring>
#include <span>
#include <type_traits>
#include <vector>

#include "nacre/definition.h"
#include "nacre/util/exception.h"

namespace nacre::cbls::detail {
struct OperationHashes {
    std::size_t forward = 0;
    std::size_t inverse = 0;
};

template <class T>
inline constexpr bool kIsSpan = false;
template <class U, std::size_t N>
inline constexpr bool kIsSpan<std::span<U, N>> = true;

class RecordedOperationBytes {
   public:
    std::size_t size() const noexcept { return bytes_.size(); }

    template <class T>
        requires(std::is_trivially_copyable_v<T> && !kIsSpan<T> && !std::is_pointer_v<T>)
    void Append(const T& value) {
        const std::size_t offset = bytes_.size();
        bytes_.resize(offset + sizeof(T));
        std::memcpy(bytes_.data() + offset, &value, sizeof(T));
    }

    template <class T>
        requires std::is_trivially_copyable_v<T>
    void Append(std::span<const T> values) {
        if (values.empty()) return;
        const std::size_t offset = bytes_.size();
        bytes_.resize(offset + values.size_bytes());
        std::memcpy(bytes_.data() + offset, values.data(), values.size_bytes());
    }

    std::span<const std::byte> Slice(std::size_t offset, std::size_t count) const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            if (!(offset <= bytes_.size() && count <= bytes_.size() - offset)) [[unlikely]] {
                throw nacre::util::Exception("記録した操作の範囲がバイト列に収まりません。");
            }
        }
        return {bytes_.data() + offset, count};
    }

    void Truncate(std::size_t count) noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            if (!(count <= bytes_.size())) [[unlikely]] {
                throw nacre::util::Exception("記録した操作のバイト列を今の長さより長くは縮められません。");
            }
        }
        bytes_.resize(count);
    }

    void clear() noexcept { bytes_.clear(); }

    void swap(RecordedOperationBytes& other) noexcept { bytes_.swap(other.bytes_); }

   private:
    std::vector<std::byte> bytes_;
};

class RecordedOperationReader {
   public:
    explicit RecordedOperationReader(std::span<const std::byte> bytes) noexcept : bytes_(bytes) {}

    template <class T>
        requires(std::is_trivially_copyable_v<T> && !kIsSpan<T> && !std::is_pointer_v<T>)
    T Read() noexcept(!nacre::kIsDebug) {
        CheckRemaining(1, sizeof(T));
        std::array<std::byte, sizeof(T)> raw;
        std::memcpy(raw.data(), bytes_.data() + position_, sizeof(T));
        position_ += sizeof(T);
        return std::bit_cast<T>(raw);
    }

    template <class T>
        requires std::is_trivially_copyable_v<T>
    void ReadInto(std::vector<T>& out, std::size_t count) {
        CheckRemaining(count, sizeof(T));
        out.resize(count);
        if (count != 0) std::memcpy(out.data(), bytes_.data() + position_, count * sizeof(T));
        position_ += count * sizeof(T);
    }

    bool AtEnd() const noexcept { return position_ == bytes_.size(); }

   private:
    void CheckRemaining([[maybe_unused]] std::size_t count, [[maybe_unused]] std::size_t element_size) const
        noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            if (!(count <= (bytes_.size() - position_) / element_size)) [[unlikely]] {
                throw nacre::util::Exception("記録した操作のバイト列を末尾を越えて読もうとしました。");
            }
        }
    }

    std::span<const std::byte> bytes_;
    std::size_t position_ = 0;
};
}  // namespace nacre::cbls::detail

#endif  // NACRE_CBLS_DETAIL_RECORDED_OPERATION_BYTES_H
