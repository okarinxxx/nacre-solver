#ifndef RADEN_CBLS_EXPR_LEAF_H
#define RADEN_CBLS_EXPR_LEAF_H

#include <memory>
#include <optional>
#include <type_traits>

#include "raden/cbls/definition.h"
#include "raden/cbls/detail/constant_pool.h"
#include "raden/cbls/var.h"
#include "raden/util/id_vector.h"
#include "raden/util/strong_id.h"
#include "raden/util/traits.h"

namespace raden::cbls {

namespace detail {
struct LeafAccess;

template <class T>
inline constexpr bool kSharesConstValue =
    !std::is_arithmetic_v<raden::util::UnwrapOptionalT<T>> &&
    !(std::is_trivially_copyable_v<T> && sizeof(T) <= sizeof(std::shared_ptr<const T>));

template <class T>
using ConstLeafStorageT = std::conditional_t<kSharesConstValue<T>, std::shared_ptr<const T>, T>;
}  // namespace detail

/**
 * @brief Var をラップする葉ノード。非算術型の値には演算子が定義どおり適用される (意味論はユーザー責務)。
 * @note optional 変数は演算子を透過する (nullopt が伝播する)。剥がすのは ValueOr / HasValue。
 */
template <class T>
struct VarLeaf {
    static_assert(CblsVarType<T>, "式に載せる算術型の変数は文字型以外のスカラー型でなければなりません。");
    Var<T> var;
    using value_type = T;
};

template <class T>
struct ConstLeaf {
    static_assert(CblsScalar<T>, "式の定数の型は文字型以外のスカラー型でなければなりません。");
    T value;
    detail::Issuer issuer;
    using value_type = T;
};

template <class T>
    requires std::is_arithmetic_v<T>
struct ConstLeaf<std::optional<T>> {
    static_assert(CblsScalar<T>, "式の定数の型は文字型以外のスカラー型でなければなりません。");
    std::optional<T> value;
    detail::Issuer issuer;
    using value_type = std::optional<T>;
};

template <class T>
    requires(!std::is_arithmetic_v<T>)
struct ConstLeaf<T> {
    static_assert(!std::is_same_v<T, std::nullopt_t>,
                  "std::nullopt は If の枝 (If(cond, x, std::nullopt)) にだけ置けます。"
                  "「無」との比較は HasValue(expr) で表してください。");

   public:
    using value_type = T;

   private:
    friend struct detail::LeafAccess;

    ConstLeaf(detail::ConstLeafStorageT<T> value, const ConstantId id, const detail::Issuer issuer) noexcept
        : value_(std::move(value)), id_(id), issuer_(issuer) {}

    detail::ConstLeafStorageT<T> value_;
    ConstantId id_;
    detail::Issuer issuer_;
};

/**
 * @brief 要素ごとの変数群 `IdVector<Key, Var<T>>` をラップする配列の葉ノード。非算術型の要素には演算子が定義どおり
 *        適用される (意味論はユーザー責務)。
 * @note optional 変数配列の葉 `fo[t]` は演算子を透過する (nullopt が伝播する)。optional のキーの配列の葉は Select
 * のキーになる。
 */
template <raden::util::StrongIdType Key, class T>
class VarArrayLeaf {
    static_assert(CblsVarType<T>, "式に載せる配列の算術型の要素は文字型以外のスカラー型でなければなりません。");

   public:
    using value_type = T;
    using key_type = Key;

   private:
    friend struct detail::LeafAccess;

    explicit VarArrayLeaf(raden::util::IdVector<Key, Var<T>> vars) noexcept : vars_(std::move(vars)) {}

    raden::util::IdVector<Key, Var<T>> vars_;
};

/**
 * @brief 要素ごとの定数群 `IdVector<Key, T>` をラップする配列の葉ノード。非算術型 (構造体等) の要素は `Field` で
 *        メンバを取り出すか、演算子が定義どおり適用される (意味論はユーザー責務)。
 * @note optional の定数配列も演算子を透過する (optional のキーの配列として Select のキーにもなる)。
 */
template <raden::util::StrongIdType Key, class T>
class ConstArrayLeaf {
    static_assert(CblsVarType<T>, "式の定数配列の算術型の要素は文字型以外のスカラー型でなければなりません。");

   public:
    using value_type = T;
    using key_type = Key;

   private:
    friend struct detail::LeafAccess;

    ConstArrayLeaf(std::shared_ptr<const raden::util::IdVector<Key, T>> values, const ConstantId id,
                   const detail::Issuer issuer) noexcept
        : values_(std::move(values)), id_(id), issuer_(issuer) {}

    std::shared_ptr<const raden::util::IdVector<Key, T>> values_;
    ConstantId id_;
    detail::Issuer issuer_;
};

/**
 * @brief 表を単一の動的なキーで引く葉ノード (`w[k]`)。
 * @tparam S 単一キーの選択記述子型。
 * @note optional のキーで引いた葉の値は optional で、演算子を透過する。剥がすのは ValueOr / HasValue。
 */
template <class S>
class EntryLeaf {
    static_assert(CblsVarType<typename S::value_type>,
                  "式に載せる算術型の要素は文字型以外のスカラー型でなければなりません。");

   public:
    using value_type = typename S::value_type;

   private:
    friend struct detail::LeafAccess;

    EntryLeaf(S selection, const Var<value_type> var) noexcept(std::is_nothrow_move_constructible_v<S>)
        : selection_(std::move(selection)), var_(var) {}

    S selection_;
    Var<value_type> var_;
};

namespace detail {
template <class T>
concept NonScalarConstValue = !std::is_arithmetic_v<raden::util::UnwrapOptionalT<T>>;

template <class X>
struct IsNonScalarConstLeaf : std::false_type {};
template <NonScalarConstValue T>
struct IsNonScalarConstLeaf<ConstLeaf<T>> : std::true_type {};
template <class X>
inline constexpr bool IsNonScalarConstLeafV = IsNonScalarConstLeaf<std::remove_cvref_t<X>>::value;

template <class X>
struct IsConstLeaf : std::false_type {};
template <class T>
struct IsConstLeaf<ConstLeaf<T>> : std::true_type {};
template <class X>
inline constexpr bool IsConstLeafV = IsConstLeaf<std::remove_cvref_t<X>>::value;

template <class X>
struct IsEntryLeaf : std::false_type {};
template <class S>
struct IsEntryLeaf<EntryLeaf<S>> : std::true_type {};
template <class X>
inline constexpr bool IsEntryLeafV = IsEntryLeaf<std::remove_cvref_t<X>>::value;

template <class X>
struct IsVarArrayLeaf : std::false_type {};
template <raden::util::StrongIdType Key, class T>
struct IsVarArrayLeaf<VarArrayLeaf<Key, T>> : std::true_type {};
template <class X>
inline constexpr bool IsVarArrayLeafV = IsVarArrayLeaf<std::remove_cvref_t<X>>::value;

template <class X>
struct IsConstArrayLeaf : std::false_type {};
template <raden::util::StrongIdType Key, class T>
struct IsConstArrayLeaf<ConstArrayLeaf<Key, T>> : std::true_type {};
template <class X>
inline constexpr bool IsConstArrayLeafV = IsConstArrayLeaf<std::remove_cvref_t<X>>::value;

struct LeafAccess {
    template <NonScalarConstValue T>
    static ConstLeaf<T> MakeConstLeaf(ConstLeafStorageT<T> value, const ConstantId id, const Issuer issuer) noexcept {
        return ConstLeaf<T>(std::move(value), id, issuer);
    }
    template <NonScalarConstValue T>
    static const ConstLeafStorageT<T>& Stored(const ConstLeaf<T>& leaf) noexcept {
        return leaf.value_;
    }
    template <NonScalarConstValue T>
    static ConstantId ConstantIdOf(const ConstLeaf<T>& leaf) noexcept {
        return leaf.id_;
    }
    template <NonScalarConstValue T>
    static Issuer IssuerOf(const ConstLeaf<T>& leaf) noexcept {
        return leaf.issuer_;
    }
    template <class S>
    static EntryLeaf<S> MakeEntry(S selection, const Var<typename S::value_type> var) noexcept(
        std::is_nothrow_move_constructible_v<S>) {
        return EntryLeaf<S>(std::move(selection), var);
    }
    template <class S>
    static const S& Selection(const EntryLeaf<S>& leaf) noexcept {
        return leaf.selection_;
    }
    template <class S>
    static Var<typename S::value_type> VarOf(const EntryLeaf<S>& leaf) noexcept {
        return leaf.var_;
    }
    template <raden::util::StrongIdType Key, class T>
    static VarArrayLeaf<Key, T> MakeVar(raden::util::IdVector<Key, Var<T>> vars) noexcept {
        return VarArrayLeaf<Key, T>(std::move(vars));
    }
    template <raden::util::StrongIdType Key, class T>
    static ConstArrayLeaf<Key, T> MakeConst(std::shared_ptr<const raden::util::IdVector<Key, T>> values,
                                            const ConstantId id, const Issuer issuer) noexcept {
        return ConstArrayLeaf<Key, T>(std::move(values), id, issuer);
    }
    template <raden::util::StrongIdType Key, class T>
    static const raden::util::IdVector<Key, Var<T>>& Vars(const VarArrayLeaf<Key, T>& leaf) noexcept {
        return leaf.vars_;
    }
    template <raden::util::StrongIdType Key, class T>
    static const std::shared_ptr<const raden::util::IdVector<Key, T>>& SharedValues(
        const ConstArrayLeaf<Key, T>& leaf) noexcept {
        return leaf.values_;
    }
    template <raden::util::StrongIdType Key, class T>
    static ConstantId ConstantIdOf(const ConstArrayLeaf<Key, T>& leaf) noexcept {
        return leaf.id_;
    }
    template <raden::util::StrongIdType Key, class T>
    static Issuer IssuerOf(const ConstArrayLeaf<Key, T>& leaf) noexcept {
        return leaf.issuer_;
    }
};

template <raden::util::StrongIdType Key, class T>
VarArrayLeaf<Key, T> MakeVarArrayLeaf(raden::util::IdVector<Key, Var<T>> vars) noexcept {
    return LeafAccess::MakeVar(std::move(vars));
}

template <raden::util::StrongIdType Key, class T>
ConstArrayLeaf<Key, T> MakeConstArrayLeaf(std::shared_ptr<const raden::util::IdVector<Key, T>> values,
                                          const ConstantId id, const Issuer issuer) noexcept {
    return LeafAccess::MakeConst(std::move(values), id, issuer);
}

template <raden::util::StrongIdType Key, class T>
const raden::util::IdVector<Key, Var<T>>& LeafVarsOf(const VarArrayLeaf<Key, T>& leaf) noexcept {
    return LeafAccess::Vars(leaf);
}

template <raden::util::StrongIdType Key, class T>
const raden::util::IdVector<Key, T>& LeafValuesOf(const ConstArrayLeaf<Key, T>& leaf) noexcept {
    return *LeafAccess::SharedValues(leaf);
}

template <raden::util::StrongIdType Key, class T>
const std::shared_ptr<const raden::util::IdVector<Key, T>>& LeafSharedValuesOf(
    const ConstArrayLeaf<Key, T>& leaf) noexcept {
    return LeafAccess::SharedValues(leaf);
}

template <raden::util::StrongIdType Key, class T>
ConstantId LeafConstantIdOf(const ConstArrayLeaf<Key, T>& leaf) noexcept {
    return LeafAccess::ConstantIdOf(leaf);
}

template <raden::util::StrongIdType Key, class T>
Issuer LeafIssuerOf(const ConstArrayLeaf<Key, T>& leaf) noexcept {
    return LeafAccess::IssuerOf(leaf);
}

template <class T>
ConstLeaf<T> MakeLiteralConstLeaf(T value) noexcept(!kSharesConstValue<T> && std::is_nothrow_move_constructible_v<T>) {
    if constexpr (kSharesConstValue<T>) {
        return LeafAccess::MakeConstLeaf<T>(std::make_shared<const T>(std::move(value)), ConstantId::Undefined(),
                                            Issuer::Internal());
    } else if constexpr (NonScalarConstValue<T>) {
        return LeafAccess::MakeConstLeaf<T>(std::move(value), ConstantId::Undefined(), Issuer::Internal());
    } else {
        return ConstLeaf<T>{std::move(value), Issuer::Internal()};
    }
}

template <NonScalarConstValue T>
ConstLeaf<T> MakeConstLeaf(ConstLeafStorageT<T> value, const ConstantId id, const Issuer issuer) noexcept {
    return LeafAccess::MakeConstLeaf<T>(std::move(value), id, issuer);
}

template <NonScalarConstValue T>
    requires kSharesConstValue<T>
const std::shared_ptr<const T>& LeafSharedValueOf(const ConstLeaf<T>& leaf) noexcept {
    return LeafAccess::Stored(leaf);
}

template <class T>
const T& LeafValueOf(const ConstLeaf<T>& leaf) noexcept {
    if constexpr (kSharesConstValue<T>) {
        return *LeafAccess::Stored(leaf);
    } else if constexpr (NonScalarConstValue<T>) {
        return LeafAccess::Stored(leaf);
    } else {
        return leaf.value;
    }
}

template <NonScalarConstValue T>
ConstantId LeafConstantIdOf(const ConstLeaf<T>& leaf) noexcept {
    return LeafAccess::ConstantIdOf(leaf);
}

template <class T>
Issuer LeafIssuerOf(const ConstLeaf<T>& leaf) noexcept {
    if constexpr (NonScalarConstValue<T>) {
        return LeafAccess::IssuerOf(leaf);
    } else {
        return leaf.issuer;
    }
}

template <class S>
EntryLeaf<S> MakeEntryLeaf(S selection, const Var<typename S::value_type> var = {}) noexcept(
    std::is_nothrow_move_constructible_v<S>) {
    return LeafAccess::MakeEntry(std::move(selection), var);
}

template <class S>
const S& EntrySelectionOf(const EntryLeaf<S>& leaf) noexcept {
    return LeafAccess::Selection(leaf);
}

template <class S>
Var<typename S::value_type> EntryVarOf(const EntryLeaf<S>& leaf) noexcept {
    return LeafAccess::VarOf(leaf);
}

template <class ModelT, class S>
Var<typename S::value_type> LowerEntry(ModelT& model, const S& selection);
}  // namespace detail

}  // namespace raden::cbls

#endif  // RADEN_CBLS_EXPR_LEAF_H
