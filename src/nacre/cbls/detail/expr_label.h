#ifndef NACRE_CBLS_DETAIL_EXPR_LABEL_H
#define NACRE_CBLS_DETAIL_EXPR_LABEL_H

#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "nacre/cbls/detail/constant_pool.h"
#include "nacre/cbls/var_impl.h"

namespace nacre::cbls::detail {

struct ExprLabelArrayLeaf {
    std::vector<VarId> var_ids;
    std::string_view key_type_name;
};

struct ExprLabelConstLeaf {
    ConstantId id;
    std::string_view key_type_name;
};

using ExprLabelPart = std::variant<std::string, VarId, ExprLabelArrayLeaf, ExprLabelConstLeaf>;

}  // namespace nacre::cbls::detail

#endif  // NACRE_CBLS_DETAIL_EXPR_LABEL_H
