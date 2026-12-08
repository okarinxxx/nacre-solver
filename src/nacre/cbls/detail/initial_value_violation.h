#ifndef NACRE_CBLS_DETAIL_INITIAL_VALUE_VIOLATION_H
#define NACRE_CBLS_DETAIL_INITIAL_VALUE_VIOLATION_H

#include <string>

#include "nacre/util/exception.h"

namespace nacre::cbls::detail {

inline void ThrowIfInitialValueViolatesRules(const bool movable, const std::string& var_name,
                                             const std::string& detail) {
    if (detail.empty()) return;
    if (movable) {
        throw nacre::util::Exception("初期値が Move の契約を満たしていません。var_name = " + var_name + " " +
                                         detail);
    }
    throw nacre::util::Exception(
        "固定したメンバーの初期値が Move の契約を満たしていません (固定と契約の矛盾)。var_name = " + var_name + " " +
        detail);
}

}  // namespace nacre::cbls::detail

#endif  // NACRE_CBLS_DETAIL_INITIAL_VALUE_VIOLATION_H
