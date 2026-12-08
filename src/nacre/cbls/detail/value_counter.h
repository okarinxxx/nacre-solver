#ifndef NACRE_CBLS_DETAIL_VALUE_COUNTER_H
#define NACRE_CBLS_DETAIL_VALUE_COUNTER_H

#include <algorithm>
#include <boost/unordered/unordered_flat_map.hpp>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <ostream>
#include <utility>
#include <vector>

#include "nacre/cbls/detail/history_var_impl.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/cbls/var_impl.h"
#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/func.h"
#include "nacre/util/hash.h"
#include "nacre/util/near_equal.h"
#include "nacre/util/stream_operators.h"

namespace nacre {
namespace testing {
class TestAccessor;
}
namespace cbls {
namespace detail {
template <class Value>
struct ValueHasher {
    std::size_t operator()(const Value& value) const noexcept {
        if constexpr (nacre::util::DeterministicHashable<Value>) {
            return static_cast<std::size_t>(nacre::util::HashableValue(value));
        } else {
            static_assert(noexcept(std::hash<Value>{}(value)),
                          "std::hash の特殊化が noexcept でないため出現数表で使用できません。");
            return std::hash<Value>{}(value);
        }
    }
};

template <class Value>
class ValueCounter {
   public:
    ValueCounter() = default;

    bool Add(const Value& value) { return Apply<true>(value, +1); }

    bool Remove(const Value& value) { return Apply<true>(value, -1); }

    std::int64_t DistinctCount() const noexcept { return static_cast<std::int64_t>(counts_.size()); }

    std::int64_t Count(const Value& value) const {
        const auto it = counts_.find(value);
        return it == counts_.end() ? 0 : it->second;
    }

    friend std::ostream& operator<<(std::ostream& os, const ValueCounter& counter) {
        os << "distinct=" << counter.DistinctCount() << " {";
        for (const auto& [value, count] : counter.Entries()) {
            nacre::PrintTo(os, value) << ":" << count << " ";
        }
        return os << "}";
    }

    bool operator==(const ValueCounter& other) const {
        if (counts_.size() != other.counts_.size()) return false;
        for (const auto& [value, count] : counts_) {
            if (other.Count(value) != count) return false;
        }
        return true;
    }

   private:
    friend class detail::HistoryVarImpl<VarImpl<ValueCounter<Value>>, ValueCounter<Value>>;
    friend class ::nacre::testing::TestAccessor;

    friend bool CustomNearEqual(std::type_identity<ValueCounter>, const ValueCounter& a, const ValueCounter& b) {
        if constexpr (nacre::util::ExactScalar<Value>) {
            return a == b;
        } else {
            static_assert(std::totally_ordered<Value>,
                          "浮動小数を含みうる値の出現数表を比べるには、値に全順序 (operator<) が必要です。");
            if (a.DistinctCount() != b.DistinctCount()) return false;
            const auto lhs = a.Entries();
            const auto rhs = b.Entries();
            std::size_t i = 0;
            std::size_t j = 0;
            std::int64_t lhs_left = lhs.empty() ? 0 : lhs[0].second;
            std::int64_t rhs_left = rhs.empty() ? 0 : rhs[0].second;
            while (i < lhs.size() && j < rhs.size()) {
                if (!nacre::util::NearEqual(lhs[i].first, rhs[j].first)) return false;
                const std::int64_t taken = std::min(lhs_left, rhs_left);
                lhs_left -= taken;
                rhs_left -= taken;
                if (lhs_left == 0 && ++i < lhs.size()) lhs_left = lhs[i].second;
                if (rhs_left == 0 && ++j < rhs.size()) rhs_left = rhs[j].second;
            }
            return i == lhs.size() && j == rhs.size();
        }
    }

    std::vector<std::pair<Value, std::int64_t>> Entries() const {
        std::vector<std::pair<Value, std::int64_t>> entries(counts_.begin(), counts_.end());
        if constexpr (std::totally_ordered<Value>) {
            std::ranges::sort(entries, {}, &std::pair<Value, std::int64_t>::first);
        }
        return entries;
    }

    void BeginTransaction() {
        operations_.clear();
        in_transaction_ = true;
    }

    ValueCounter& Assign(const ValueCounter& other) {
        counts_ = other.counts_;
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
            const auto [value, sign] = operations_.back();
            operations_.pop_back();
            Apply<false>(value, -sign);
        }
        in_transaction_ = false;
    }

    template <bool record_operation>
    bool Apply(const Value& value, const std::int8_t sign) {
        bool crossed_zero = false;
        if (sign > 0) {
            crossed_zero = ++counts_[value] == 1;
        } else {
            const auto it = counts_.find(value);
            if constexpr (nacre::kIsDebug) {
                if (it == counts_.end()) [[unlikely]] {
                    throw nacre::util::Exception("出現数が 0 の値を除去しました。value = " +
                                                     nacre::util::ToString(value));
                }
            }
            if (--it->second == 0) {
                counts_.erase(it);
                crossed_zero = true;
            }
        }
        if constexpr (record_operation) {
            if (in_transaction_) operations_.emplace_back(value, sign);
        }
        return crossed_zero;
    }

    boost::unordered_flat_map<Value, std::int64_t, ValueHasher<Value>> counts_;
    std::vector<std::pair<Value, std::int8_t>> operations_;
    bool in_transaction_ = false;
};
}  // namespace detail

template <class Value>
class VarImpl<detail::ValueCounter<Value>>
    : public detail::HistoryVarImpl<VarImpl<detail::ValueCounter<Value>>, detail::ValueCounter<Value>> {
    using Base = detail::HistoryVarImpl<VarImpl<detail::ValueCounter<Value>>, detail::ValueCounter<Value>>;

   public:
    VarImpl() = default;

    explicit VarImpl(const detail::ValueCounter<Value>& value) : Base(value) {}
};

template <class Value>
struct VarAccessorCapability<detail::ValueCounter<Value>> {
    static constexpr bool kSettable = false;
    static constexpr bool kHasPrev = false;
    static constexpr bool kHasChanged = false;
    static constexpr bool kMutable = true;
};
}  // namespace cbls
}  // namespace nacre

#endif  // NACRE_CBLS_DETAIL_VALUE_COUNTER_H
