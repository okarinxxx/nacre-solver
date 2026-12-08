#ifndef RADEN_CBLS_DETAIL_EXPR_LABEL_H
#define RADEN_CBLS_DETAIL_EXPR_LABEL_H

#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "raden/cbls/detail/constant_pool.h"
#include "raden/cbls/var_impl.h"

namespace raden::cbls::detail {

struct ExprLabelArrayLeaf {
    std::vector<VarId> var_ids;
    std::string_view key_type_name;
};

struct ExprLabelConstLeaf {
    ConstantId id;
    std::string_view key_type_name;
};

using ExprLabelPart = std::variant<std::string, VarId, ExprLabelArrayLeaf, ExprLabelConstLeaf>;

}  // namespace raden::cbls::detail

#endif  // RADEN_CBLS_DETAIL_EXPR_LABEL_H
