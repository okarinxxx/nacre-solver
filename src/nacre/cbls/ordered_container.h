#ifndef NACRE_CBLS_ORDERED_CONTAINER_H
#define NACRE_CBLS_ORDERED_CONTAINER_H

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <iterator>
#include <span>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "nacre/cbls/membership_op.h"
#include "nacre/cbls/ordered_op.h"
#include "nacre/cbls/permutation.h"
#include "nacre/cbls/sequence.h"
#include "nacre/cbls/sequence_op.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/cbls/var_ref.h"
#include "nacre/util/strong_id.h"
#include "nacre/util/traits.h"
#include "nacre/util/variant_visitor.h"

namespace nacre::cbls {

/** @brief 位置の逆引きと操作履歴を持つ順序コンテナ。 */
template <class C>
concept OrderedContainer = SequenceContainer<C> || PermutationContainer<C>;

/** @brief 位置を逆引きできる順序。順序コンテナと、順序を持つキーの view が満たす。 */
template <class M>
concept OrderedPositions =
    nacre::util::StrongIdType<typename std::remove_cvref_t<M>::value_type> &&
    requires(const std::remove_cvref_t<M> m, const typename std::remove_cvref_t<M>::value_type e) {
        m.begin();
        m.end();
        { m.size() } -> std::convertible_to<std::size_t>;
        { m.contains(e) } -> std::convertible_to<bool>;
        { m.GetPosition(e) } -> std::convertible_to<std::size_t>;
    };

namespace detail {

template <OrderedContainer Master>
void CollectOrderTouchedElems(const Master& master, std::vector<typename Master::value_type>& out) {
    using T = typename Master::value_type;
    const auto& operations = master.GetOperations();
    if (operations.empty()) return;

    const auto collect = [&](const T elem) { out.push_back(elem); };
    ForEachMembershipOp(operations, collect, collect);

    bool has_reverse = false;
    bool has_move_range = false;
    for (const auto& operation : operations) {
        has_reverse |= std::holds_alternative<ReverseOp<T>>(operation);
        has_move_range |= std::holds_alternative<MoveRangeOp<T>>(operation);
    }

    const bool handled_by_name = !has_reverse && (!has_move_range || operations.size() == 1);
    if (handled_by_name) {
        for (const auto& operation : operations) {
            nacre::util::VisitVariant(
                operation, [&](const MoveOp<T>& op) { out.push_back(op.elem); },
                [&](const SwapOp<T>& op) {
                    out.push_back(op.elem1);
                    out.push_back(op.elem2);
                },
                [&](const MoveRangeOp<T>& op) {
                    for (std::size_t i = op.dst_index; i < op.dst_index + op.length; ++i) out.push_back(master[i]);
                },
                [](const InsertOp<T>&) {}, [](const EraseOp<T>&) {}, [](const InsertRangeOp<T>&) {},
                [](const EraseRangeOp<T>&) {}, [](const EraseInsertOp<T>&) {}, [](const ReverseOp<T>&) {});
        }
        return;
    }

    const AffectedIndexRange range = GetAffectedIndexRange(operations);
    if (master.empty() || range.min_index > range.max_index) return;
    const std::size_t last = std::min(range.max_index, master.size() - 1);
    for (std::size_t i = range.min_index; i <= last; ++i) out.push_back(master[i]);
}

template <class Ordered, class Pred>
std::size_t OrderedPartitionPoint(const Ordered& seq, std::size_t first, std::size_t last, const Pred& pred) {
    if constexpr (std::random_access_iterator<decltype(seq.IteratorAt(first))>) {
        const auto begin = seq.IteratorAt(0);
        const auto it = std::partition_point(begin + static_cast<std::ptrdiff_t>(first),
                                             begin + static_cast<std::ptrdiff_t>(last), pred);
        return static_cast<std::size_t>(it - begin);
    } else {
        while (first < last) {
            const std::size_t mid = first + (last - first) / 2;
            if (pred(seq[mid])) {
                first = mid + 1;
            } else {
                last = mid;
            }
        }
        return first;
    }
}

template <OrderedPositions Master, class OutStorage>
std::size_t PositionBefore(const Master& master, const Sequence<typename Master::value_type, OutStorage>& out,
                           const std::size_t first, const std::size_t last, const std::size_t master_pos) {
    return OrderedPartitionPoint(out, first, last, [&](const typename Master::value_type kept) {
        return master.GetPosition(kept) < master_pos;
    });
}

template <nacre::util::StrongIdType T, class KeepsBefore, class TStorage = detail::OrderedStorage<T>>
void PlaceInsertions(const Sequence<T, TStorage>& out, const std::span<std::pair<std::size_t, T>> placed,
                     const std::size_t erase_count, const KeepsBefore& keeps_before) {
    std::size_t old_pos = 0;
    std::size_t erased_seen = 0;
    for (std::size_t j = 0; erase_count + j < placed.size(); ++j) {
        while (true) {
            const std::size_t segment_end = erased_seen < erase_count ? placed[erased_seen].first : out.size();
            old_pos =
                OrderedPartitionPoint(out, old_pos, segment_end, [&](const T kept) { return keeps_before(kept, j); });
            if (old_pos < segment_end || erased_seen == erase_count) break;
            ++erased_seen;
            ++old_pos;
        }
        placed[erase_count + j].first = old_pos - erased_seen + j;
    }
}

template <nacre::util::StrongIdType T, class TStorage = detail::OrderedStorage<T>>
void WriteSubsequenceDiff(VarAccessor& va, const VarWriteRef<Sequence<T, TStorage>>& out_ref,
                          const std::span<const std::pair<std::size_t, T>> erased,
                          const std::span<const std::pair<std::size_t, T>> inserted) {
    if (std::ranges::equal(erased, inserted)) return;
    if (erased.size() == 1 && inserted.size() == 1 && erased[0].second == inserted[0].second) {
        va.MutateValue(out_ref).Move(erased[0].first, inserted[0].first);
        return;
    }
    va.MutateValue(out_ref).EraseInsert(erased, inserted);
}

struct NoSubsequenceWrite {
    template <class Erased, class Inserted>
    void operator()(const Erased&, const Inserted&) const noexcept {}
};

template <OrderedPositions Master, class IsMember, class OutStorage, class OnWrite = NoSubsequenceWrite>
void ReconcileOrderedSubsequence(VarAccessor& va, const Master& master,
                                 const VarWriteRef<Sequence<typename Master::value_type, OutStorage>>& out_ref,
                                 const std::span<const typename Master::value_type> order_touched,
                                 const std::span<const typename Master::value_type> value_touched,
                                 const IsMember& is_member,
                                 std::vector<std::pair<std::size_t, typename Master::value_type>>& placed,
                                 const OnWrite& on_write = {}) {
    using T = typename Master::value_type;
    using Placed = std::pair<std::size_t, T>;
    const Sequence<T, OutStorage>& out = va.GetValue(out_ref);

    if (order_touched.size() + value_touched.size() == 1) {
        const bool by_order = !order_touched.empty();
        const T elem = by_order ? order_touched.front() : value_touched.front();
        const bool was_member = out.contains(elem);
        const bool is_member_now = master.contains(elem) && is_member(elem);
        if (was_member && !is_member_now) {
            if constexpr (std::is_same_v<OnWrite, NoSubsequenceWrite>) {
                va.MutateValue(out_ref).Erase(elem);
            } else {
                const Placed erased{out.GetPosition(elem), elem};
                va.MutateValue(out_ref).Erase(elem);
                on_write(std::span<const Placed>(&erased, 1), std::span<const Placed>());
            }
        } else if (!was_member && is_member_now) {
            const Placed inserted{PositionBefore(master, out, 0, out.size(), master.GetPosition(elem)), elem};
            va.MutateValue(out_ref).Insert(inserted.first, elem);
            on_write(std::span<const Placed>(), std::span<const Placed>(&inserted, 1));
        } else if (was_member && by_order) {
            const std::size_t old_pos = out.GetPosition(elem);
            const std::size_t master_pos = master.GetPosition(elem);
            std::size_t new_pos = PositionBefore(master, out, 0, old_pos, master_pos);
            if (new_pos == old_pos) new_pos = PositionBefore(master, out, old_pos + 1, out.size(), master_pos) - 1;
            if (new_pos != old_pos) {
                va.MutateValue(out_ref).Move(old_pos, new_pos);
                const Placed erased{old_pos, elem};
                const Placed inserted{new_pos, elem};
                on_write(std::span<const Placed>(&erased, 1), std::span<const Placed>(&inserted, 1));
            }
        }
        return;
    }

    placed.clear();
    for (const T elem : order_touched) {
        if (out.contains(elem)) placed.emplace_back(out.GetPosition(elem), elem);
    }
    for (const T elem : value_touched) {
        if (out.contains(elem) && !(master.contains(elem) && is_member(elem))) {
            placed.emplace_back(out.GetPosition(elem), elem);
        }
    }
    std::sort(placed.begin(), placed.end());
    placed.erase(std::unique(placed.begin(), placed.end()), placed.end());
    const std::size_t erase_count = placed.size();

    for (const T elem : order_touched) {
        if (master.contains(elem) && is_member(elem)) placed.emplace_back(master.GetPosition(elem), elem);
    }
    for (const T elem : value_touched) {
        if (!out.contains(elem) && master.contains(elem) && is_member(elem)) {
            placed.emplace_back(master.GetPosition(elem), elem);
        }
    }
    const auto inserted_begin = placed.begin() + static_cast<std::ptrdiff_t>(erase_count);
    std::sort(inserted_begin, placed.end());
    placed.erase(std::unique(inserted_begin, placed.end()), placed.end());

    PlaceInsertions(out, std::span(placed), erase_count, [&](const T kept, const std::size_t j) {
        return master.GetPosition(kept) < placed[erase_count + j].first;
    });
    const std::span<const Placed> all(placed);
    WriteSubsequenceDiff(va, out_ref, all.first(erase_count), all.subspan(erase_count));
    if constexpr (!std::is_same_v<OnWrite, NoSubsequenceWrite>) {
        if (!std::ranges::equal(all.first(erase_count), all.subspan(erase_count))) {
            on_write(all.first(erase_count), all.subspan(erase_count));
        }
    }
}

}  // namespace detail

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_ORDERED_CONTAINER_H
