#ifndef NACRE_CBLS_DETAIL_INPUT_ROLES_H
#define NACRE_CBLS_DETAIL_INPUT_ROLES_H

#include <concepts>
#include <type_traits>
#include <utility>

#include "nacre/cbls/detail/select_keys.h"
#include "nacre/cbls/detail/select_ref.h"
#include "nacre/cbls/var_accessor.h"

namespace nacre::cbls::detail {

template <class V>
concept ContainerRole = KeysView<V>;

template <class V>
concept OrderedContainerRole = ContainerRole<V> && V::kIsOrdered;

template <class S>
concept SelectionResultRole =
    ChurnedSelectionSource<S> && ContainerRole<std::remove_cvref_t<decltype(std::declval<const S&>().keys)>> &&
    requires(const S s, const VarAccessor& va, const typename S::Key key) {
        { s.AnyScalarChanged(va) } -> std::convertible_to<bool>;
        s.lookup.Cur(va, key);
        s.lookup.Prev(va, key);
    };

}  // namespace nacre::cbls::detail

#endif  // NACRE_CBLS_DETAIL_INPUT_ROLES_H
