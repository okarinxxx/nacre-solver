#ifndef NACRE_CBLS_DETAIL_NODE_WORK_TYPES_H
#define NACRE_CBLS_DETAIL_NODE_WORK_TYPES_H

#include <tuple>
#include <type_traits>

#include "nacre/cbls/model.h"

namespace nacre::cbls::detail {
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
}  // namespace nacre::cbls::detail

#endif  // NACRE_CBLS_DETAIL_NODE_WORK_TYPES_H
