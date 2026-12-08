#ifndef NACRE_AUDIT_DETAIL_OCCURRENCE_H
#define NACRE_AUDIT_DETAIL_OCCURRENCE_H

#include <algorithm>
#include <cstddef>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

#include "nacre/audit/detail/evaluate.h"
#include "nacre/audit/detail/node.h"

namespace nacre::audit::detail {

struct Occurrence {
    Value inner;
    std::size_t position;
};

struct ValueHash {
    std::size_t operator()(const Value& value) const noexcept { return HashValue(value); }
};

class OccurrenceTally {
   public:
    struct Entry {
        std::size_t group;
        Occurrence occurrence;
    };

    explicit OccurrenceTally(std::size_t fixed_groups = 0) : counts_(fixed_groups) {}

    std::size_t GroupOf(const Value& value) {
        const auto [found, inserted] = ids_.emplace(value, counts_.size());
        if (inserted) {
            counts_.push_back(0);
            values_.push_back(value);
        }
        return found->second;
    }

    void Add(std::size_t group, Occurrence occurrence) {
        ++counts_[group];
        entries_.emplace_back(group, std::move(occurrence));
    }

    [[nodiscard]] std::size_t Groups() const noexcept { return counts_.size(); }

    [[nodiscard]] std::size_t CountOf(std::size_t group) const { return counts_[group]; }

    [[nodiscard]] const Value& ValueOfGroup(std::size_t group) const { return values_[group]; }

    void Arrange() {
        std::stable_sort(entries_.begin(), entries_.end(),
                         [](const Entry& lhs, const Entry& rhs) { return lhs.group < rhs.group; });
        starts_.assign(counts_.size() + 1, 0);
        for (std::size_t group = 0; group < counts_.size(); ++group) {
            starts_[group + 1] = starts_[group] + counts_[group];
        }
    }

    [[nodiscard]] std::span<const Entry> EntriesOf(std::size_t group) const {
        return std::span<const Entry>(entries_).subspan(starts_[group], counts_[group]);
    }

   private:
    std::vector<std::size_t> counts_;
    std::vector<Entry> entries_;
    std::vector<std::size_t> starts_;
    std::unordered_map<Value, std::size_t, ValueHash> ids_;
    std::vector<Value> values_;
};

}  // namespace nacre::audit::detail

#endif  // NACRE_AUDIT_DETAIL_OCCURRENCE_H
