#ifndef NACRE_CBLS_DETAIL_OP_LOG_BUFFER_H
#define NACRE_CBLS_DETAIL_OP_LOG_BUFFER_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <functional>
#include <span>
#include <string>
#include <vector>

#include "nacre/util/exception.h"

namespace nacre::cbls::detail {
template <class U>
bool PointsIntoOpBuffer(const std::vector<U>& buffer, std::span<const U> part) noexcept {
    const std::less<const U*> less;
    return !part.empty() && !less(part.data(), buffer.data()) && less(part.data(), buffer.data() + buffer.size());
}

template <class U, std::size_t N>
std::size_t AppendToOpBuffer(std::vector<U>& buffer, const std::array<std::span<const U>, N>& parts) {
    const std::size_t offset = buffer.size();
    if (std::ranges::none_of(parts, [&](const std::span<const U> part) { return PointsIntoOpBuffer(buffer, part); }))
        [[likely]] {
        for (const std::span<const U> part : parts) buffer.insert(buffer.end(), part.begin(), part.end());
        return offset;
    }
    std::array<std::size_t, N> sources{};
    std::size_t total = 0;
    for (std::size_t i = 0; i < N; ++i) {
        sources[i] =
            PointsIntoOpBuffer(buffer, parts[i]) ? static_cast<std::size_t>(parts[i].data() - buffer.data()) : offset;
        total += parts[i].size();
    }
    buffer.resize(offset + total);
    auto out = buffer.begin() + static_cast<std::ptrdiff_t>(offset);
    for (std::size_t i = 0; i < N; ++i) {
        if (sources[i] < offset) {
            out = std::copy_n(buffer.begin() + static_cast<std::ptrdiff_t>(sources[i]), parts[i].size(), out);
        } else {
            out = std::ranges::copy(parts[i], out).out;
        }
    }
    return offset;
}

template <class U>
std::size_t AppendToOpBuffer(std::vector<U>& buffer, std::span<const U> elems) {
    return AppendToOpBuffer(buffer, std::array{elems});
}

inline void CheckOpBufferRange(std::size_t offset, std::size_t count, std::size_t size) {
    if (!(offset <= size && count <= size - offset)) [[unlikely]] {
        throw nacre::util::Exception(
            "操作の要素列がログのバッファに収まりません。offset=" + std::to_string(offset) +
            " count=" + std::to_string(count) + " size=" + std::to_string(size));
    }
}
}  // namespace nacre::cbls::detail

#endif  // NACRE_CBLS_DETAIL_OP_LOG_BUFFER_H
