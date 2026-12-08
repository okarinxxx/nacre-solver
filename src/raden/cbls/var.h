#ifndef RADEN_CBLS_VAR_H
#define RADEN_CBLS_VAR_H

#include <concepts>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "raden/cbls/definition.h"
#include "raden/cbls/input_descriptor.h"
#include "raden/cbls/var_adapter.h"
#include "raden/cbls/var_array_fwd.h"
#include "raden/cbls/var_impl.h"
#include "raden/util/id_vector.h"
#include "raden/util/strong_id.h"

namespace raden::testing {
class TestAccessor;
}  // namespace raden::testing

namespace raden::cbls {

/**
 * @brief 型付き変数。モデルの変数を指す不透明な値。
 * @invariant 有効な Var は VarDefManager だけが作る。デフォルト構築した Var は未定義 (VarId::Undefined() /
 *            ModelId::Undefined())。
 * @note 別モデルで発行した Var と未定義の Var は、Model 公開 API の入口で送出する。
 */
template <class T>
class Var {
   public:
    Var() = default;

    const VarId& GetVarId() const noexcept { return var_id_; }

    const ModelId& GetModelId() const noexcept { return model_id_; }

   private:
    Var(const VarId& var_id, const ModelId& model_id) : var_id_(var_id), model_id_(model_id) {}

    friend class VarDefManager;
    friend class ::raden::testing::TestAccessor;

    VarId var_id_ = VarId::Undefined();
    ModelId model_id_ = ModelId::Undefined();
};

namespace detail {
template <class X>
struct IsVarLikeImpl : std::false_type {};

template <class T>
struct IsVarLikeImpl<Var<T>> : std::true_type {};

template <class Key, class V>
struct IsVarLikeImpl<raden::util::IdVector<Key, V>> : IsVarLikeImpl<std::remove_cvref_t<V>> {};

template <class V>
struct IsVarLikeImpl<std::vector<V>> : IsVarLikeImpl<std::remove_cvref_t<V>> {};

template <raden::util::StrongIdType K, class T>
struct IsVarLikeImpl<VarArray<K, T>> : IsVarLikeImpl<VarArrayElementT<T>> {};
}  // namespace detail

template <class X>
struct IsVarLike : detail::IsVarLikeImpl<std::remove_cvref_t<X>> {};

template <class X>
inline constexpr bool IsVarLikeV = IsVarLike<X>::value;

template <class X>
concept InvariantInput = IsVarLikeV<X> || InputDescriptor<X>;

namespace detail {
template <class X>
struct VarValueImpl {};

template <class T>
struct VarValueImpl<Var<T>> {
    using type = T;
};

template <class Key, class V>
struct VarValueImpl<raden::util::IdVector<Key, V>> : VarValueImpl<std::remove_cvref_t<V>> {};

template <class V>
struct VarValueImpl<std::vector<V>> : VarValueImpl<std::remove_cvref_t<V>> {};

template <raden::util::StrongIdType K, class T>
struct VarValueImpl<VarArray<K, T>> : VarValueImpl<VarArrayElementT<T>> {};
}  // namespace detail

template <class X>
using VarValueT = typename detail::VarValueImpl<std::remove_cvref_t<X>>::type;

template <class X>
concept OperationOutput = IsVarLikeV<X> && OperationRecordable<VarValueT<X>>;

namespace detail {
class VarUtility {
   public:
    template <class T>
    static void CollectVarIdsImpl(const Var<T>& var, std::vector<VarId>& out) {
        out.push_back(var.GetVarId());
    }

    template <class Key, class V>
    static void CollectVarIdsImpl(const raden::util::IdVector<Key, V>& vec, std::vector<VarId>& out) {
        for (const auto& elem : vec) {
            CollectVarIdsImpl(elem, out);
        }
    }

    template <class V>
    static void CollectVarIdsImpl(const std::vector<V>& vec, std::vector<VarId>& out) {
        for (const auto& elem : vec) {
            CollectVarIdsImpl(elem, out);
        }
    }

    template <raden::util::StrongIdType K, class T>
    static void CollectVarIdsImpl(const VarArray<K, T>& array, std::vector<VarId>& out) {
        CollectVarIdsImpl(detail::VarsOf(array), out);
    }

    template <InputDescriptor D>
    static void CollectVarIdsImpl(const D& descriptor, std::vector<VarId>& out) {
        const auto static_inputs = InputTraits<D>::StaticInputs(descriptor);
        CollectVarIdsImpl(static_inputs, out, std::make_index_sequence<std::tuple_size_v<decltype(static_inputs)>>{});
    }

    template <class Tuple, std::size_t... I>
    static void CollectVarIdsImpl(const Tuple& t, std::vector<VarId>& out, std::index_sequence<I...>) {
        (CollectVarIdsImpl(std::get<I>(t), out), ...);
    }

    template <class... Xs>
    static std::vector<VarId> CollectVarIds(const std::tuple<Xs...>& vars) {
        static_assert((InvariantInput<Xs> && ...),
                      "tupleの要素はVar<T>、VarArray、Var<T>を最終的な要素とするIdVector / std::vector、"
                      "または入力記述子でなければなりません。");

        std::vector<VarId> out;
        CollectVarIdsImpl(vars, out, std::index_sequence_for<Xs...>{});
        return out;
    }

    template <SpecKind K, class... H>
    static std::vector<VarId> CollectVarIds(const Spec<K, H...>& vars) {
        return CollectVarIds(vars.tuple_);
    }

    template <class X>
    static std::vector<VarId> CollectVarIds(const X& var) {
        static_assert(
            IsVarLikeV<X>,
            "変数はVar<T>、VarArray、またはVar<T>を最終的な要素とするIdVector / std::vectorでなければなりません。");

        std::vector<VarId> out;
        CollectVarIdsImpl(var, out);
        return out;
    }
};
}  // namespace detail

}  // namespace raden::cbls

#endif  // RADEN_CBLS_VAR_H
