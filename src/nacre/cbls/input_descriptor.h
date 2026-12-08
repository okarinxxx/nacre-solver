#ifndef NACRE_CBLS_INPUT_DESCRIPTOR_H
#define NACRE_CBLS_INPUT_DESCRIPTOR_H

#include <concepts>
#include <type_traits>

namespace nacre::cbls {

/** @brief 入力記述子の特性。記述子型ごとに特殊化する。 */
template <class D>
struct InputTraits;

/** @brief `In(...)` に置ける入力記述子。 */
template <class D>
concept InputDescriptor = requires(const std::remove_cvref_t<D>& descriptor) {
    InputTraits<std::remove_cvref_t<D>>::StaticInputs(descriptor);
};

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_INPUT_DESCRIPTOR_H
