#ifndef RADEN_CBLS_DETAIL_NODE_WORK_TYPES_H
#define RADEN_CBLS_DETAIL_NODE_WORK_TYPES_H

#include <tuple>
#include <type_traits>

#include "raden/cbls/model.h"

namespace raden::cbls::detail {
template <class Core>
struct CoreWorkTypes {
    using type = std::tuple<>;
};
template <class Core>
    requires requires { typename Core::work_types; }
struct CoreWorkTypes<Core> {
    using type = typename Core::work_types;
};

template <class... W>
auto AddCoreWorks(Model& model, std::type_identity<std::tuple<W...>>) {
    return std::tuple{model.AddWork<W>()...};
}

template <class... H>
auto WorkOf(const std::tuple<H...>& works) {
    return std::apply([](const auto&... work) { return Work(work...); }, works);
}
}  // namespace raden::cbls::detail

#endif  // RADEN_CBLS_DETAIL_NODE_WORK_TYPES_H
