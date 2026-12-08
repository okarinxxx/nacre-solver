#ifndef RADEN_UTIL_TYPE_ID_H
#define RADEN_UTIL_TYPE_ID_H

#include <type_traits>

namespace raden::util {

using TypeId = const void*;

namespace detail {
template <class T>
struct TypeTag {
    static inline char k = 0;
};
}  // namespace detail

template <class T>
constexpr TypeId TypeIdOf() noexcept {
    using U = std::remove_cvref_t<T>;
    return static_cast<TypeId>(&detail::TypeTag<U>::k);
}

}  // namespace raden::util

#endif  // RADEN_UTIL_TYPE_ID_H
