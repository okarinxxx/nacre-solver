#ifndef NACRE_UTIL_TYPE_ID_H
#define NACRE_UTIL_TYPE_ID_H

#include <type_traits>

namespace nacre::util {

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

}  // namespace nacre::util

#endif  // NACRE_UTIL_TYPE_ID_H
