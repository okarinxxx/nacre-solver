#ifndef RADEN_CBLS_DETAIL_INITIAL_VALUE_VIOLATION_H
#define RADEN_CBLS_DETAIL_INITIAL_VALUE_VIOLATION_H

#include <string>

#include "raden/util/exception.h"

namespace raden::cbls::detail {

inline void ThrowIfInitialValueViolatesRules(const bool movable, const std::string& var_name,
                                             const std::string& detail) {
    if (detail.empty()) return;
    if (movable) {
        throw raden::util::Exception("初期値が Move の契約を満たしていません。var_name = " + var_name + " " +
                                         detail);
    }
    throw raden::util::Exception(
        "固定したメンバーの初期値が Move の契約を満たしていません (固定と契約の矛盾)。var_name = " + var_name + " " +
        detail);
}

}  // namespace raden::cbls::detail

#endif  // RADEN_CBLS_DETAIL_INITIAL_VALUE_VIOLATION_H
