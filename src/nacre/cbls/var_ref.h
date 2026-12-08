#ifndef NACRE_CBLS_VAR_REF_H
#define NACRE_CBLS_VAR_REF_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/cbls/var.h"
#include "nacre/cbls/var_adapter.h"
#include "nacre/cbls/var_impl.h"
#include "nacre/util/exception.h"
#include "nacre/util/id_vector.h"

namespace nacre {
namespace testing {
class TestAccessor;
}
namespace cbls {

class NodeDefManager;
class VarAccessor;
template <class T>
class VarReadRef;
namespace detail {
class VarRefUtility;
template <nacre::util::StrongIdType Key, class Ref>
class VarRefArray;
template <class T>
VarReadRef<T> ReadRefOf(const Var<T>& var) noexcept;
}  // namespace detail

/**
 * @brief 読み取り専用の変数ランタイム参照。
 * @invariant 指す変数 (`GetVarId()`) は構築後に変わらない。
 */
template <class T>
class VarReadRef {
   public:
    const VarId& GetVarId() const noexcept { return var_id_; }

   private:
    explicit VarReadRef(const VarId& var_id) : var_id_(var_id) {}

    friend class detail::VarRefUtility;
    template <nacre::util::StrongIdType, class>
    friend class detail::VarRefArray;
    template <class U>
    friend VarReadRef<U> detail::ReadRefOf(const Var<U>& var) noexcept;
    friend class ::nacre::testing::TestAccessor;

    VarId var_id_;
};

namespace detail {
template <class T>
VarReadRef<T> ReadRefOf(const Var<T>& var) noexcept {
    return VarReadRef<T>(var.GetVarId());
}
template <class T>
VarReadRef<T> ReadRefOf(const VarReadRef<T> ref) noexcept {
    return ref;
}
}  // namespace detail

/**
 * @brief 書き込み可能な変数ランタイム参照。
 * @invariant 指す変数 (`GetVarId()`) は構築後に変わらない。
 */
template <class T>
class VarWriteRef {
   public:
    const VarId& GetVarId() const noexcept { return var_id_; }

   private:
    explicit VarWriteRef(const VarId& var_id) : var_id_(var_id) {}

    friend class detail::VarRefUtility;
    template <nacre::util::StrongIdType, class>
    friend class detail::VarRefArray;
    friend class ::nacre::testing::TestAccessor;

    VarId var_id_;
};

/**
 * @brief 定数への読み取り参照。入力ソースが定数表の要素を指すときに返り、変数参照と同じく `VarAccessor::GetValue` /
 *        `Model::GetValue` で読める。
 * @invariant value は参照先の定数より長く生存する記述子 / view が指す実体を指す。
 */
template <class T>
struct ConstRef {
    const T* value;

    const T& Read(const VarAccessor&) const noexcept { return *value; }
};

/**
 * @brief 定数を値で持つ読み取り参照。入力ソースが要素のアドレスを取れない定数表 (`IdVector<Key, bool>` など) の
 *        要素を指すときに返り、`ConstRef` と同じく読める。
 */
template <class T>
    requires std::is_trivially_copyable_v<T>
struct ConstValue {
    T value;

    T Read(const VarAccessor&) const noexcept { return value; }
};

/** @brief `VarAccessor::GetValue` で読める参照体。 */
template <class R>
concept ReadableRef = requires(const R& ref, const VarAccessor& va) { ref.Read(va); };

namespace detail {
template <class X>
inline constexpr bool kIsScalarVarV = false;
template <class T>
inline constexpr bool kIsScalarVarV<Var<T>> = true;

template <nacre::util::StrongIdType Key, class Ref>
class VarRefArray {
   public:
    using key_type = Key;
    using value_type = Ref;

    class Iterator {
       public:
        using iterator_category = std::forward_iterator_tag;
        using value_type = Ref;
        using difference_type = std::ptrdiff_t;
        using pointer = void;
        using reference = Ref;

        Iterator() noexcept = default;
        Iterator(const VarRefArray* array, const std::size_t index) noexcept : array_(array), index_(index) {}

        Ref operator*() const noexcept { return array_->At(index_); }
        Iterator& operator++() noexcept {
            ++index_;
            return *this;
        }
        Iterator operator++(int) noexcept {
            Iterator old = *this;
            ++index_;
            return old;
        }
        bool operator==(const Iterator& other) const noexcept { return index_ == other.index_; }

       private:
        const VarRefArray* array_ = nullptr;
        std::size_t index_ = 0;
    };

    VarRefArray() = default;

    template <class T>
    explicit VarRefArray(const nacre::util::IdVector<Key, Var<T>>& vars) : size_(vars.size()) {
        if (vars.empty()) return;
        base_ = vars[Key::FromIndex(0)].GetVarId();
        bool consecutive = true;
        for (const Key key : vars.GetKeys()) {
            if (vars[key].GetVarId().ToIndex() != base_.ToIndex() + key.ToIndex()) {
                consecutive = false;
                break;
            }
        }
        if (consecutive) return;
        table_.reserve(size_);
        for (const Var<T>& var : vars) table_.push_back(var.GetVarId());
    }

    std::size_t size() const noexcept { return size_; }
    bool empty() const noexcept { return size_ == 0; }
    nacre::util::KeyRange<Key> GetKeys() const noexcept { return nacre::util::KeyRange<Key>(size_); }
    bool IsConsecutive() const noexcept { return table_.empty(); }

    Ref operator[](const Key key) const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            nacre::util::CheckInvalid(key, size_);
        }
        return At(key.ToIndex());
    }
    Ref at(const Key key) const {
        nacre::util::CheckInvalid(key, size_);
        return At(key.ToIndex());
    }
    Ref front() const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            nacre::util::CheckEmpty(*this);
        }
        return At(0);
    }
    Ref back() const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            nacre::util::CheckEmpty(*this);
        }
        return At(size_ - 1);
    }

    Iterator begin() const noexcept { return Iterator(this, 0); }
    Iterator end() const noexcept { return Iterator(this, size_); }

   private:
    Ref At(const std::size_t index) const noexcept {
        return Ref(table_.empty() ? VarId::FromIndex(base_.ToIndex() + index) : table_[index]);
    }

    VarId base_{};
    std::size_t size_ = 0;
    std::vector<VarId> table_;
};

template <nacre::util::StrongIdType Key, class Ref>
nacre::util::IdVector<Key, Ref> ToRefTable(const VarRefArray<Key, Ref>& refs) {
    nacre::util::IdVector<Key, Ref> table;
    table.reserve(refs.size());
    for (const Ref ref : refs) table.push_back(ref);
    return table;
}

class VarRefUtility {
   private:
    friend class ::nacre::cbls::NodeDefManager;
    friend class ::nacre::testing::TestAccessor;

    template <template <class> class RefTemplate, class X>
    struct VarToRef;

    template <template <class> class RefTemplate, class T>
    struct VarToRef<RefTemplate, Var<T>> {
        using type = RefTemplate<T>;
    };

    template <template <class> class RefTemplate, class Key, class V>
    struct VarToRef<RefTemplate, nacre::util::IdVector<Key, V>> {
        using type = nacre::util::IdVector<Key, typename VarToRef<RefTemplate, std::remove_cvref_t<V>>::type>;
    };

    template <template <class> class RefTemplate, class Key, class T>
    struct VarToRef<RefTemplate, nacre::util::IdVector<Key, Var<T>>> {
        using type = VarRefArray<Key, RefTemplate<T>>;
    };

    template <template <class> class RefTemplate, class V>
    struct VarToRef<RefTemplate, std::vector<V>> {
        using type = std::vector<typename VarToRef<RefTemplate, std::remove_cvref_t<V>>::type>;
    };

    template <template <class> class RefTemplate, nacre::util::StrongIdType K, class T>
    struct VarToRef<RefTemplate, VarArray<K, T>> {
        using type = typename VarToRef<RefTemplate, nacre::util::IdVector<K, VarArrayElementT<T>>>::type;
    };

    template <template <class> class RefTemplate, class X>
    using VarToRefT = typename VarToRef<RefTemplate, std::remove_cvref_t<X>>::type;

    template <template <class> class RefTemplate, class T>
    static inline RefTemplate<T> TransformVarToRef(const Var<T>& var) {
        return RefTemplate<T>(var.GetVarId());
    }

    template <template <class> class RefTemplate, class Key, class V>
    static inline VarToRefT<RefTemplate, nacre::util::IdVector<Key, V>> TransformVarToRef(
        const nacre::util::IdVector<Key, V>& src) {
        if constexpr (kIsScalarVarV<std::remove_cvref_t<V>>) {
            return VarToRefT<RefTemplate, nacre::util::IdVector<Key, V>>(src);
        } else {
            VarToRefT<RefTemplate, nacre::util::IdVector<Key, V>> dst;
            dst.reserve(src.size());
            for (const auto& s : src) {
                dst.push_back(TransformVarToRef<RefTemplate>(s));
            }
            return dst;
        }
    }

    template <template <class> class RefTemplate, nacre::util::StrongIdType K, class T>
    static inline VarToRefT<RefTemplate, VarArray<K, T>> TransformVarToRef(const VarArray<K, T>& src) {
        return TransformVarToRef<RefTemplate>(detail::VarsOf(src));
    }

    template <template <class> class RefTemplate, class V>
    static inline VarToRefT<RefTemplate, std::vector<V>> TransformVarToRef(const std::vector<V>& src) {
        VarToRefT<RefTemplate, std::vector<V>> dst;
        dst.reserve(src.size());
        for (const auto& s : src) {
            dst.push_back(TransformVarToRef<RefTemplate>(s));
        }
        return dst;
    }

    template <class X>
    static constexpr std::uint32_t ChannelCount() {
        using D = std::remove_cvref_t<X>;
        if constexpr (InputDescriptor<D> && requires { InputTraits<D>::kChannelCount; }) {
            return InputTraits<D>::kChannelCount;
        } else {
            return 0;
        }
    }

    template <std::size_t I, class... H>
    static constexpr std::uint32_t ChannelBase() {
        constexpr std::array<std::uint32_t, sizeof...(H)> counts{ChannelCount<H>()...};
        std::uint32_t base = 0;
        for (std::size_t j = 0; j < I; ++j) base += counts[j];
        return base;
    }

    template <template <class> class RefTemplate, std::uint32_t ChannelBase, class X>
    static auto TransformInputToRef(const X& x) {
        if constexpr (InputDescriptor<X>) {
            return InputTraits<std::remove_cvref_t<X>>::ToRef(
                x, [](const auto& var) { return TransformVarToRef<RefTemplate>(var); }, ChannelBase);
        } else {
            return TransformVarToRef<RefTemplate>(x);
        }
    }

    template <template <class> class RefTemplate, SpecKind K, class... H>
    static auto TransformVarToRef(const Spec<K, H...>& vars) {
        return TransformSpecToRef<RefTemplate>(vars, std::index_sequence_for<H...>{});
    }

   private:
    template <template <class> class RefTemplate, SpecKind K, class... H, std::size_t... I>
    static auto TransformSpecToRef(const Spec<K, H...>& vars, std::index_sequence<I...>) {
        return std::make_tuple(TransformInputToRef<RefTemplate, ChannelBase<I, H...>()>(std::get<I>(vars.tuple_))...);
    }

   public:
    template <template <class> class RefTemplate, class SpecT>
    struct SpecRefs {
        using type = decltype(TransformVarToRef<RefTemplate>(std::declval<const SpecT&>()));
    };

    template <template <class> class RefTemplate, class SpecT>
    using SpecRefsT = typename SpecRefs<RefTemplate, SpecT>::type;
};
}  // namespace detail

}  // namespace cbls
}  // namespace nacre

#endif  // NACRE_CBLS_VAR_REF_H
