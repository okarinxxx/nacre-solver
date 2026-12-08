#ifndef RADEN_CBLS_DETAIL_OUTPUT_ARRAY_H
#define RADEN_CBLS_DETAIL_OUTPUT_ARRAY_H

#include <cstddef>

#include "raden/cbls/detail/derived_key_access.h"
#include "raden/cbls/detail/invariant_key.h"

namespace raden::cbls::detail {
template <class T, class ModelT>
bool OutputArrayBuilt(const ModelT& model, const InvariantKey& key, const std::size_t size) {
    return size == 0 || detail::DerivedKeyAccess::HasVar<T>(model, key.Indexed(0));
}
}  // namespace raden::cbls::detail

#endif  // RADEN_CBLS_DETAIL_OUTPUT_ARRAY_H
