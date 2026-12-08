#ifndef NACRE_CBLS_DETAIL_CONTAINER_BUNDLE_H
#define NACRE_CBLS_DETAIL_CONTAINER_BUNDLE_H

#include <algorithm>
#include <cstddef>
#include <memory>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/cbls/aggregate.h"
#include "nacre/cbls/detail/select_coordinates.h"
#include "nacre/cbls/detail/select_keys.h"
#include "nacre/cbls/detail/select_tables.h"
#include "nacre/cbls/expr_leaf.h"
#include "nacre/cbls/membership_op.h"
#include "nacre/cbls/model.h"
#include "nacre/cbls/select.h"
#include "nacre/cbls/var.h"
#include "nacre/cbls/var_array.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/strong_id.h"
#include "nacre/util/traits.h"

namespace nacre::cbls::detail {

template <class X>
struct ContainerBundleTraits {
    static constexpr bool kValid = false;
};
template <nacre::util::StrongIdType K, KeyContainer C>
struct ContainerBundleTraits<VarArray<K, C>> {
    static constexpr bool kValid = true;
    static constexpr bool kIsVar = true;
    static constexpr bool kIsDense = true;
    using container_type = C;
    using index_type = K;
};
template <nacre::util::StrongIdType K, KeyContainer C>
struct ContainerBundleTraits<ConstArray<K, C>> {
    static constexpr bool kValid = true;
    static constexpr bool kIsVar = false;
    static constexpr bool kIsDense = true;
    using container_type = C;
    using index_type = K;
};
template <nacre::util::StrongIdType K, KeyContainer C>
struct ContainerBundleTraits<VarArrayLeaf<K, C>> {
    static constexpr bool kValid = true;
    static constexpr bool kIsVar = true;
    static constexpr bool kIsDense = true;
    using container_type = C;
    using index_type = K;
};
template <nacre::util::StrongIdType K, KeyContainer C>
struct ContainerBundleTraits<ConstArrayLeaf<K, C>> {
    static constexpr bool kValid = true;
    static constexpr bool kIsVar = false;
    static constexpr bool kIsDense = true;
    using container_type = C;
    using index_type = K;
};
template <class TableP, class KeyP>
    requires(KeyP::kShape == SelectShape::Indexed && !KeyP::kIsVariable && !KeyP::kIsOptional &&
             IsStridedTable<TableP>::value && TableP::kBoundCount == 0 &&
             KeyContainer<nacre::util::UnwrapOptionalT<typename TableP::value_type>>)
struct ContainerBundleTraits<TableSelection<TableP, KeyP>> {
    static constexpr bool kValid = true;
    static constexpr bool kIsVar = TableP::kHasVarCells;
    static constexpr bool kIsDense = false;
    using container_type = nacre::util::UnwrapOptionalT<typename TableP::value_type>;
    using index_type = typename TableP::key_type;
};

template <class TableP, class KeyP>
    requires(KeyP::kShape == SelectShape::Indexed && KeyP::kIsVariable && !KeyP::kIsOptional &&
             IsStridedTable<TableP>::value && TableP::kBoundCount == 0 &&
             KeyContainer<nacre::util::UnwrapOptionalT<typename TableP::value_type>>)
struct ContainerBundleTraits<TableSelection<TableP, KeyP>> {
    static constexpr bool kValid = true;
    static constexpr bool kIsVar = false;
    static constexpr bool kIsDense = false;
    using container_type = nacre::util::UnwrapOptionalT<typename TableP::value_type>;
    using index_type = typename TableP::key_type;
};
template <class Cond, nacre::util::StrongIdType Pos, KeyContainer C>
struct ContainerBundleTraits<TernaryVarExpr<Cond, VarArrayLeaf<Pos, C>, VarArrayLeaf<Pos, C>>> {
    static constexpr bool kValid = true;
    static constexpr bool kIsVar = false;
    static constexpr bool kIsDense = false;
    using container_type = C;
    using index_type = ContainerSlot;
};

template <class X>
concept ContainerBundleArray = ContainerBundleTraits<std::remove_cvref_t<X>>::kValid;

template <class X>
using ContainerBundleContainerT = typename ContainerBundleTraits<std::remove_cvref_t<X>>::container_type;
template <class X>
using ContainerBundleIndexT = typename ContainerBundleTraits<std::remove_cvref_t<X>>::index_type;
template <class X>
inline constexpr bool kContainerBundleIsVar = ContainerBundleTraits<std::remove_cvref_t<X>>::kIsVar;
template <class X>
inline constexpr bool kContainerBundleIsDense = ContainerBundleTraits<std::remove_cvref_t<X>>::kIsDense;

template <nacre::util::StrongIdType K>
ConstKeys<K> DenseConstKeys(const std::size_t n) {
    std::vector<K> keys;
    keys.reserve(n);
    for (std::size_t i = 0; i < n; ++i) keys.push_back(K::FromIndex(i));
    return ConstKeys<K>(std::move(keys), Issuer::Internal());
}

template <class TableP, class KeyP>
std::vector<typename TableP::key_type> DistinctBundleKeys(const TableSelection<TableP, KeyP>& x) {
    using K = typename TableP::key_type;
    std::vector<K> keys;
    keys.reserve(x.keys.Count());
    for (const auto k : nacre::util::KeyRange<typename KeyP::index_key_type>(x.keys.Count())) {
        keys.push_back(x.keys.ConstKeyAt(k));
    }
    std::sort(keys.begin(), keys.end());
    keys.erase(std::unique(keys.begin(), keys.end()), keys.end());
    return keys;
}

template <class TableP, class KeyP>
auto DistinctKeySelectionOf(Model& model, const TableSelection<TableP, KeyP>& selection) {
    return MakeSelection(selection.table, KeyPolicyOf(Distinct(model, selection.keys.expr)));
}

template <ContainerBundleArray X>
auto BundleSelectionOf(Model& model, const X& x) {
    using K = ContainerBundleIndexT<X>;
    using C = ContainerBundleContainerT<X>;
    if constexpr (kIsContainerIfV<X>) {
        return DistinctKeySelectionOf(model, ContainerIfSelectionOf(x));
    } else if constexpr (IsVarArrayV<X> || IsConstArrayV<X>) {
        model.CheckHandleModelId(x);
        return MakeSelection(TablePolicyOf(x), DenseConstKeys<K>(x.size()));
    } else if constexpr (IsVarArrayLeafV<X>) {
        return MakeSelection(BareLeafTableOf(x), DenseConstKeys<K>(LeafVarsOf(x).size()));
    } else if constexpr (IsConstArrayLeafV<X>) {
        CheckConstLeafModelId(x, model.GetModelId());
        return MakeSelection(BareLeafTableOf(x), DenseConstKeys<K>(LeafValuesOf(x).size()));
    } else if constexpr (std::remove_cvref_t<X>::keys_type::kIsVariable) {
        return DistinctKeySelectionOf(model, x);
    } else {
        return MakeSelection(x.table, ConstKeys<K>(DistinctBundleKeys(x), Issuer::Internal()));
    }
}

template <ContainerBundleArray X>
    requires kContainerBundleIsVar<X>
nacre::util::IdVector<ContainerBundleIndexT<X>, Var<ContainerBundleContainerT<X>>> BundleVarsOf(const Model& model,
                                                                                                    const X& x) {
    if constexpr (IsVarArrayV<X>) {
        model.CheckHandleModelId(x);
        return VarsOf(x);
    } else if constexpr (IsVarArrayLeafV<X>) {
        return LeafVarsOf(x);
    } else {
        using K = ContainerBundleIndexT<X>;
        using C = ContainerBundleContainerT<X>;
        nacre::util::IdVector<K, Var<C>> vars;
        for (const K key : DistinctBundleKeys(x)) vars.push_back((*x.table.values)[key]);
        return vars;
    }
}

}  // namespace nacre::cbls::detail

#endif  // NACRE_CBLS_DETAIL_CONTAINER_BUNDLE_H
