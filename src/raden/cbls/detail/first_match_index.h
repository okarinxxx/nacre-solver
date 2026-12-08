#ifndef RADEN_CBLS_DETAIL_FIRST_MATCH_INDEX_H
#define RADEN_CBLS_DETAIL_FIRST_MATCH_INDEX_H

#include <algorithm>
#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <set>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "raden/cbls/var_expr.h"
#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/id_vector.h"
#include "raden/util/traits.h"

namespace raden::cbls::detail {

template <ExprOp Op>
concept MatchComparisonOp = Op == ExprOp::Eq || Op == ExprOp::Ne || Op == ExprOp::Lt || Op == ExprOp::Gt ||
                            Op == ExprOp::Le || Op == ExprOp::Ge;

template <class Cell>
struct MatchCellTraits {
    using value_type = Cell;
    static constexpr bool kWildcard = false;
    static constexpr bool kSet = false;
};
template <class V>
struct MatchCellTraits<std::optional<V>> : MatchCellTraits<V> {
    static constexpr bool kWildcard = true;
};
template <class V>
struct MatchCellTraits<std::set<V>> {
    using value_type = V;
    static constexpr bool kWildcard = false;
    static constexpr bool kSet = true;
};

template <class Cell>
using MatchValueT = typename MatchCellTraits<Cell>::value_type;

inline constexpr std::size_t kMatchWordBits = 64;

struct MatchRows {
    const std::uint64_t* mask;
    std::size_t first_word;
};

template <ExprOp Op, class V>
    requires MatchComparisonOp<Op>
class MatchColumnTable {
    static_assert(std::totally_ordered<V>,
                  "FirstMatch の条件の列の値型は全順序 (<, ==) を持つ必要があります (索引は相異値をソートして作る)。");
    static constexpr bool kOrdered = Op != ExprOp::Eq && Op != ExprOp::Ne;

   public:
    template <raden::util::StrongIdType Row, class Cell>
    explicit MatchColumnTable(const raden::util::IdVector<Row, Cell>& column)
        : rows_(column.size()), words_((column.size() + kMatchWordBits - 1) / kMatchWordBits) {
        static_assert(std::same_as<MatchValueT<Cell>, V>, "索引の値型とセルの値型が一致しません。");
        static_assert(!MatchCellTraits<Cell>::kSet || !kOrdered,
                      "値の集合のセル (IN) は == / != でだけ比べられます (順序の比較は定義されません)。");
        CollectDistinct(column);
        const std::size_t slot_count = ValueSlotCount() + 1;
        masks_.assign(slot_count * words_, 0);
        first_word_.assign(slot_count, words_);

        std::vector<std::uint64_t> wildcard(words_, 0);
        std::size_t row_index = 0;
        for (const Cell& cell : column) {
            if (IsWildcard(cell)) {
                SetBit(wildcard.data(), row_index);
            } else {
                MarkRow(cell, row_index);
            }
            ++row_index;
        }
        if constexpr (kOrdered) AccumulateOrdered();
        if constexpr (Op == ExprOp::Ne) ComplementNotEqual(column.size());
        for (std::size_t slot = 0; slot < slot_count; ++slot) {
            std::uint64_t* mask = MaskAt(slot);
            for (std::size_t w = 0; w < words_; ++w) mask[w] |= wildcard[w];
        }
        for (std::size_t slot = 0; slot < slot_count; ++slot) {
            const std::uint64_t* mask = MaskAt(slot);
            first_word_[slot] = static_cast<std::size_t>(
                std::find_if(mask, mask + words_, [](const std::uint64_t w) { return w != 0; }) - mask);
        }
    }

    const std::vector<V>& Distinct() const noexcept { return distinct_; }
    const std::vector<std::uint64_t>& Masks() const noexcept { return masks_; }
    const std::vector<std::size_t>& FirstWords() const noexcept { return first_word_; }
    std::size_t Words() const noexcept { return words_; }
    std::size_t Rows() const noexcept { return rows_; }

   private:
    std::size_t ValueSlotCount() const noexcept { return distinct_.size() + 1; }

    std::uint64_t* MaskAt(const std::size_t slot) noexcept { return masks_.data() + slot * words_; }
    const std::uint64_t* MaskAt(const std::size_t slot) const noexcept { return masks_.data() + slot * words_; }
    static void SetBit(std::uint64_t* mask, const std::size_t row_index) noexcept {
        mask[row_index / kMatchWordBits] |= std::uint64_t{1} << (row_index % kMatchWordBits);
    }

    template <class Cell>
    static bool IsWildcard(const Cell& cell) noexcept {
        if constexpr (MatchCellTraits<Cell>::kWildcard) {
            return !cell.has_value();
        } else {
            return false;
        }
    }
    template <class Cell>
    static const auto& Content(const Cell& cell) noexcept {
        if constexpr (MatchCellTraits<Cell>::kWildcard) {
            return *cell;
        } else {
            return cell;
        }
    }

    template <raden::util::StrongIdType Row, class Cell>
    void CollectDistinct(const raden::util::IdVector<Row, Cell>& column) {
        for (const Cell& cell : column) {
            if (IsWildcard(cell)) continue;
            if constexpr (MatchCellTraits<Cell>::kSet) {
                for (const V& v : Content(cell)) distinct_.push_back(v);
            } else {
                distinct_.push_back(Content(cell));
            }
        }
        std::sort(distinct_.begin(), distinct_.end());
        distinct_.erase(std::unique(distinct_.begin(), distinct_.end()), distinct_.end());
    }
    std::size_t DistinctIndexOf(const V& v) const noexcept {
        return static_cast<std::size_t>(std::lower_bound(distinct_.begin(), distinct_.end(), v) - distinct_.begin());
    }

    template <class Cell>
    void MarkRow(const Cell& cell, const std::size_t row_index) {
        if constexpr (MatchCellTraits<Cell>::kSet) {
            for (const V& v : Content(cell)) SetBit(MaskAt(DistinctIndexOf(v)), row_index);
        } else if constexpr (Op == ExprOp::Ge || Op == ExprOp::Gt) {
            const std::size_t lowest_satisfied_slot = DistinctIndexOf(Content(cell)) + 1;
            SetBit(MaskAt(lowest_satisfied_slot), row_index);
        } else {
            SetBit(MaskAt(DistinctIndexOf(Content(cell))), row_index);
        }
    }

    void AccumulateOrdered() noexcept {
        const std::size_t value_slot_count = ValueSlotCount();
        if constexpr (Op == ExprOp::Ge || Op == ExprOp::Gt) {
            for (std::size_t slot = 1; slot < value_slot_count; ++slot) {
                for (std::size_t w = 0; w < words_; ++w) MaskAt(slot)[w] |= MaskAt(slot - 1)[w];
            }
        } else {
            for (std::size_t slot = value_slot_count - 1; slot-- > 0;) {
                for (std::size_t w = 0; w < words_; ++w) MaskAt(slot)[w] |= MaskAt(slot + 1)[w];
            }
        }
    }

    void ComplementNotEqual(const std::size_t rows) noexcept {
        const std::size_t tail_bits = rows % kMatchWordBits;
        const std::uint64_t tail_mask = tail_bits == 0 ? ~std::uint64_t{0} : (std::uint64_t{1} << tail_bits) - 1;
        for (std::size_t slot = 0; slot < ValueSlotCount(); ++slot) {
            std::uint64_t* mask = MaskAt(slot);
            for (std::size_t w = 0; w < words_; ++w) mask[w] = ~mask[w];
            if (words_ > 0) mask[words_ - 1] &= tail_mask;
        }
    }

    std::vector<V> distinct_;
    std::vector<std::uint64_t> masks_;
    std::vector<std::size_t> first_word_;
    std::size_t rows_;
    std::size_t words_;
};

template <ExprOp Op, class V>
    requires MatchComparisonOp<Op>
class MatchColumnIndex {
   public:
    struct Table {
        std::uint32_t distinct_begin;
        std::uint32_t distinct_count;
        std::uint32_t slots_begin;
    };

    MatchColumnIndex() = default;
    template <raden::util::StrongIdType Row, class Cell>
    explicit MatchColumnIndex(const raden::util::IdVector<Row, Cell>& column) {
        static_cast<void>(AddTable(column));
    }

    template <raden::util::StrongIdType Row, class Cell>
    Table AddTable(const raden::util::IdVector<Row, Cell>& column) {
        const MatchColumnTable<Op, V> table(column);
        if (tables_ == 0) {
            rows_ = table.Rows();
            words_ = table.Words();
        } else if (table.Rows() != rows_) {
            throw raden::util::Exception("FirstMatch の条件の列の表の行数が揃っていません。");
        }
        const std::size_t slot_count = table.FirstWords().size();
        if (!(slots_.size() + slot_count * SlotRecordWords() <= std::numeric_limits<std::uint32_t>::max() &&
              distinct_.size() + table.Distinct().size() <= std::numeric_limits<std::uint32_t>::max())) {
            throw raden::util::Exception("FirstMatch の索引の記録が 32 bit の位置に収まりません。");
        }
        const Table header{static_cast<std::uint32_t>(distinct_.size()),
                           static_cast<std::uint32_t>(table.Distinct().size()),
                           static_cast<std::uint32_t>(slots_.size())};
        if (tables_ == 0) front_ = header;
        ++tables_;
        distinct_.insert(distinct_.end(), table.Distinct().begin(), table.Distinct().end());
        slots_.reserve(slots_.size() + slot_count * SlotRecordWords());
        for (std::size_t slot = 0; slot < slot_count; ++slot) {
            slots_.push_back(table.FirstWords()[slot]);
            const auto mask = table.Masks().begin() + static_cast<std::ptrdiff_t>(slot * words_);
            slots_.insert(slots_.end(), mask, mask + static_cast<std::ptrdiff_t>(words_));
        }
        return header;
    }

    const Table& Front() const noexcept { return front_; }

    MatchRows RowsFor(const Table& table, const V& input) const noexcept(!raden::kIsDebug) {
        return RowsAt(table, SlotOf(table, input));
    }
    MatchRows RowsFor(const Table& table, const std::optional<V>& input) const noexcept(!raden::kIsDebug) {
        if (input.has_value()) return RowsFor(table, *input);
        return RowsAt(table, NulloptSlotOf(table));
    }
    template <class View>
        requires requires(const View& view) {
            { view.has_value() } -> std::convertible_to<bool>;
            requires std::same_as<std::remove_cvref_t<decltype(*view)>, V> ||
                         std::same_as<std::remove_cvref_t<decltype(*view)>, std::optional<V>>;
        }
    MatchRows RowsFor(const Table& table, const View& input) const noexcept(!raden::kIsDebug) {
        if (input.has_value()) return RowsFor(table, *input);
        return RowsAt(table, NulloptSlotOf(table));
    }

    std::size_t Words() const noexcept { return words_; }

   private:
    MatchRows RowsAt(const Table& header, const std::size_t slot) const noexcept {
        const std::uint64_t* record = slots_.data() + header.slots_begin + slot * SlotRecordWords();
        const std::uint64_t* mask = record + 1;
        const std::size_t first_word = static_cast<std::size_t>(record[0]);
        return {mask, first_word};
    }

    static std::size_t NulloptSlotOf(const Table& header) noexcept { return header.distinct_count + std::size_t{1}; }

    std::size_t SlotRecordWords() const noexcept { return words_ + 1; }

    std::size_t SlotOf(const Table& header, const V& input) const noexcept {
        const V* const first = distinct_.data() + header.distinct_begin;
        const V* const last = first + header.distinct_count;
        if constexpr (Op == ExprOp::Ge || Op == ExprOp::Lt) {
            return static_cast<std::size_t>(std::upper_bound(first, last, input) - first);
        } else if constexpr (Op == ExprOp::Gt || Op == ExprOp::Le) {
            return static_cast<std::size_t>(std::lower_bound(first, last, input) - first);
        } else {
            const V* const it = std::lower_bound(first, last, input);
            return (it != last && *it == input) ? static_cast<std::size_t>(it - first) : header.distinct_count;
        }
    }

    std::size_t tables_ = 0;
    Table front_{};
    std::vector<V> distinct_;
    std::vector<std::uint64_t> slots_;
    std::size_t rows_ = 0;
    std::size_t words_ = 0;
};

template <std::size_t C>
std::optional<std::size_t> FirstSetBitOfAnd(const std::array<MatchRows, C>& rows, const std::size_t words) noexcept {
    std::size_t start = 0;
    for (const MatchRows& r : rows) start = std::max(start, r.first_word);
    for (std::size_t w = start; w < words; ++w) {
        std::uint64_t acc = rows[0].mask[w];
        for (std::size_t c = 1; c < C && acc != 0; ++c) acc &= rows[c].mask[w];
        if (acc != 0) return w * kMatchWordBits + static_cast<std::size_t>(std::countr_zero(acc));
    }
    return std::nullopt;
}

template <raden::util::StrongIdType Row, class... Columns>
class FirstMatchIndex {
   public:
    explicit FirstMatchIndex(Columns... columns) : columns_(std::move(columns)...) {}

    template <class... Inputs>
    std::optional<Row> operator()(const Inputs&... inputs) const noexcept(!raden::kIsDebug) {
        static_assert(sizeof...(Inputs) == sizeof...(Columns), "入力の数と条件の列の数が一致しません。");
        const std::array<MatchRows, sizeof...(Columns)> rows = RowsOf(std::index_sequence_for<Columns...>{}, inputs...);
        const std::optional<std::size_t> hit = FirstSetBitOfAnd(rows, std::get<0>(columns_).Words());
        if (!hit.has_value()) return std::nullopt;
        return Row(*hit);
    }

   private:
    template <std::size_t... I, class... Inputs>
    std::array<MatchRows, sizeof...(Columns)> RowsOf(std::index_sequence<I...>, const Inputs&... inputs) const
        noexcept(!raden::kIsDebug) {
        return {std::get<I>(columns_).RowsFor(std::get<I>(columns_).Front(), inputs)...};
    }

    std::tuple<Columns...> columns_;
};

}  // namespace raden::cbls::detail

#endif  // RADEN_CBLS_DETAIL_FIRST_MATCH_INDEX_H
