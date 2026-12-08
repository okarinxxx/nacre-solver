#ifndef RADEN_UTIL_VARIANT_VISITOR_H
#define RADEN_UTIL_VARIANT_VISITOR_H

#include <variant>

namespace raden::util {

template <class... Ts>
struct VariantVisitor : Ts... {
    using Ts::operator()...;
};

template <class... Ts>
VariantVisitor(Ts...) -> VariantVisitor<Ts...>;

template <class Variant, class... Visitors>
decltype(auto) VisitVariant(Variant&& variant, Visitors&&... visitors) {
    return std::visit(VariantVisitor{std::forward<Visitors>(visitors)...}, std::forward<Variant>(variant));
}

}  // namespace raden::util

#endif  // RADEN_UTIL_VARIANT_VISITOR_H
