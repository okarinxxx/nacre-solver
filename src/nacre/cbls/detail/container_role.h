#ifndef NACRE_CBLS_DETAIL_CONTAINER_ROLE_H
#define NACRE_CBLS_DETAIL_CONTAINER_ROLE_H

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>

#include "nacre/cbls/detail/select_keys.h"
#include "nacre/cbls/detail/select_tables.h"
#include "nacre/cbls/expr_leaf.h"
#include "nacre/cbls/input_descriptor.h"
#include "nacre/cbls/key_space.h"
#include "nacre/cbls/membership_op.h"
#include "nacre/cbls/model.h"
#include "nacre/cbls/permutation.h"
#include "nacre/cbls/select.h"
#include "nacre/cbls/var.h"
#include "nacre/cbls/var_array.h"
#include "nacre/cbls/var_expr.h"
#include "nacre/util/exception.h"
#include "nacre/util/strong_id.h"
#include "nacre/util/traits.h"

namespace nacre::cbls::detail {

template <class X>
using ContainerKeyPolicyT = decltype(KeyPolicyOf(std::declval<const X&>()));

template <class X>
struct IsKeySpaceInput : std::false_type {};
template <nacre::util::StrongIdType Key>
struct IsKeySpaceInput<KeySpace<Key>> : std::true_type {};

template <class X>
concept ContainerArgument = requires { typename ContainerKeyPolicyT<X>; } &&
                            IsSetShape(ContainerKeyPolicyT<X>::kShape) && !IsKeySpaceInput<X>::value;

template <class X>
concept OrderedContainerArgument = ContainerArgument<X> && ContainerKeyPolicyT<X>::kIsOrdered;

template <class X>
struct ContainerOfArg {
    using type = nacre::util::UnwrapOptionalT<typename X::value_type>;
};
template <class C>
struct ContainerOfArg<Var<C>> {
    using type = C;
};
template <class X>
using ContainerOfArgT = typename ContainerOfArg<X>::type;

template <class X>
inline constexpr bool kContainerArrayInput = ContainerKeyPolicyT<X>::kShape == SelectShape::Blocks;

template <class X>
struct ContainerBlockKey {
    using type = void;
};
template <class X>
    requires(ContainerKeyPolicyT<X>::kShape == SelectShape::Blocks)
struct ContainerBlockKey<X> {
    using type = typename ContainerKeyPolicyT<X>::block_key_type;
};
template <class X>
using ContainerBlockKeyT = typename ContainerBlockKey<X>::type;

template <ContainerArgument X>
void CheckContainerKeySpace(const Model& model, const X& container, const std::size_t key_count) {
    using C = ContainerOfArgT<X>;
    if constexpr (!kHasElemBound<C>) {
        const auto check = [&](const std::size_t bound) {
            if (bound != key_count) [[unlikely]] {
                throw nacre::util::Exception("容器のキー空間の大きさが要素のキー空間と一致しません。容器 = " +
                                                 std::to_string(bound) + " キー空間 = " + std::to_string(key_count));
            }
        };
        const auto check_var = [&](const auto var) {
            if (model.GetVarKind(var) == VarKind::Derived) return;
            check(detail::DefinitionValueAccess::Get(model, var).GetMaxElemCount());
        };
        if constexpr (IsConstV<X>) {
            if constexpr (PermutationContainer<C>) {
                CheckIssuer(Issuer::Of(container.GetModelId()), model.GetModelId(), "定数の順列の容器",
                            detail::IssuedKind::Const);
                check(container.Value().size());
            }
        } else {
            const auto keys = KeyPolicyOf(container);
            if constexpr (requires { keys.var; }) {
                check_var(keys.var);
            } else if constexpr (requires { keys.vars; }) {
                for (const auto var : keys.vars) check_var(var);
            } else if constexpr (requires { keys.inner.table.values; }) {
                ForEachCell(*keys.inner.table.values, check_var);
            } else if constexpr (requires { keys.blocks; }) {
                if constexpr (PermutationContainer<C>) {
                    for (const auto& block : keys.blocks) check(block.size());
                }
            } else {
                static_assert(nacre::util::AlwaysFalseV<X>, "容器のキー空間の大きさを読めない主入力の形です。");
            }
        }
    }
}

template <ContainerArgument X>
auto ContainerSelectionOf(const X& container) {
    auto keys = KeyPolicyOf(container);
    return MakeSelection(KeyTable<typename decltype(keys)::key_type>{}, std::move(keys));
}

template <class D>
struct ContainerInputTraits {
    using Lowered = decltype(ContainerSelectionOf(std::declval<const D&>()));

    static constexpr std::uint32_t kChannelCount = InputTraits<Lowered>::kChannelCount;
    static constexpr auto RewiringKeyChannels() { return InputTraits<Lowered>::RewiringKeyChannels(); }
    static auto StaticInputs(const D& d) { return InputTraits<Lowered>::StaticInputs(ContainerSelectionOf(d)); }
    static Lowered Intern(Model& model, const D& d) {
        return InputTraits<Lowered>::Intern(model, ContainerSelectionOf(d));
    }
};

}  // namespace nacre::cbls::detail

namespace nacre::cbls {

template <class TableP, class KeyP>
    requires(KeyP::kShape == SelectShape::Indexed && detail::ContainerValuedSelection<TableSelection<TableP, KeyP>>)
struct InputTraits<TableSelection<TableP, KeyP>> : detail::ContainerInputTraits<TableSelection<TableP, KeyP>> {};
template <class S>
    requires detail::ContainerValuedSelection<S>
struct InputTraits<EntryLeaf<S>> : detail::ContainerInputTraits<EntryLeaf<S>> {};
template <nacre::util::StrongIdType K, KeyContainer C>
    requires detail::ContainerArgument<VarArrayLeaf<K, C>>
struct InputTraits<VarArrayLeaf<K, C>> : detail::ContainerInputTraits<VarArrayLeaf<K, C>> {};
template <nacre::util::StrongIdType K, KeyContainer C>
    requires detail::ContainerArgument<ConstArrayLeaf<K, C>>
struct InputTraits<ConstArrayLeaf<K, C>> : detail::ContainerInputTraits<ConstArrayLeaf<K, C>> {};
template <class Cond, class Then, class Else>
    requires detail::kIsContainerIfV<TernaryVarExpr<Cond, Then, Else>>
struct InputTraits<TernaryVarExpr<Cond, Then, Else>> : detail::ContainerInputTraits<TernaryVarExpr<Cond, Then, Else>> {
};

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_DETAIL_CONTAINER_ROLE_H
