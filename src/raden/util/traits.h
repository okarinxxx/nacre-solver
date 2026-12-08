#ifndef RADEN_UTIL_TRAITS_H
#define RADEN_UTIL_TRAITS_H

#include <concepts>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace raden::util {

template <class...>
inline constexpr bool AlwaysFalseV = false;

template <class T>
concept CharacterType = std::same_as<T, char> || std::same_as<T, wchar_t> || std::same_as<T, char8_t> ||
                        std::same_as<T, char16_t> || std::same_as<T, char32_t>;

template <class T>
struct IsOptional : std::false_type {};
template <class T>
struct IsOptional<std::optional<T>> : std::true_type {};

template <class T>
inline constexpr bool IsOptionalV = IsOptional<std::remove_cvref_t<T>>::value;

template <class T>
struct UnwrapOptional {
    using type = T;
};
template <class T>
struct UnwrapOptional<std::optional<T>> {
    using type = T;
};

template <class T>
using UnwrapOptionalT = typename UnwrapOptional<T>::type;

template <class T>
struct IsPair : std::false_type {};
template <class T1, class T2>
struct IsPair<std::pair<T1, T2>> : std::true_type {};

template <class T>
inline constexpr bool IsPairV = IsPair<std::remove_cvref_t<T>>::value;

template <class T>
struct IsTuple : std::false_type {};
template <class... Ts>
struct IsTuple<std::tuple<Ts...>> : std::true_type {};

template <class T>
inline constexpr bool IsTupleV = IsTuple<std::remove_cvref_t<T>>::value;

template <class T>
concept HashedContainer = requires { typename T::hasher; };

namespace detail {

template <class From, class To>
inline constexpr bool kNonNarrowingTo =
    std::same_as<From, To> ||
    (std::is_arithmetic_v<From> && std::is_arithmetic_v<To> && requires(const From& value) { To{value}; }) ||
    (std::same_as<To, std::string> && !std::same_as<From, std::nullptr_t> &&
     std::convertible_to<const From&, std::string_view>);

template <class From, class U>
inline constexpr bool kNonNarrowingTo<From, std::optional<U>> =
    std::same_as<From, std::optional<U>> || std::same_as<From, std::nullopt_t> || kNonNarrowingTo<From, U> ||
    (IsOptional<From>::value && kNonNarrowingTo<UnwrapOptionalT<From>, U>);

}  // namespace detail

template <class From, class To>
concept NonNarrowingTo = detail::kNonNarrowingTo<std::remove_cvref_t<From>, std::remove_cvref_t<To>>;

}  // namespace raden::util

#endif  // RADEN_UTIL_TRAITS_H
