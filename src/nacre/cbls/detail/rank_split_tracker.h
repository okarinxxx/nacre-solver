#ifndef NACRE_CBLS_DETAIL_RANK_SPLIT_TRACKER_H
#define NACRE_CBLS_DETAIL_RANK_SPLIT_TRACKER_H

#include <concepts>
#include <cstddef>
#include <iterator>
#include <optional>
#include <ostream>
#include <set>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/cbls/detail/aggregate_guards.h"
#include "nacre/cbls/detail/history_var_impl.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/cbls/var_impl.h"
#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/func.h"
#include "nacre/util/near_equal.h"
#include "nacre/util/stream_operators.h"

namespace nacre {
namespace testing {
class TestAccessor;
}
namespace cbls {
namespace detail {
template <class R>
concept RankSplitRule = std::copyable<R> && std::equality_comparable<R> && requires(const R& rule, std::size_t n) {
    { rule.LowerCount(n) } noexcept -> std::same_as<std::size_t>;
    { R::kSumsUpper } -> std::convertible_to<bool>;
};

struct MedianSplit {
    static constexpr bool kSumsUpper = false;

    std::size_t LowerCount(const std::size_t n) const noexcept { return n - n / 2; }

    bool operator==(const MedianSplit&) const = default;
};

struct KthSplit {
    static constexpr bool kSumsUpper = false;

    std::size_t k = 0;

    std::size_t LowerCount(const std::size_t n) const noexcept { return n < k ? n : k; }

    bool operator==(const KthSplit&) const = default;
};

struct SumTopKSplit {
    static constexpr bool kSumsUpper = true;

    std::size_t k = 0;

    std::size_t LowerCount(const std::size_t n) const noexcept { return n < k ? 0 : n - k; }

    bool operator==(const SumTopKSplit&) const = default;
};

template <class Value>
struct UpperSumState {
    WrappingSum<Value> sum{};
    WrappingSum<Value> saved{};
};

struct NoUpperSum {};

template <class Value, RankSplitRule Rule>
class RankSplitTracker {
   public:
    RankSplitTracker() = default;

    explicit RankSplitTracker(const Rule& rule) : rule_(rule) {}

    void Add(const Value& value) { Apply<true>(std::nullopt, value); }

    void Remove(const Value& value) { Apply<true>(value, std::nullopt); }

    void Replace(const Value& old_value, const Value& new_value) { Apply<true>(old_value, new_value); }

    std::size_t Size() const noexcept { return lower_.size() + upper_.size(); }

    bool Empty() const noexcept { return lower_.empty() && upper_.empty(); }

    const Rule& GetRule() const noexcept { return rule_; }

    const Value& LowerMax() const {
        CheckNotEmpty(lower_, "下側の最大値");
        return *lower_.rbegin();
    }

    const Value& UpperMin() const {
        CheckNotEmpty(upper_, "上側の最小値");
        return *upper_.begin();
    }

    Value UpperSum() const noexcept(!nacre::kIsDebug)
        requires Rule::kSumsUpper
    {
        return upper_sum_.sum.Get();
    }

    friend std::ostream& operator<<(std::ostream& os, const RankSplitTracker& tracker) {
        os << "size=" << tracker.Size() << " {";
        for (const Value& value : tracker.lower_) nacre::PrintTo(os, value) << " ";
        os << "|";
        for (const Value& value : tracker.upper_) nacre::PrintTo(os << " ", value);
        os << "}";
        if constexpr (Rule::kSumsUpper) nacre::PrintTo(os << " upper_sum=", tracker.upper_sum_.sum.Wrapped());
        return os;
    }

    bool operator==(const RankSplitTracker& other) const {
        return rule_ == other.rule_ && lower_ == other.lower_ && upper_ == other.upper_;
    }

   private:
    friend class detail::HistoryVarImpl<VarImpl<RankSplitTracker<Value, Rule>>, RankSplitTracker<Value, Rule>>;
    friend class ::nacre::testing::TestAccessor;

    friend bool CustomNearEqual(std::type_identity<RankSplitTracker>, const RankSplitTracker& a,
                                const RankSplitTracker& b) {
        return a.rule_ == b.rule_ && nacre::util::NearEqual(a.lower_, b.lower_) &&
               nacre::util::NearEqual(a.upper_, b.upper_);
    }

    struct Operation {
        std::optional<Value> removed;
        std::optional<Value> added;
    };

    void BeginTransaction() {
        operations_.clear();
        if constexpr (Rule::kSumsUpper) upper_sum_.saved = upper_sum_.sum;
        in_transaction_ = true;
    }

    RankSplitTracker& Assign(const RankSplitTracker& other) {
        rule_ = other.rule_;
        lower_ = other.lower_;
        upper_ = other.upper_;
        upper_sum_ = other.upper_sum_;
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
            const Operation operation = std::move(operations_.back());
            operations_.pop_back();
            Apply<false>(operation.added, operation.removed);
        }
        if constexpr (Rule::kSumsUpper) upper_sum_.sum = upper_sum_.saved;
        in_transaction_ = false;
    }

    template <bool record_operation>
    void Apply(const std::optional<Value>& removed, const std::optional<Value>& added) {
        if (removed.has_value()) {
            auto node = ExtractOne(*removed);
            if (added.has_value()) {
                node.value() = *added;
                Insert(*added, std::move(node));
            }
        } else if (added.has_value()) {
            Insert(*added, *added);
        }
        Rebalance();

        if constexpr (record_operation) {
            if (in_transaction_) operations_.emplace_back(removed, added);
        }
    }

    typename std::multiset<Value>::node_type ExtractOne(const Value& value) {
        const bool value_is_in_lower = !lower_.empty() && !(*lower_.rbegin() < value);
        std::multiset<Value>& side = value_is_in_lower ? lower_ : upper_;
        const auto it = side.find(value);
        if constexpr (nacre::kIsDebug) {
            if (it == side.end()) [[unlikely]] {
                throw nacre::util::Exception("含まれていない値を除去しました。value = " +
                                                 nacre::util::ToString(value));
            }
        }
        if (!value_is_in_lower) LeaveUpper(*it);
        return side.extract(it);
    }

    std::multiset<Value>& SideFor(const Value& value) {
        if (!lower_.empty()) return *lower_.rbegin() < value ? upper_ : lower_;
        return !upper_.empty() && *upper_.begin() < value ? upper_ : lower_;
    }

    template <class Element>
    void Insert(const Value& value, Element&& element) {
        std::multiset<Value>& side = SideFor(value);
        if (&side == &upper_) EnterUpper(value);
        side.insert(std::forward<Element>(element));
    }

    void EnterUpper([[maybe_unused]] const Value& value) noexcept {
        if constexpr (Rule::kSumsUpper) upper_sum_.sum.Add(value);
    }

    void LeaveUpper([[maybe_unused]] const Value& value) noexcept {
        if constexpr (Rule::kSumsUpper) upper_sum_.sum.Sub(value);
    }

    void Rebalance() {
        const std::size_t lower_count = rule_.LowerCount(Size());
        if (lower_.size() > lower_count) {
            const auto it = std::prev(lower_.end());
            EnterUpper(*it);
            upper_.insert(lower_.extract(it));
        } else if (lower_.size() < lower_count) {
            const auto it = upper_.begin();
            LeaveUpper(*it);
            lower_.insert(upper_.extract(it));
        }
        if constexpr (nacre::kIsDebug) {
            if (lower_.size() != lower_count) [[unlikely]] {
                throw nacre::util::Exception("分け方の規則が 1 回の変異で下側の件数を 2 以上動かしました。");
            }
        }
    }

    static void CheckNotEmpty([[maybe_unused]] const std::multiset<Value>& side, [[maybe_unused]] const char* what) {
        if constexpr (nacre::kIsDebug) {
            if (side.empty()) [[unlikely]] {
                throw nacre::util::Exception(std::string("空の側から") + what + "を読み出しました。");
            }
        }
    }

    Rule rule_{};
    std::multiset<Value> lower_;
    std::multiset<Value> upper_;
    std::conditional_t<Rule::kSumsUpper, UpperSumState<Value>, NoUpperSum> upper_sum_{};
    std::vector<Operation> operations_;
    bool in_transaction_ = false;
};
}  // namespace detail

template <class Value, detail::RankSplitRule Rule>
class VarImpl<detail::RankSplitTracker<Value, Rule>>
    : public detail::HistoryVarImpl<VarImpl<detail::RankSplitTracker<Value, Rule>>,
                                    detail::RankSplitTracker<Value, Rule>> {
    using Base =
        detail::HistoryVarImpl<VarImpl<detail::RankSplitTracker<Value, Rule>>, detail::RankSplitTracker<Value, Rule>>;

   public:
    VarImpl() = default;

    explicit VarImpl(const detail::RankSplitTracker<Value, Rule>& value) : Base(value) {}
};

template <class Value, detail::RankSplitRule Rule>
struct VarAccessorCapability<detail::RankSplitTracker<Value, Rule>> {
    static constexpr bool kSettable = false;
    static constexpr bool kHasPrev = false;
    static constexpr bool kHasChanged = false;
    static constexpr bool kMutable = true;
};
}  // namespace cbls
}  // namespace nacre

#endif  // NACRE_CBLS_DETAIL_RANK_SPLIT_TRACKER_H
