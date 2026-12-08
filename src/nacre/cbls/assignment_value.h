#ifndef NACRE_CBLS_ASSIGNMENT_VALUE_H
#define NACRE_CBLS_ASSIGNMENT_VALUE_H

#include <memory>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>

#include "nacre/cbls/set_op.h"
#include "nacre/util/hash.h"
#include "nacre/util/strong_id.h"
#include "nacre/util/traits.h"

namespace nacre::cbls {

namespace detail {

template <class A>
struct AssignmentGroupType {
    using Type = A;
};

template <SetContainer S>
struct AssignmentGroupType<S> {
    using Type = typename S::value_type;
};

template <class U>
struct AssignmentGroupType<std::optional<U>> {
    using Type = U;
};

template <class A>
using AssignmentGroup = typename AssignmentGroupType<A>::Type;

template <class A>
concept AssignmentValue = nacre::util::StrongIdType<AssignmentGroup<A>>;

template <AssignmentValue A, class Pred>
bool AnySharedGroup(const A& lhs, const A& rhs, Pred pred) {
    if constexpr (nacre::util::StrongIdType<A>) {
        return lhs == rhs && pred(lhs);
    } else if constexpr (nacre::util::IsOptionalV<A>) {
        return lhs.has_value() && lhs == rhs && pred(*lhs);
    } else {
        const bool lhs_is_smaller = lhs.size() <= rhs.size();
        const A& smaller = lhs_is_smaller ? lhs : rhs;
        const A& larger = lhs_is_smaller ? rhs : lhs;
        for (const AssignmentGroup<A> group : smaller) {
            if (larger.contains(group) && pred(group)) return true;
        }
        return false;
    }
}

template <class Arg>
concept BoundToNamedVariable = std::is_lvalue_reference_v<Arg>;

template <class Arg>
    requires BoundToNamedVariable<Arg> && AssignmentValue<std::remove_cvref_t<Arg>>
decltype(auto) GroupsOf(Arg&& value) {
    using A = std::remove_cvref_t<Arg>;
    if constexpr (nacre::util::StrongIdType<A>) {
        return std::span<const A, 1>(&value, 1);
    } else if constexpr (nacre::util::IsOptionalV<A>) {
        using U = AssignmentGroup<A>;
        return value.has_value() ? std::span<const U>(std::addressof(*value), 1) : std::span<const U>();
    } else {
        return std::as_const(value);
    }
}

}  // namespace detail

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_ASSIGNMENT_VALUE_H
