#ifndef NACRE_CBLS_DETAIL_KEYED_VALUE_H
#define NACRE_CBLS_DETAIL_KEYED_VALUE_H

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include "nacre/cbls/detail/broadcast_table.h"
#include "nacre/cbls/detail/select_tables.h"
#include "nacre/cbls/detail/table_bundle.h"
#include "nacre/cbls/expr_leaf.h"
#include "nacre/cbls/model.h"
#include "nacre/cbls/select.h"
#include "nacre/cbls/var.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/cbls/var_array.h"
#include "nacre/cbls/var_expr.h"
#include "nacre/util/exception.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/strong_id.h"
#include "nacre/util/traits.h"

namespace nacre::cbls::detail {
template <class X>
struct KeyedValueTraits {
    static constexpr bool kValid = false;
    static constexpr bool kIsArray = false;
    static constexpr bool kByReference = false;
};
template <nacre::util::StrongIdType Key, class U>
    requires(!IsVarArrayV<U>)
struct KeyedValueTraits<VarArray<Key, U>> {
    static constexpr bool kValid = false;
    static constexpr bool kIsArray = true;
    static constexpr bool kByReference = true;
    using key_type = Key;
    using value_type = U;
};
template <nacre::util::StrongIdType Key, class U>
    requires(!IsConstArrayV<U>)
struct KeyedValueTraits<ConstArray<Key, U>> {
    static constexpr bool kValid = false;
    static constexpr bool kIsArray = true;
    static constexpr bool kByReference = true;
    using key_type = Key;
    using value_type = U;
};
template <nacre::util::StrongIdType Key, class U>
struct KeyedValueTraits<VarArrayLeaf<Key, U>> {
    static constexpr bool kValid = true;
    static constexpr bool kIsArray = true;
    static constexpr bool kByReference = true;
    using key_type = Key;
    using value_type = U;
};
template <nacre::util::StrongIdType Key, class U>
struct KeyedValueTraits<ConstArrayLeaf<Key, U>> {
    static constexpr bool kValid = true;
    static constexpr bool kIsArray = true;
    static constexpr bool kByReference = true;
    using key_type = Key;
    using value_type = U;
};
template <IndexedExpr E>
struct KeyedValueTraits<E> {
    static constexpr bool kValid = true;
    static constexpr bool kIsArray = true;
    static constexpr bool kByReference = false;
    using key_type = IndexKeyOfT<E>;
    using value_type = typename E::value_type;
};
template <class U>
    requires VarAccessorHasIsChanged<U>
struct KeyedValueTraits<Var<U>> {
    static constexpr bool kValid = true;
    static constexpr bool kIsArray = false;
    static constexpr bool kByReference = false;
    using value_type = U;
};
template <class U>
struct KeyedValueTraits<Const<U>> {
    static constexpr bool kValid = true;
    static constexpr bool kIsArray = false;
    static constexpr bool kByReference = true;
    using value_type = U;
};
template <ScalarExpr E>
    requires VarAccessorHasIsChanged<typename E::value_type>
struct KeyedValueTraits<E> {
    static constexpr bool kValid = true;
    static constexpr bool kIsArray = false;
    static constexpr bool kByReference = false;
    using value_type = typename E::value_type;
};
template <class T>
    requires IsValueOperandV<T>
struct KeyedValueTraits<T> {
    static constexpr bool kValid = true;
    static constexpr bool kIsArray = false;
    static constexpr bool kByReference = true;
    using value_type = typename WrappedT<T>::value_type;
};

template <class X>
inline constexpr bool kKeyedValueUnindexed = false;
template <nacre::util::StrongIdType Key, class U>
    requires(!IsVarArrayV<U>)
inline constexpr bool kKeyedValueUnindexed<VarArray<Key, U>> = true;
template <nacre::util::StrongIdType Key, class U>
    requires(!IsConstArrayV<U>)
inline constexpr bool kKeyedValueUnindexed<ConstArray<Key, U>> = true;

template <class X, class Key>
concept KeyedValue = KeyedValueTraits<std::remove_cvref_t<X>>::kValid &&
                     (!KeyedValueTraits<std::remove_cvref_t<X>>::kIsArray ||
                      std::same_as<typename KeyedValueTraits<std::remove_cvref_t<X>>::key_type, Key>);

template <class X, class Key>
concept UnindexedKeyedValue = kKeyedValueUnindexed<std::remove_cvref_t<X>> &&
                              std::same_as<typename KeyedValueTraits<std::remove_cvref_t<X>>::key_type, Key>;

template <class X, class Key>
concept KeyedValueArgument = KeyedValue<X, Key> || UnindexedKeyedValue<X, Key>;

template <class X>
constexpr void RequireIndexedKeyedValue() {
    static_assert(
        !kKeyedValueUnindexed<std::remove_cvref_t<X>>,
        "要素ごとに読む値の配列は添字で引いて渡してください (RecurrenceInputs(dur[t]) / "
        "ForwardScheduling(model, order, assign[t], ...) / SumBy(model, x[t], g[t]) / "
        "Inverse(model, assign[t], order)。t = model.Each<Key>())。添字なしの配列を値の集まりとして受けるのは "
        "Inverse(model, assign) だけです。");
}

template <class X>
using KeyedValueTypeT = typename KeyedValueTraits<std::remove_cvref_t<X>>::value_type;

template <class X>
inline constexpr bool kKeyedValueIsArray = KeyedValueTraits<std::remove_cvref_t<X>>::kIsArray;

template <class X>
inline constexpr bool kKeyedValueByReference = KeyedValueTraits<std::remove_cvref_t<X>>::kByReference;

template <class X>
    requires kKeyedValueIsArray<X>
using KeyedValueKeyT = typename KeyedValueTraits<std::remove_cvref_t<X>>::key_type;

template <class X>
std::optional<std::size_t> KeyedValueSizeOf(const X& x) {
    if constexpr (IsVarArrayV<X> || IsConstArrayV<X>) {
        return x.size();
    } else if constexpr (IsVarArrayLeafV<X>) {
        return LeafVarsOf(x).size();
    } else if constexpr (IsConstArrayLeafV<X>) {
        return LeafValuesOf(x).size();
    } else if constexpr (IndexedExpr<X>) {
        return ArraySize(x);
    } else {
        return std::nullopt;
    }
}

template <class X>
void CheckKeyedValueIssuer(const Model& model, const X& x) {
    if constexpr (IsConstArrayLeafV<X>) {
        CheckConstLeafModelId(x, model.GetModelId());
    } else if constexpr (IsConstV<X>) {
        ConstCheck{model.GetModelId()}.Expr(WrapOperand(x));
    }
}

template <class X>
void CheckKeyedValueSize(const Model& model, const X& x, const std::size_t key_count, const std::string_view what,
                         const std::string_view expected) {
    RequireIndexedKeyedValue<X>();
    CheckKeyedValueIssuer(model, x);
    const std::optional<std::size_t> size = KeyedValueSizeOf(x);
    if (size.has_value() && *size != key_count) [[unlikely]] {
        throw nacre::util::Exception(std::string(what) + "の要素数が" + std::string(expected) + "と一致しません。" +
                                         std::string(what) + " = " + std::to_string(*size) + " " +
                                         std::string(expected) + " = " + std::to_string(key_count));
    }
}

template <nacre::util::StrongIdType Key, class V>
StridedTable<Key, V> ConstBroadcastTableOf(const std::size_t key_count, const V& value) {
    return {std::make_shared<const nacre::util::IdVector<Key, V>>(key_count, value),
            StrideLayout<0>{{}, {}, FreeAxis{key_count}}, Issuer::Internal()};
}

template <nacre::util::StrongIdType Key, class X>
decltype(auto) AsKeyedCollection(Model& model, const X& x) {
    if constexpr (kKeyedValueUnindexed<X>) {
        model.CheckHandleModelId(x);
        return x[model.Each<Key>()];
    } else {
        return (x);
    }
}

template <nacre::util::StrongIdType Key, KeyedValueArgument<Key> X>
auto KeyedValueTableOf(Model& model, const X& x, const std::size_t key_count) {
    using U = KeyedValueTypeT<X>;
    if constexpr (kKeyedValueUnindexed<X>) {
        RequireIndexedKeyedValue<X>();
        return TablePolicyOf(x);
    } else if constexpr (IsVarArrayLeafV<X>) {
        return BareLeafTableOf(x);
    } else if constexpr (IsConstArrayLeafV<X>) {
        CheckConstLeafModelId(x, model.GetModelId());
        return BareLeafTableOf(x);
    } else if constexpr (IndexedExpr<X>) {
        return TablePolicyOf(x);
    } else if constexpr (IsVar<X>::value) {
        return BroadcastTable<Key, U>{x, key_count};
    } else if constexpr (ScalarExpr<X>) {
        return BroadcastTable<Key, U>{ToVar(model, x), key_count};
    } else {
        const auto leaf = WrapOperand(x);
        ConstCheck{model.GetModelId()}.Expr(leaf);
        return ConstBroadcastTableOf<Key>(key_count, LeafValueOf(leaf));
    }
}

template <nacre::util::StrongIdType Key, KeyedValueArgument<Key>... Xs>
auto MakeKeyedValueTable(Model& model, const std::size_t key_count, const Xs&... xs) {
    if constexpr (sizeof...(Xs) == 0) {
        static_cast<void>(model);
        static_cast<void>(key_count);
        return KeyTable<Key>{};
    } else {
        return MakeTableBundle<Key>(KeyedValueTableOf<Key>(model, xs, key_count)...);
    }
}
}  // namespace nacre::cbls::detail

#endif  // NACRE_CBLS_DETAIL_KEYED_VALUE_H
