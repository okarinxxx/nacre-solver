#ifndef NACRE_CBLS_DETAIL_CONCAT_OWNERS_H
#define NACRE_CBLS_DETAIL_CONCAT_OWNERS_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <ostream>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/cbls/detail/history_var_impl.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/cbls/var_impl.h"
#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/func.h"
#include "nacre/util/strong_id.h"

namespace nacre {
namespace testing {
class TestAccessor;
}
namespace cbls {
namespace detail {

template <nacre::util::StrongIdType T, nacre::util::StrongIdType Key>
class ConcatOwners {
   public:
    ConcatOwners() = default;

    Key Of(const T elem) const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            if (At(elem.ToIndex()) == kNone) [[unlikely]] {
                throw nacre::util::Exception("連結の出力に無い要素の持ち主を引きました。elem = " +
                                                 nacre::util::ToString(elem));
            }
        }
        return Key::FromIndex(owner_[elem.ToIndex()]);
    }

    void Set(const T elem, const Key key) { Write(elem, static_cast<std::uint32_t>(key.ToIndex())); }

    void Drop(const T elem) { Write(elem, kNone); }

    friend std::ostream& operator<<(std::ostream& os, const ConcatOwners& owners) {
        os << "{";
        for (std::size_t i = 0; i < owners.owner_.size(); ++i) {
            if (owners.owner_[i] != kNone) os << i << ":" << owners.owner_[i] << " ";
        }
        return os << "}";
    }

    bool operator==(const ConcatOwners& other) const {
        const std::size_t n = std::max(owner_.size(), other.owner_.size());
        for (std::size_t i = 0; i < n; ++i) {
            if (At(i) != other.At(i)) return false;
        }
        return true;
    }
    friend bool CustomNearEqual(std::type_identity<ConcatOwners>, const ConcatOwners& a, const ConcatOwners& b) {
        return a == b;
    }

   private:
    friend class detail::HistoryVarImpl<VarImpl<ConcatOwners<T, Key>>, ConcatOwners<T, Key>>;
    friend class ::nacre::testing::TestAccessor;

    static constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();

    std::uint32_t At(const std::size_t i) const noexcept { return i < owner_.size() ? owner_[i] : kNone; }

    void Write(const T elem, const std::uint32_t owner) {
        const std::size_t i = elem.ToIndex();
        if (i >= owner_.size()) [[unlikely]] {
            if (owner == kNone) return;
            owner_.resize(i + 1, kNone);
        }
        if (owner_[i] == owner) return;
        if (in_transaction_) undo_.emplace_back(i, owner_[i]);
        owner_[i] = owner;
    }

    void BeginTransaction() {
        undo_.clear();
        in_transaction_ = true;
    }

    ConcatOwners& Assign(const ConcatOwners& other) {
        owner_ = other.owner_;
        undo_ = other.undo_;
        return *this;
    }

    void Commit() {
        undo_.clear();
        in_transaction_ = false;
    }

    void Rollback() {
        if (!in_transaction_) return;
        while (!undo_.empty()) {
            const auto [i, owner] = undo_.back();
            undo_.pop_back();
            owner_[i] = owner;
        }
        in_transaction_ = false;
    }

    std::vector<std::uint32_t> owner_;
    std::vector<std::pair<std::size_t, std::uint32_t>> undo_;
    bool in_transaction_ = false;
};

}  // namespace detail

template <nacre::util::StrongIdType T, nacre::util::StrongIdType Key>
class VarImpl<detail::ConcatOwners<T, Key>>
    : public detail::HistoryVarImpl<VarImpl<detail::ConcatOwners<T, Key>>, detail::ConcatOwners<T, Key>> {
    using Base = detail::HistoryVarImpl<VarImpl<detail::ConcatOwners<T, Key>>, detail::ConcatOwners<T, Key>>;

   public:
    VarImpl() = default;

    explicit VarImpl(const detail::ConcatOwners<T, Key>& value) : Base(value) {}
};

template <nacre::util::StrongIdType T, nacre::util::StrongIdType Key>
struct VarAccessorCapability<detail::ConcatOwners<T, Key>> {
    static constexpr bool kSettable = false;
    static constexpr bool kHasPrev = false;
    static constexpr bool kHasChanged = false;
    static constexpr bool kMutable = true;
};

}  // namespace cbls

}  // namespace nacre

#endif  // NACRE_CBLS_DETAIL_CONCAT_OWNERS_H
