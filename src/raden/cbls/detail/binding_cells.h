#ifndef RADEN_CBLS_DETAIL_BINDING_CELLS_H
#define RADEN_CBLS_DETAIL_BINDING_CELLS_H

#include <algorithm>
#include <boost/unordered/unordered_flat_map.hpp>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <ostream>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#include "raden/cbls/detail/history_var_impl.h"
#include "raden/cbls/var_accessor.h"
#include "raden/cbls/var_impl.h"
#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/strong_id.h"

namespace raden {
namespace testing {
class TestAccessor;
}
namespace cbls {
namespace detail {

template <raden::util::StrongIdType Position>
class BindingCells {
   public:
    static constexpr std::uint64_t kNoCombo = std::numeric_limits<std::uint64_t>::max();
    static constexpr std::size_t kArrayIndexPerPosition = 4;

    BindingCells() = default;

    BindingCells(const std::vector<std::uint64_t>& combo_of, const std::uint64_t combo_count)
        : combo_count_(combo_count),
          cell_is_combo_(combo_count <= combo_of.size()),
          cell_of_combo_in_array_(!cell_is_combo_ && combo_count <= kArrayIndexPerPosition * combo_of.size()),
          combo_of_(combo_of.size(), combo_count),
          cell_of_(combo_of.size()),
          slot_of_(combo_of.size()) {
        const std::size_t cell_count = (cell_is_combo_ ? combo_count : combo_of.size()) + 1;
        members_.resize(cell_count);
        combo_of_cell_.assign(cell_count, kNoCombo);
        if (cell_is_combo_) {
            for (std::uint64_t c = 0; c < combo_count; ++c) combo_of_cell_[c] = c;
        }
        combo_of_cell_.back() = combo_count;
        if (cell_of_combo_in_array_) cell_of_combo_.assign(combo_count, kNoCell);
        std::vector<Position>& null_members = members_.back();
        for (std::size_t t = 0; t < combo_of.size(); ++t) {
            cell_of_[t] = NullCell();
            slot_of_[t] = static_cast<std::uint32_t>(null_members.size());
            null_members.push_back(Position::FromIndex(t));
        }
        NoTouch no_touch;
        for (std::size_t t = 0; t < combo_of.size(); ++t) Apply<false>(Position::FromIndex(t), combo_of[t], no_touch);
    }

    std::size_t PositionCount() const noexcept { return combo_of_.size(); }
    std::uint64_t ComboCount() const noexcept { return combo_count_; }
    std::size_t CellCount() const noexcept { return members_.size(); }
    std::uint32_t NullCell() const noexcept { return static_cast<std::uint32_t>(members_.size() - 1); }
    std::uint64_t ComboOf(const Position t) const noexcept { return combo_of_[t.ToIndex()]; }
    std::uint32_t CellOf(const Position t) const noexcept { return cell_of_[t.ToIndex()]; }
    std::uint64_t ComboOfCell(const std::uint32_t c) const noexcept { return combo_of_cell_[c]; }
    std::span<const Position> Members(const std::uint32_t c) const noexcept { return members_[c]; }
    std::size_t Count(const std::uint32_t c) const noexcept { return members_[c].size(); }

    template <class OnTouch>
    void Move(const Position t, const std::uint64_t to, OnTouch&& on_touch) {
        Apply<true>(t, to, on_touch);
    }

    friend std::ostream& operator<<(std::ostream& os, const BindingCells& cells) {
        os << "{";
        for (std::size_t t = 0; t < cells.combo_of_.size(); ++t) os << t << ":" << cells.combo_of_[t] << " ";
        return os << "}";
    }

    bool operator==(const BindingCells& other) const {
        return combo_count_ == other.combo_count_ && combo_of_ == other.combo_of_;
    }
    friend bool CustomNearEqual(std::type_identity<BindingCells>, const BindingCells& a, const BindingCells& b) {
        return a == b;
    }

   private:
    friend class detail::HistoryVarImpl<VarImpl<BindingCells<Position>>, BindingCells<Position>>;
    friend class ::raden::testing::TestAccessor;

    static constexpr std::uint32_t kNoCell = std::numeric_limits<std::uint32_t>::max();

    struct NoTouch {
        void operator()(std::uint32_t) const noexcept {}
    };

    void BeginTransaction() {
        operations_.clear();
        in_transaction_ = true;
    }

    BindingCells& Assign(const BindingCells& other) {
        *this = other;
        return *this;
    }

    void Commit() {
        operations_.clear();
        in_transaction_ = false;
    }

    void Rollback() {
        if (!in_transaction_) return;
        NoTouch no_touch;
        while (!operations_.empty()) {
            const auto [t, from] = operations_.back();
            operations_.pop_back();
            Apply<false>(t, from, no_touch);
        }
        in_transaction_ = false;
    }

    template <bool record_operation, class OnTouch>
    void Apply(const Position t, const std::uint64_t to, OnTouch& on_touch) {
        const std::size_t index = t.ToIndex();
        const std::uint64_t from = combo_of_[index];
        if (from == to) return;
        Detach(t, from, on_touch);
        Attach(t, to, on_touch);
        combo_of_[index] = to;
        if constexpr (record_operation) {
            if (in_transaction_) operations_.emplace_back(t, from);
        }
    }

    template <class OnTouch>
    void Detach(const Position t, const std::uint64_t from, OnTouch& on_touch) {
        const std::size_t index = t.ToIndex();
        const std::uint32_t c = cell_of_[index];
        on_touch(c);
        std::vector<Position>& members = members_[c];
        const std::uint32_t slot = slot_of_[index];
        const Position last = members.back();
        members[slot] = last;
        slot_of_[last.ToIndex()] = slot;
        members.pop_back();
        if (IsNullCombo(from) || cell_is_combo_) return;
        const bool cell_keyed_by_this_position = c == index;
        if (members.empty()) {
            combo_of_cell_[c] = kNoCombo;
            SetCellOfCombo(from, kNoCell);
        } else if (cell_keyed_by_this_position) {
            const Position smallest_remaining = *std::min_element(members.begin(), members.end());
            RekeyCell(c, static_cast<std::uint32_t>(smallest_remaining.ToIndex()), from, on_touch);
        }
    }

    template <class OnTouch>
    void Attach(const Position t, const std::uint64_t to, OnTouch& on_touch) {
        const auto index = static_cast<std::uint32_t>(t.ToIndex());
        std::uint32_t c = NullCell();
        if (!IsNullCombo(to)) {
            if (cell_is_combo_) {
                c = static_cast<std::uint32_t>(to);
            } else {
                if constexpr (raden::kIsDebug) {
                    if (!members_[index].empty()) [[unlikely]] {
                        throw raden::util::Exception("BindingCells: 組へ入れる位置の器が空ではありません。");
                    }
                }
                const std::uint32_t found = CellOfCombo(to);
                const bool combo_has_cell = found != kNoCell;
                if (combo_has_cell && found > index) RekeyCell(found, index, to, on_touch);
                c = combo_has_cell && found < index ? found : index;
            }
        }
        on_touch(c);
        if (!IsNullCombo(to) && combo_of_cell_[c] != to) {
            combo_of_cell_[c] = to;
            if (!cell_is_combo_) SetCellOfCombo(to, c);
        }
        std::vector<Position>& members = members_[c];
        slot_of_[index] = static_cast<std::uint32_t>(members.size());
        members.push_back(t);
        cell_of_[index] = c;
    }

    template <class OnTouch>
    void RekeyCell(const std::uint32_t from, const std::uint32_t to, const std::uint64_t combo, OnTouch& on_touch) {
        on_touch(from);
        on_touch(to);
        std::swap(members_[from], members_[to]);
        for (const Position m : members_[to]) cell_of_[m.ToIndex()] = to;
        combo_of_cell_[to] = combo;
        combo_of_cell_[from] = kNoCombo;
        SetCellOfCombo(combo, to);
    }

    bool IsNullCombo(const std::uint64_t combo) const noexcept { return combo == combo_count_; }

    std::uint32_t CellOfCombo(const std::uint64_t combo) const {
        if (cell_of_combo_in_array_) return cell_of_combo_[combo];
        const auto found = cell_of_combo_map_.find(combo);
        return found == cell_of_combo_map_.end() ? kNoCell : found->second;
    }
    void SetCellOfCombo(const std::uint64_t combo, const std::uint32_t c) {
        if (cell_of_combo_in_array_) {
            cell_of_combo_[combo] = c;
        } else if (c == kNoCell) {
            cell_of_combo_map_.erase(combo);
        } else {
            cell_of_combo_map_.insert_or_assign(combo, c);
        }
    }

    std::uint64_t combo_count_ = 0;
    bool cell_is_combo_ = true;
    bool cell_of_combo_in_array_ = false;
    std::vector<std::uint64_t> combo_of_;
    std::vector<std::uint32_t> cell_of_;
    std::vector<std::uint32_t> slot_of_;
    std::vector<std::vector<Position>> members_;
    std::vector<std::uint64_t> combo_of_cell_;
    std::vector<std::uint32_t> cell_of_combo_;
    boost::unordered_flat_map<std::uint64_t, std::uint32_t> cell_of_combo_map_;
    std::vector<std::pair<Position, std::uint64_t>> operations_;
    bool in_transaction_ = false;
};

}  // namespace detail

template <raden::util::StrongIdType Position>
class VarImpl<detail::BindingCells<Position>>
    : public detail::HistoryVarImpl<VarImpl<detail::BindingCells<Position>>, detail::BindingCells<Position>> {
    using Base = detail::HistoryVarImpl<VarImpl<detail::BindingCells<Position>>, detail::BindingCells<Position>>;

   public:
    VarImpl() = default;

    explicit VarImpl(const detail::BindingCells<Position>& value) : Base(value) {}
};

template <raden::util::StrongIdType Position>
struct VarAccessorCapability<detail::BindingCells<Position>> {
    static constexpr bool kSettable = false;
    static constexpr bool kHasPrev = false;
    static constexpr bool kHasChanged = false;
    static constexpr bool kMutable = true;
};

}  // namespace cbls

}  // namespace raden

#endif  // RADEN_CBLS_DETAIL_BINDING_CELLS_H
