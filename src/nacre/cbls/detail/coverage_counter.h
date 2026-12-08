#ifndef NACRE_CBLS_DETAIL_COVERAGE_COUNTER_H
#define NACRE_CBLS_DETAIL_COVERAGE_COUNTER_H

#include <cstddef>
#include <cstdint>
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

template <nacre::util::StrongIdType T>
class CoverageCounter {
   public:
    CoverageCounter() = default;

    bool Add(const T elem) { return Apply<true>(elem, +1); }

    bool Remove(const T elem) { return Apply<true>(elem, -1); }

    std::int64_t DistinctCount() const noexcept { return static_cast<std::int64_t>(covered_.size()); }

    std::int64_t Count(const T elem) const noexcept {
        const std::size_t index = elem.ToIndex();
        return index < entries_.size() ? entries_[index].count : 0;
    }

    void RemoveAll() {
        while (!covered_.empty()) Apply<true>(covered_.back(), -1);
    }

    friend std::ostream& operator<<(std::ostream& os, const CoverageCounter& counter) {
        os << "distinct=" << counter.DistinctCount() << " {";
        for (std::size_t i = 0; i < counter.entries_.size(); ++i) {
            if (counter.entries_[i].count != 0) os << i << ":" << counter.entries_[i].count << " ";
        }
        return os << "}";
    }

    bool operator==(const CoverageCounter& other) const {
        if (covered_.size() != other.covered_.size()) return false;
        for (const T elem : covered_) {
            if (Count(elem) != other.Count(elem)) return false;
        }
        return true;
    }
    friend bool CustomNearEqual(std::type_identity<CoverageCounter>, const CoverageCounter& a,
                                const CoverageCounter& b) {
        return a == b;
    }

   private:
    friend class detail::HistoryVarImpl<VarImpl<CoverageCounter<T>>, CoverageCounter<T>>;
    friend class ::nacre::testing::TestAccessor;

    void BeginTransaction() {
        operations_.clear();
        in_transaction_ = true;
    }

    CoverageCounter& Assign(const CoverageCounter& other) {
        entries_ = other.entries_;
        covered_ = other.covered_;
        operations_ = other.operations_;
        return *this;
    }

    void Commit() {
        operations_.clear();
        in_transaction_ = false;
    }

    void Rollback() {
        if (!in_transaction_) return;
        while (!operations_.empty()) {
            const auto [elem, sign] = operations_.back();
            operations_.pop_back();
            Apply<false>(elem, static_cast<std::int8_t>(-sign));
        }
        in_transaction_ = false;
    }

    template <bool record_operation>
    bool Apply(const T elem, const std::int8_t sign) {
        const std::size_t index = elem.ToIndex();
        if (index >= entries_.size()) [[unlikely]] {
            entries_.resize(index + 1);
        }
        Entry& entry = entries_[index];
        bool crossed = false;
        if (sign > 0) {
            crossed = entry.count++ == 0;
            if (crossed) {
                entry.position = static_cast<std::uint32_t>(covered_.size());
                covered_.push_back(elem);
            }
        } else {
            if constexpr (nacre::kIsDebug) {
                if (entry.count == 0) [[unlikely]] {
                    throw nacre::util::Exception("被覆数が 0 の要素を減らしました。elem = " +
                                                     nacre::util::ToString(elem));
                }
            }
            crossed = --entry.count == 0;
            if (crossed) {
                const T last = covered_.back();
                covered_[entry.position] = last;
                entries_[last.ToIndex()].position = entry.position;
                covered_.pop_back();
            }
        }
        if constexpr (record_operation) {
            if (in_transaction_) operations_.emplace_back(elem, sign);
        }
        return crossed;
    }

    struct Entry {
        std::uint32_t count = 0;
        std::uint32_t position = 0;
    };

    std::vector<Entry> entries_;
    std::vector<T> covered_;
    std::vector<std::pair<T, std::int8_t>> operations_;
    bool in_transaction_ = false;
};

}  // namespace detail

template <nacre::util::StrongIdType T>
class VarImpl<detail::CoverageCounter<T>>
    : public detail::HistoryVarImpl<VarImpl<detail::CoverageCounter<T>>, detail::CoverageCounter<T>> {
    using Base = detail::HistoryVarImpl<VarImpl<detail::CoverageCounter<T>>, detail::CoverageCounter<T>>;

   public:
    VarImpl() = default;

    explicit VarImpl(const detail::CoverageCounter<T>& value) : Base(value) {}
};

template <nacre::util::StrongIdType T>
struct VarAccessorCapability<detail::CoverageCounter<T>> {
    static constexpr bool kSettable = false;
    static constexpr bool kHasPrev = false;
    static constexpr bool kHasChanged = false;
    static constexpr bool kMutable = true;
};

}  // namespace cbls

}  // namespace nacre

#endif  // NACRE_CBLS_DETAIL_COVERAGE_COUNTER_H
