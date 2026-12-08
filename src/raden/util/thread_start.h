#ifndef RADEN_UTIL_THREAD_START_H
#define RADEN_UTIL_THREAD_START_H

#include <cstddef>
#include <limits>
#include <system_error>
#include <utility>

namespace raden::util {

namespace detail {

inline thread_local std::size_t thread_starts_left = std::numeric_limits<std::size_t>::max();

}  // namespace detail

template <class Thread, class F>
[[nodiscard]] Thread StartThread(F&& f) {
    std::size_t& left = detail::thread_starts_left;
    if (left == 0) {
        throw std::system_error(std::make_error_code(std::errc::resource_unavailable_try_again),
                                "スレッドを作れません");
    }
    if (left != std::numeric_limits<std::size_t>::max()) --left;
    return Thread(std::forward<F>(f));
}

}  // namespace raden::util

#endif  // RADEN_UTIL_THREAD_START_H
