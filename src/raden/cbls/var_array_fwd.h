#ifndef RADEN_CBLS_VAR_ARRAY_FWD_H
#define RADEN_CBLS_VAR_ARRAY_FWD_H

#include <type_traits>

#include "raden/util/id_vector.h"
#include "raden/util/strong_id.h"

namespace raden::cbls {

template <class T>
class Var;

template <raden::util::StrongIdType K, class T>
class VarArray;

template <raden::util::StrongIdType K, class V>
class ConstArray;

template <class T>
class Const;

template <raden::util::StrongIdType K>
class Each;

namespace detail {
template <class T>
struct VarArrayElement {
    using type = Var<T>;
};
template <raden::util::StrongIdType K, class T>
struct VarArrayElement<VarArray<K, T>> {
    using type = VarArray<K, T>;
};
template <class T>
using VarArrayElementT = typename VarArrayElement<T>::type;

template <raden::util::StrongIdType K, class T>
const raden::util::IdVector<K, VarArrayElementT<T>>& VarsOf(const VarArray<K, T>& array) noexcept;

template <class X>
struct IsVarArray : std::false_type {};
template <raden::util::StrongIdType K, class T>
struct IsVarArray<VarArray<K, T>> : std::true_type {};
template <class X>
inline constexpr bool IsVarArrayV = IsVarArray<std::remove_cvref_t<X>>::value;

template <class X>
struct IsConstArray : std::false_type {};
template <raden::util::StrongIdType K, class V>
struct IsConstArray<ConstArray<K, V>> : std::true_type {};
template <class X>
inline constexpr bool IsConstArrayV = IsConstArray<std::remove_cvref_t<X>>::value;

template <class A>
struct RawTable;
template <raden::util::StrongIdType K, class V>
struct RawTable<ConstArray<K, V>> {
    using type = raden::util::IdVector<K, V>;
};
template <raden::util::StrongIdType K, raden::util::StrongIdType K2, class W>
struct RawTable<ConstArray<K, ConstArray<K2, W>>> {
    using type = raden::util::IdVector<K, typename RawTable<ConstArray<K2, W>>::type>;
};
template <class A>
using RawTableT = typename RawTable<std::remove_cvref_t<A>>::type;

template <class X>
struct IsConst : std::false_type {};
template <class T>
struct IsConst<Const<T>> : std::true_type {};
template <class X>
inline constexpr bool IsConstV = IsConst<std::remove_cvref_t<X>>::value;

template <class X>
struct IsEach : std::false_type {};
template <raden::util::StrongIdType K>
struct IsEach<Each<K>> : std::true_type {};
template <class X>
inline constexpr bool IsEachV = IsEach<std::remove_cvref_t<X>>::value;

template <class A, class... Keys>
struct ArrayLookup;

template <class X>
struct IsArrayLookup : std::false_type {};
template <class A, class... Keys>
struct IsArrayLookup<ArrayLookup<A, Keys...>> : std::true_type {};
template <class X>
inline constexpr bool IsArrayLookupV = IsArrayLookup<std::remove_cvref_t<X>>::value;

template <class X>
inline constexpr bool IsIndexingTypeV = IsVarArrayV<X> || IsConstArrayV<X> || IsEachV<X> || IsArrayLookupV<X>;
}  // namespace detail

}  // namespace raden::cbls

#endif  // RADEN_CBLS_VAR_ARRAY_FWD_H
