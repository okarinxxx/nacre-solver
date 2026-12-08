#ifndef NACRE_CBLS_DETAIL_OUTPUT_ARRAY_H
#define NACRE_CBLS_DETAIL_OUTPUT_ARRAY_H

#include <cstddef>

#include "nacre/cbls/detail/derived_key_access.h"
#include "nacre/cbls/detail/invariant_key.h"

namespace nacre::cbls::detail {
template <class T, class ModelT>
bool OutputArrayBuilt(const ModelT& model, const InvariantKey& key, const std::size_t size) {
    return size == 0 || detail::DerivedKeyAccess::HasVar<T>(model, key.Indexed(0));
}
}  // namespace nacre::cbls::detail

#endif  // NACRE_CBLS_DETAIL_OUTPUT_ARRAY_H
