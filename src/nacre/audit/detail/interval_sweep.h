#ifndef NACRE_AUDIT_DETAIL_INTERVAL_SWEEP_H
#define NACRE_AUDIT_DETAIL_INTERVAL_SWEEP_H

#include <algorithm>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <queue>
#include <set>
#include <span>
#include <utility>
#include <vector>

#include "nacre/audit/result.h"
#include "nacre/util/interval.h"
#include "nacre/util/near_equal.h"

namespace nacre::audit::detail {

template <class V>
concept SweepEndpoint = std::same_as<V, std::int64_t> || std::same_as<V, double>;

template <SweepEndpoint V>
bool Before(V lhs, V rhs) {
    if constexpr (std::same_as<V, double>) {
        return lhs < rhs && !util::NearEqual(lhs, rhs);
    } else {
        return lhs < rhs;
    }
}

template <SweepEndpoint V>
bool IsReversed(const util::Interval<V>& span) {
    return Before(span.end, span.start);
}

template <SweepEndpoint V>
bool IsEmpty(const util::Interval<V>& span) {
    return !Before(span.start, span.end);
}

template <SweepEndpoint V>
struct OverlapPair {
    std::size_t first;
    std::size_t second;
    util::Interval<V> overlap;
};

template <SweepEndpoint V>
std::vector<OverlapPair<V>> FindOverlaps(std::span<const util::Interval<V>> spans) {
    std::vector<std::size_t> order;
    for (std::size_t item = 0; item < spans.size(); ++item) {
        if (!IsEmpty(spans[item])) {
            order.push_back(item);
        }
    }
    std::ranges::stable_sort(order,
                             [&](std::size_t lhs, std::size_t rhs) { return spans[lhs].start < spans[rhs].start; });
    using Ending = std::pair<V, std::size_t>;
    std::priority_queue<Ending, std::vector<Ending>, std::greater<Ending>> by_end;
    std::set<std::size_t> active;
    std::vector<OverlapPair<V>> pairs;
    for (std::size_t position = 0; position < order.size(); ++position) {
        const util::Interval<V>& current = spans[order[position]];
        while (!by_end.empty() && !Before(current.start, by_end.top().first)) {
            active.erase(by_end.top().second);
            by_end.pop();
        }
        for (const std::size_t earlier_position : active) {
            const util::Interval<V>& earlier = spans[order[earlier_position]];
            if (Before(earlier.start, current.end) && Before(current.start, earlier.end)) {
                pairs.emplace_back(
                    order[earlier_position], order[position],
                    util::Interval<V>{std::max(earlier.start, current.start), std::min(earlier.end, current.end)});
            }
        }
        active.insert(position);
        by_end.emplace(current.end, position);
    }
    return pairs;
}

template <SweepEndpoint V, SweepEndpoint D>
struct Overload {
    util::Interval<V> time;
    D load;
    std::vector<std::size_t> active;
};

template <SweepEndpoint V, SweepEndpoint D>
struct CumulativeOutcome {
    std::vector<Overload<V, D>> overloads;
    std::optional<std::pair<V, UnevaluableReason>> failure;
};

class RealLoad {
   public:
    explicit RealLoad(std::size_t leaves) {
        while (size_ < leaves) {
            size_ *= 2;
        }
        tree_.assign(2 * size_, 0.0);
    }

    void Set(std::size_t leaf, double demand) {
        std::size_t node = size_ + leaf;
        tree_[node] = demand;
        for (node /= 2; node >= 1; node /= 2) {
            tree_[node] = tree_[2 * node] + tree_[2 * node + 1];
        }
    }

    [[nodiscard]] double Total() const noexcept { return tree_[1]; }

   private:
    std::size_t size_ = 1;
    std::vector<double> tree_;
};

class IntLoad {
   public:
    void Add(std::int64_t demand) noexcept { Shift(static_cast<std::uint64_t>(demand), demand < 0 ? -1 : 0); }

    void Remove(std::int64_t demand) noexcept {
        Shift(std::uint64_t{0} - static_cast<std::uint64_t>(demand), demand > 0 ? -1 : 0);
    }

    [[nodiscard]] bool Fits() const noexcept {
        return (high_ == 0 && low_ <= kMaxLow) || (high_ == -1 && low_ > kMaxLow);
    }

    [[nodiscard]] std::int64_t Total() const noexcept { return static_cast<std::int64_t>(low_); }

   private:
    static constexpr std::uint64_t kMaxLow = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());

    void Shift(std::uint64_t low, std::int64_t high) noexcept {
        const std::uint64_t sum = low_ + low;
        high_ += high + (sum < low_ ? 1 : 0);
        low_ = sum;
    }

    std::uint64_t low_ = 0;
    std::int64_t high_ = 0;
};

template <SweepEndpoint V, SweepEndpoint D>
class CumulativeSweep {
   public:
    CumulativeSweep(std::span<const util::Interval<V>> spans, std::span<const D> demands, D capacity)
        : spans_(spans), demands_(demands), capacity_(capacity) {
        if constexpr (std::same_as<D, double>) {
            real_.emplace(spans.size());
        }
    }

    CumulativeOutcome<V, D> Run() {
        std::vector<std::size_t> starts;
        for (std::size_t item = 0; item < spans_.size(); ++item) {
            if (!IsEmpty(spans_[item]) && demands_[item] != D{0}) {
                starts.push_back(item);
            }
        }
        std::ranges::stable_sort(
            starts, [&](std::size_t lhs, std::size_t rhs) { return spans_[lhs].start < spans_[rhs].start; });
        using Ending = std::pair<V, std::size_t>;
        std::priority_queue<Ending, std::vector<Ending>, std::greater<Ending>> by_end;
        std::size_t next_start = 0;
        CumulativeOutcome<V, D> outcome;
        std::optional<Overload<V, D>> open;
        while (next_start < starts.size() || !by_end.empty()) {
            V now = by_end.empty() ? spans_[starts[next_start]].start : by_end.top().first;
            if (next_start < starts.size()) {
                now = std::min(now, spans_[starts[next_start]].start);
            }
            for (; next_start < starts.size() && !(now < spans_[starts[next_start]].start); ++next_start) {
                const std::size_t item = starts[next_start];
                Apply(Event{true, item});
                by_end.emplace(spans_[item].end, item);
            }
            while (!by_end.empty() && !Before(now, by_end.top().first)) {
                Apply(Event{false, by_end.top().second});
                by_end.pop();
            }
            if (open.has_value()) {
                open->time.end = now;
                outcome.overloads.push_back(std::move(*open));
                open.reset();
            }
            if (const std::optional<UnevaluableReason> reason = LoadFault()) {
                outcome.failure = std::pair{now, *reason};
                return outcome;
            }
            if (!active_.empty() && Greater(Load(), capacity_)) {
                open.emplace(util::Interval<V>{now, now}, Load(),
                             std::vector<std::size_t>(active_.begin(), active_.end()));
            }
        }
        return outcome;
    }

   private:
    struct Event {
        bool starts;
        std::size_t item;
    };

    static bool Greater(D load, D capacity) { return Before(capacity, load); }

    void Apply(const Event& event) {
        if (event.starts) {
            active_.insert(event.item);
        } else {
            active_.erase(event.item);
        }
        if constexpr (std::same_as<D, double>) {
            real_->Set(event.item, event.starts ? demands_[event.item] : 0.0);
        } else if (event.starts) {
            integer_.Add(demands_[event.item]);
        } else {
            integer_.Remove(demands_[event.item]);
        }
    }

    std::optional<UnevaluableReason> LoadFault() const {
        if constexpr (std::same_as<D, double>) {
            return std::isfinite(real_->Total()) ? std::nullopt : std::optional(UnevaluableReason::NonFinite);
        } else {
            return integer_.Fits() ? std::nullopt : std::optional(UnevaluableReason::Overflow);
        }
    }

    D Load() const {
        if constexpr (std::same_as<D, double>) {
            return real_->Total();
        } else {
            return integer_.Total();
        }
    }

    std::span<const util::Interval<V>> spans_;
    std::span<const D> demands_;
    D capacity_;
    std::set<std::size_t> active_;
    IntLoad integer_;
    std::optional<RealLoad> real_;
};

template <SweepEndpoint V, SweepEndpoint D>
CumulativeOutcome<V, D> FindOverloads(std::span<const util::Interval<V>> spans, std::span<const D> demands,
                                      D capacity) {
    return CumulativeSweep<V, D>(spans, demands, capacity).Run();
}

}  // namespace nacre::audit::detail

#endif  // NACRE_AUDIT_DETAIL_INTERVAL_SWEEP_H
