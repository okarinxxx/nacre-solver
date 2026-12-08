#ifndef NACRE_CBLS_COMBINE_H
#define NACRE_CBLS_COMBINE_H

#include <algorithm>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "nacre/cbls/detail/aux_table_role.h"
#include "nacre/cbls/detail/cell_lift.h"
#include "nacre/cbls/detail/concat_owners.h"
#include "nacre/cbls/detail/container_bundle.h"
#include "nacre/cbls/detail/container_lift.h"
#include "nacre/cbls/detail/container_write.h"
#include "nacre/cbls/detail/coverage_counter.h"
#include "nacre/cbls/detail/derived_key_access.h"
#include "nacre/cbls/detail/output_array.h"
#include "nacre/cbls/detail/selection_changes.h"
#include "nacre/cbls/detail/set_net_write.h"
#include "nacre/cbls/diff.h"
#include "nacre/cbls/key_space.h"
#include "nacre/cbls/membership_op.h"
#include "nacre/cbls/model.h"
#include "nacre/cbls/ordered_container.h"
#include "nacre/cbls/permutation.h"
#include "nacre/cbls/select.h"
#include "nacre/cbls/sequence.h"
#include "nacre/cbls/set.h"
#include "nacre/cbls/set_op.h"
#include "nacre/cbls/var.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/cbls/var_ref.h"
#include "nacre/cbls/work_ref.h"
#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/func.h"
#include "nacre/util/hash.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/traits.h"
#include "nacre/util/variant_visitor.h"

namespace nacre::cbls {
/**
 * @brief 整列の向き。同じ値の要素は向きによらず要素 id の昇順に並べる。
 *        optional の値の nullopt は最大として扱う (昇順で末尾、降順で先頭)。
 */
enum class SortOrder : std::uint8_t {
    Ascending,
    Descending,
};

namespace detail {
template <class C, class T>
bool ContainsElem(const C& container, const T elem) {
    if constexpr (requires {
                      { container.contains(elem) } -> std::convertible_to<bool>;
                  }) {
        return container.contains(elem);
    } else {
        return std::find(container.begin(), container.end(), elem) != container.end();
    }
}

template <KeyContainer C, class T>
void AppendNetMembershipElems(const C& container, std::vector<T>& out) {
    KeysViewOf(container).CollectNetMembershipChanged(out);
}

template <KeyContainer C, class T>
void AppendStartElems(const C& container, std::vector<T>& out) {
    const auto net_begin = static_cast<std::ptrdiff_t>(out.size());
    AppendNetMembershipElems(container, out);
    const auto net_count = static_cast<std::ptrdiff_t>(out.size()) - net_begin;
    if (net_count == 0) {
        out.insert(out.end(), container.begin(), container.end());
        return;
    }
    for (const T elem : container) {
        const auto net = out.begin() + net_begin;
        if (!std::binary_search(net, net + net_count, elem)) out.push_back(elem);
    }
    const auto net = out.begin() + net_begin;
    out.erase(std::remove_if(net, net + net_count, [&](const T elem) { return ContainsElem(container, elem); }),
              net + net_count);
}

template <ChurnedSelectionSource Source, class OnAdd, class OnRemove>
std::int64_t ForEachCoverageDelta(const VarAccessor& va, const Source& source, std::vector<std::size_t>& churned,
                                  OnAdd&& add, OnRemove&& remove) {
    const auto apply_ops = [&](const auto& container) { KeysViewOf(container).ForEachMembershipChange(add, remove); };
    source.ForEachWritten([&](auto, const auto& ref) { apply_ops(va.GetValue(ref)); });
    std::int64_t net_entered = 0;
    source.ForEachNetChurned(
        churned,
        [&](auto, const auto& ref) {
            ++net_entered;
            for (const auto elem : va.GetValue(ref)) add(elem);
        },
        [&](auto, const auto& ref) {
            --net_entered;
            const auto& container = va.GetValue(ref);
            apply_ops(container);
            for (const auto elem : container) remove(elem);
        });
    return net_entered;
}

struct NoCoverageCounter {};

template <nacre::util::StrongIdType T>
struct CoverageScratch {
    NetTouches<T> net;
    std::vector<std::size_t> churned;
};

template <nacre::util::StrongIdType T, ChurnedSelectionSource Source, class CounterRef>
void CollectUnionTouches(VarAccessor& va, const Source& source, const CounterRef& counter_ref,
                         CoverageScratch<T>& scratch) {
    NetTouches<T>& net = scratch.net;
    net.touches.clear();
    if constexpr (std::is_same_v<CounterRef, NoCoverageCounter>) {
        ForEachCoverageDelta(
            va, source, scratch.churned, [&net](const T elem) { net.Enter(elem); },
            [&net](const T elem) { net.Leave(elem); });
    } else {
        auto& counter = va.MutateValue(counter_ref);
        ForEachCoverageDelta(
            va, source, scratch.churned,
            [&](const T elem) {
                if (counter.Add(elem)) net.Enter(elem);
            },
            [&](const T elem) {
                if (counter.Remove(elem)) net.Leave(elem);
            });
    }
}

template <nacre::util::StrongIdType T, ChurnedSelectionSource Source, class CounterRef>
void CoverMembers(VarAccessor& va, const Source& source, const CounterRef& counter_ref, std::vector<T>& members) {
    members.clear();
    if constexpr (std::is_same_v<CounterRef, NoCoverageCounter>) {
        for (const auto& [key, ref] : source) {
            const auto& container = va.GetValue(ref);
            members.insert(members.end(), container.begin(), container.end());
        }
    } else {
        auto& counter = va.MutateValue(counter_ref);
        for (const auto& [key, ref] : source) {
            for (const T elem : va.GetValue(ref)) {
                if (counter.Add(elem)) members.push_back(elem);
            }
        }
    }
}

template <nacre::util::StrongIdType T>
void ClearState(CoverageCounter<T>& counter) {
    counter.RemoveAll();
}
template <nacre::util::StrongIdType T, nacre::util::StrongIdType Key>
void ClearState(ConcatOwners<T, Key>&) noexcept {}

template <class CounterRef>
void ClearCoverage(VarAccessor& va, const CounterRef& counter_ref) {
    if constexpr (!std::is_same_v<CounterRef, NoCoverageCounter>) ClearState(va.MutateValue(counter_ref));
}

template <nacre::util::StrongIdType T, ChurnedSelectionSource Source, class CounterRef>
void UncoverStartMembers(VarAccessor& va, const Source& source, const CounterRef& counter_ref,
                         std::vector<T>& scratch) {
    if constexpr (!std::is_same_v<CounterRef, NoCoverageCounter>) {
        if (SelectionChanges::NeedsFullScanOf(va, source)) [[unlikely]] {
            ClearCoverage(va, counter_ref);
            return;
        }
        auto& counter = va.MutateValue(counter_ref);
        source.keys.ForEachAtStart([&](const auto key) {
            scratch.clear();
            AppendStartElems(va.GetValue(source.lookup(key)), scratch);
            for (const T elem : scratch) counter.Remove(elem);
        });
    }
}

template <class CounterRef>
void ResetCoverage(VarAccessor& va, const CounterRef& counter_ref) {
    if constexpr (!std::is_same_v<CounterRef, NoCoverageCounter>) {
        va.RebuildValue(counter_ref, std::remove_cvref_t<decltype(va.GetValue(counter_ref))>{});
    }
}

template <nacre::util::StrongIdType T, ChurnedSelectionSource Source, class CounterRef>
std::vector<T> RebuildUnionMembers(VarAccessor& va, const Source& source, const CounterRef& counter_ref) {
    std::vector<T> members;
    if constexpr (std::is_same_v<CounterRef, NoCoverageCounter>) {
        for (const auto& [key, ref] : source) {
            const auto& container = va.GetValue(ref);
            members.insert(members.end(), container.begin(), container.end());
        }
    } else {
        std::remove_cvref_t<decltype(va.GetValue(counter_ref))> counter;
        for (const auto& [key, ref] : source) {
            for (const T elem : va.GetValue(ref)) {
                if (counter.Add(elem)) members.push_back(elem);
            }
        }
        va.RebuildValue(counter_ref, counter);
    }
    return members;
}

template <class Out, class CounterRef>
void CheckCoverageCount(const VarAccessor& va, const Out& out, const CounterRef& counter_ref) {
    if constexpr (nacre::kIsDebug && !std::is_same_v<CounterRef, NoCoverageCounter>) {
        if (static_cast<std::int64_t>(out.size()) != va.GetValue(counter_ref).DistinctCount()) [[unlikely]] {
            throw nacre::util::Exception("和集合の要素数が被覆数の表の項目数と一致しません。");
        }
    }
}

template <nacre::util::StrongIdType T>
void SplitNetTouches(NetTouches<T>& net, std::vector<T>& erased, std::vector<T>& inserted) {
    auto& touches = net.touches;
    if (touches.size() > 1) std::sort(touches.begin(), touches.end());
    erased.clear();
    inserted.clear();
    for (std::size_t i = 0; i < touches.size();) {
        const T key = touches[i].first;
        int sum = 0;
        for (; i < touches.size() && touches[i].first == key; ++i) sum += touches[i].second;
        if (sum > 0) {
            inserted.push_back(key);
        } else if (sum < 0) {
            erased.push_back(key);
        }
    }
}

template <nacre::util::StrongIdType T, ChurnedSelectionSource Source>
void CheckSingleOwner(const VarAccessor& va, const Source& source, const T elem) {
    std::size_t count = 0;
    for (const auto& [key, ref] : source) {
        if (ContainsElem(va.GetValue(ref), elem)) ++count;
    }
    if (!(count <= 1)) [[unlikely]] {
        throw nacre::util::Exception("複数の入力に同じ要素が含まれています。elem = " +
                                         nacre::util::ToString(elem));
    }
}

template <class Value>
bool SortValueLess(const Value& a, const Value& b) {
    if constexpr (nacre::util::IsOptionalV<Value>) {
        if (!a.has_value()) return false;
        if (!b.has_value()) return true;
        return *a < *b;
    } else {
        return a < b;
    }
}

template <SortOrder kOrder, class Value, nacre::util::StrongIdType T>
bool SortsBefore(const Value& ka, const T a, const Value& kb, const T b) {
    const Value& lo = kOrder == SortOrder::Ascending ? ka : kb;
    const Value& hi = kOrder == SortOrder::Ascending ? kb : ka;
    if (SortValueLess(lo, hi)) return true;
    if (SortValueLess(hi, lo)) return false;
    return a < b;
}

template <nacre::util::StrongIdType T, class S, ChurnedSelectionSource Source, class CounterRef>
void MaintainUnion(VarAccessor& va, const PropagationMode mode, const VarWriteRef<Set<T, S>>& out_ref,
                   const CounterRef& counter_ref, const Source& source,
                   const WorkRef<CoverageScratch<T>>& scratch_ref) {
    if (mode == PropagationMode::Full) [[unlikely]] {
        va.RebuildValue(out_ref, Set<T, S>(RebuildUnionMembers<T>(va, source, counter_ref)));
        return;
    }
    CoverageScratch<T>& scratch = va.MutateValue(scratch_ref);
    CollectUnionTouches(va, source, counter_ref, scratch);
    WriteNetOutputTouches(va, out_ref, scratch.net);
    CheckCoverageCount(va, va.GetValue(out_ref), counter_ref);
}

template <nacre::util::StrongIdType T, ChurnedSelectionSource Source, class OutRefs>
void MaintainCountContaining(VarAccessor& va, const PropagationMode mode, OutRefs& out_refs, const Source& source,
                             std::vector<std::size_t>& churned) {
    if (mode == PropagationMode::Full || SelectionChanges::NeedsFullScanOf(va, source)) [[unlikely]] {
        std::vector<std::int64_t> counts(out_refs.size(), 0);
        for (const auto& [key, ref] : source) {
            for (const T elem : va.GetValue(ref)) {
                if (!(elem.ToIndex() < counts.size())) [[unlikely]] {
                    throw nacre::util::Exception("CountContaining の入力の要素がキー空間の範囲外です。elem = " +
                                                     nacre::util::ToString(elem));
                }
                ++counts[elem.ToIndex()];
            }
        }
        for (const T elem : out_refs.GetKeys()) va.SetValue(out_refs[elem], counts[elem.ToIndex()]);
        return;
    }
    ForEachCoverageDelta(
        va, source, churned, [&](const T elem) { va.SetValue(out_refs[elem], va.GetValue(out_refs[elem]) + 1); },
        [&](const T elem) {
            const std::int64_t count = va.GetValue(out_refs[elem]);
            if constexpr (nacre::kIsDebug) {
                if (count == 0) [[unlikely]] {
                    throw nacre::util::Exception("被覆数が 0 の要素を減らしました。elem = " +
                                                     nacre::util::ToString(elem));
                }
            }
            va.SetValue(out_refs[elem], count - 1);
        });
}

template <ChurnedSelectionSource Source, class F>
void WithSmallestInput(const VarAccessor& va, const Source& source, F&& f) {
    using Ref = std::remove_cvref_t<decltype((*source.begin()).second)>;
    std::optional<Ref> smallest;
    std::size_t smallest_size = 0;
    for (const auto& [key, ref] : source) {
        const std::size_t size = va.GetValue(ref).size();
        if (!smallest.has_value() || size < smallest_size) {
            smallest.emplace(ref);
            smallest_size = size;
        }
    }
    if (smallest.has_value()) {
        const auto& container = va.GetValue(*smallest);
        std::forward<F>(f)(container);
    }
}

template <nacre::util::StrongIdType T, ChurnedSelectionSource Source, class CounterRef>
std::vector<T> RebuildIntersectionMembers(VarAccessor& va, const Source& source, const CounterRef& counter_ref) {
    std::remove_cvref_t<decltype(va.GetValue(counter_ref))> counter;
    for (const auto& [key, ref] : source) {
        for (const T elem : va.GetValue(ref)) counter.Add(elem);
    }
    std::vector<T> members;
    const auto level = static_cast<std::int64_t>(source.size());
    WithSmallestInput(va, source, [&](const auto& smallest) {
        for (const T elem : smallest) {
            if (counter.Count(elem) == level) members.push_back(elem);
        }
    });
    va.RebuildValue(counter_ref, counter);
    return members;
}

template <nacre::util::StrongIdType T, class S, ChurnedSelectionSource Source>
void CollectRelevelTouches(const VarAccessor& va, const Source& source, const CoverageCounter<T>& counter,
                           const std::int64_t level, const Set<T, S>& old_out, NetTouches<T>& net) {
    net.touches.clear();
    for (const T elem : old_out) {
        if (level == 0 || counter.Count(elem) != level) net.Leave(elem);
    }
    if (level == 0) return;
    WithSmallestInput(va, source, [&](const auto& smallest) {
        for (const T elem : smallest) {
            if (counter.Count(elem) == level && !old_out.contains(elem)) net.Enter(elem);
        }
    });
}

template <nacre::util::StrongIdType T>
void CheckIntersectionLevel(const CoverageCounter<T>& counter, const NetTouches<T>& net, const std::int64_t level) {
    if constexpr (nacre::kIsDebug) {
        for (const auto& [elem, direction] : net.touches) {
            if (!(counter.Count(elem) <= level)) [[unlikely]] {
                throw nacre::util::Exception("被覆数が選択中の入力の数を超えました。elem = " +
                                                 nacre::util::ToString(elem));
            }
        }
    }
}

template <nacre::util::StrongIdType T, class S, ChurnedSelectionSource Source, class CounterRef>
void MaintainIntersection(VarAccessor& va, const PropagationMode mode, const VarWriteRef<Set<T, S>>& out_ref,
                          const CounterRef& counter_ref, const Source& source,
                          const WorkRef<CoverageScratch<T>>& scratch_ref) {
    if (mode == PropagationMode::Full) [[unlikely]] {
        va.RebuildValue(out_ref, Set<T, S>(RebuildIntersectionMembers<T>(va, source, counter_ref)));
        return;
    }
    CoverageScratch<T>& scratch = va.MutateValue(scratch_ref);
    NetTouches<T>& net = scratch.net;
    net.touches.clear();
    auto& counter = va.MutateValue(counter_ref);
    const auto level = static_cast<std::int64_t>(source.size());
    const std::int64_t net_entered = ForEachCoverageDelta(
        va, source, scratch.churned,
        [&](const T elem) {
            counter.Add(elem);
            const std::int64_t count = counter.Count(elem);
            if (count == level) {
                net.Enter(elem);
            } else if (count == level + 1) {
                net.Leave(elem);
            }
        },
        [&](const T elem) {
            counter.Remove(elem);
            const std::int64_t count = counter.Count(elem);
            if (count == level) {
                net.Enter(elem);
            } else if (count == level - 1) {
                net.Leave(elem);
            }
        });
    if (net_entered != 0) CollectRelevelTouches(va, source, counter, level, va.GetValue(out_ref), net);
    CheckIntersectionLevel(counter, net, level);
    WriteNetOutputTouches(va, out_ref, net);
}

template <SortOrder kOrder, nacre::util::StrongIdType T, class Value, ChurnedSelectionSource Source,
          class CounterRef, class TStorage = detail::OrderedStorage<T>>
void MaintainSorted(VarAccessor& va, const PropagationMode mode, const VarWriteRef<Sequence<T, TStorage>>& out_ref,
                    const CounterRef& counter_ref, const Source& source,
                    const nacre::util::IdVector<T, Value>& sort_key, const KeySpace<T>& elem_space,
                    const WorkRef<std::vector<T>>& erased_ref, const WorkRef<std::vector<T>>& inserted_ref,
                    const WorkRef<std::vector<std::pair<std::size_t, T>>>& placed_ref,
                    const WorkRef<CoverageScratch<T>>& scratch_ref) {
    const auto less = [&sort_key](const T a, const T b) {
        return SortsBefore<kOrder, Value>(sort_key[a], a, sort_key[b], b);
    };

    if (mode == PropagationMode::Full) [[unlikely]] {
        std::vector<T> members = RebuildUnionMembers<T>(va, source, counter_ref);
        std::sort(members.begin(), members.end(), less);
        va.RebuildValue(out_ref, Sequence<T, TStorage>(elem_space, members));
        return;
    }

    CoverageScratch<T>& scratch = va.MutateValue(scratch_ref);
    CollectUnionTouches(va, source, counter_ref, scratch);
    std::vector<T>& erased = va.MutateValue(erased_ref);
    std::vector<T>& inserted = va.MutateValue(inserted_ref);
    SplitNetTouches(scratch.net, erased, inserted);
    if (erased.empty() && inserted.empty()) return;

    const Sequence<T, TStorage>& out = va.GetValue(out_ref);
    std::vector<std::pair<std::size_t, T>>& placed = va.MutateValue(placed_ref);
    placed.clear();
    for (const T elem : erased) placed.emplace_back(out.GetPosition(elem), elem);
    if (erased.size() > 1) std::sort(placed.begin(), placed.end());
    if (inserted.size() > 1) std::sort(inserted.begin(), inserted.end(), less);
    const std::size_t erase_count = erased.size();
    const std::size_t n = out.size();
    std::size_t erased_before = 0;
    std::size_t old_pos = 0;
    for (std::size_t j = 0; j < inserted.size(); ++j) {
        std::size_t lo = old_pos;
        std::size_t hi = old_pos;
        for (std::size_t step = 1; hi < n && less(out[hi], inserted[j]); step *= 2) {
            lo = hi + 1;
            hi = n - lo > step ? lo + step : n;
        }
        old_pos = OrderedPartitionPoint(out, lo, hi, [&](const T kept) { return less(kept, inserted[j]); });
        while (erased_before < erase_count && placed[erased_before].first < old_pos) ++erased_before;
        placed.emplace_back(old_pos - erased_before + j, inserted[j]);
    }
    const std::span<const std::pair<std::size_t, T>> all(placed);
    va.MutateValue(out_ref).EraseInsert(all.first(erase_count), all.subspan(erase_count));
    CheckCoverageCount(va, va.GetValue(out_ref), counter_ref);
}

template <SortOrder kOrder, nacre::util::StrongIdType T, class Value, class Source,
          class TStorage = detail::OrderedStorage<T>>
void ResortByValue(VarAccessor& va, const PropagationMode mode, const VarWriteRef<Sequence<T, TStorage>>& out_ref,
                   const Source& source, const KeySpace<T>& elem_space,
                   const WorkRef<std::vector<std::pair<std::size_t, T>>>& placed_ref,
                   const WorkRef<std::vector<std::pair<Value, T>>>& keyed_ref) {
    std::vector<std::pair<Value, T>>& keyed = va.MutateValue(keyed_ref);
    keyed.clear();
    for (const auto& [elem, ref] : source) {
        const Value& value = va.GetValue(ref);
        keyed.emplace_back(value, elem);
    }
    std::sort(keyed.begin(), keyed.end(), [](const std::pair<Value, T>& a, const std::pair<Value, T>& b) {
        return SortsBefore<kOrder, Value>(a.first, a.second, b.first, b.second);
    });
    if (mode == PropagationMode::Full) {
        std::vector<T> elems;
        elems.reserve(keyed.size());
        for (const auto& [value, elem] : keyed) elems.push_back(elem);
        va.RebuildValue(out_ref, Sequence<T, TStorage>(elem_space, elems));
        return;
    }
    WriteSequenceTo(
        va, out_ref, keyed.size(), [&keyed](const std::size_t i) { return keyed[i].second; },
        va.MutateValue(placed_ref));
}

template <SortOrder kOrder, nacre::util::StrongIdType T, class Value, class Source,
          class TStorage = detail::OrderedStorage<T>>
void MaintainSortedByValue(VarAccessor& va, const PropagationMode mode,
                           const VarWriteRef<Sequence<T, TStorage>>& out_ref, const Source& source,
                           const KeySpace<T>& elem_space, const WorkRef<std::vector<T>>& touched_ref,
                           const WorkRef<std::vector<std::pair<std::size_t, T>>>& placed_ref,
                           const WorkRef<std::vector<std::pair<Value, T>>>& keyed_ref) {
    if (mode == PropagationMode::Full || SelectionChanges::NeedsFullScanOf(va, source)) [[unlikely]] {
        ResortByValue<kOrder>(va, mode, out_ref, source, elem_space, placed_ref, keyed_ref);
        return;
    }
    const auto keyed_less = [](const std::pair<Value, T>& a, const std::pair<Value, T>& b) {
        return SortsBefore<kOrder, Value>(a.first, a.second, b.first, b.second);
    };
    std::vector<std::pair<Value, T>>& keyed = va.MutateValue(keyed_ref);
    keyed.clear();

    std::vector<T>& touched = va.MutateValue(touched_ref);
    touched.clear();
    const auto push = [&touched](const T elem) { touched.push_back(elem); };
    SelectionChanges::ForEachChurnedOf(source, push, push);
    SelectionChanges::ForEachChangedOf(va, source, push);
    if (touched.empty()) return;
    if (touched.size() > 1) {
        std::sort(touched.begin(), touched.end());
        touched.erase(std::unique(touched.begin(), touched.end()), touched.end());
    }

    const Sequence<T, TStorage>& out = va.GetValue(out_ref);
    std::vector<std::pair<std::size_t, T>>& placed = va.MutateValue(placed_ref);
    placed.clear();
    for (const T elem : touched) {
        if (out.contains(elem)) placed.emplace_back(out.GetPosition(elem), elem);
        if (source.contains(elem)) {
            const Value& value = SelectionChanges::CurOf(va, source, elem);
            keyed.emplace_back(value, elem);
        }
    }
    const std::size_t erase_count = placed.size();
    if (erase_count > 1) std::sort(placed.begin(), placed.end());
    if (keyed.size() > 1) std::sort(keyed.begin(), keyed.end(), keyed_less);

    for (const auto& [value, elem] : keyed) placed.emplace_back(0, elem);
    PlaceInsertions(out, std::span(placed), erase_count, [&](const T kept, const std::size_t j) {
        return SortsBefore<kOrder, Value>(SelectionChanges::CurOf(va, source, kept), kept, keyed[j].first,
                                          keyed[j].second);
    });
    const std::span<const std::pair<std::size_t, T>> all(placed);
    WriteSubsequenceDiff(va, out_ref, all.first(erase_count), all.subspan(erase_count));
}

template <nacre::util::StrongIdType Key>
struct PlacedKeys {
    static constexpr std::uint8_t kSegment = 1;
    static constexpr std::uint8_t kNamed = 2;

    struct Placement {
        std::size_t rank;
        Key key;
        std::uint8_t how;
        std::uint32_t named_begin;
        std::uint32_t named_end;

        bool operator<(const Placement& other) const noexcept { return rank < other.rank; }
    };

    std::vector<Key> keys;
    std::vector<std::uint8_t> marks;
    std::vector<Key> marked;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> named_spans;
    std::vector<Placement> placements;
    std::vector<std::size_t> churned;

    void Mark(const Key key, const std::uint8_t how) {
        if (marks.size() <= key.ToIndex()) marks.resize(key.ToIndex() + 1, 0);
        if (marks[key.ToIndex()] == 0) marked.push_back(key);
        marks[key.ToIndex()] |= how;
    }
    std::uint8_t Take(const Key key) { return std::exchange(marks[key.ToIndex()], std::uint8_t{0}); }
};

template <KeysView View>
std::size_t KeyRank(const View& keys, const typename View::Key key) {
    if constexpr (View::kIsOrdered) {
        return keys.GetPosition(key);
    } else {
        return key.ToIndex();
    }
}

template <class T>
std::size_t KeptPosition(const std::span<const std::pair<std::size_t, T>> erased, const std::size_t i) {
    std::size_t lo = 0;
    std::size_t hi = erased.size();
    while (lo < hi) {
        const std::size_t mid = lo + (hi - lo) / 2;
        if (erased[mid].first - mid <= i) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return i + lo;
}

template <class Out, class T, class OwnerRank>
std::size_t CountKeptBefore(const Out& out, const std::span<const std::pair<std::size_t, T>> erased,
                            const std::size_t rank, const OwnerRank& owner_rank, const std::size_t first) {
    const std::size_t kept = out.size() - erased.size();
    const auto before = [&](const std::size_t i) { return owner_rank(out[KeptPosition(erased, i)]) < rank; };
    std::size_t lo = first;
    std::size_t hi = first;
    for (std::size_t step = 1; hi < kept && before(hi); step *= 2) {
        lo = hi + 1;
        hi = kept - lo > step ? lo + step : kept;
    }
    while (lo < hi) {
        const std::size_t mid = lo + (hi - lo) / 2;
        if (before(mid)) {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    return lo;
}

inline constexpr std::size_t kConcatSweepMaxInputs = 64;

template <nacre::util::StrongIdType T, ChurnedSelectionSource Source, nacre::util::StrongIdType Key,
          class TStorage = detail::OrderedStorage<T>>
void MaintainConcat(VarAccessor& va, const PropagationMode mode, const VarWriteRef<Sequence<T, TStorage>>& out_ref,
                    const Source& source, const KeySpace<T>& elem_space, const WorkRef<std::vector<T>>& touched_ref,
                    const WorkRef<std::vector<T>>& own_ref,
                    const WorkRef<std::vector<std::pair<std::size_t, T>>>& reinsert_ref,
                    const WorkRef<PlacedKeys<Key>>& placed_ref, const VarWriteRef<ConcatOwners<T, Key>>& owners_ref) {
    if (mode == PropagationMode::Full) [[unlikely]] {
        std::vector<T> all;
        ConcatOwners<T, Key> owners;
        for (const auto& [key, ref] : source) {
            const auto& container = va.GetValue(ref);
            all.insert(all.end(), container.begin(), container.end());
            for (const T elem : container) owners.Set(elem, key);
        }
        va.RebuildValue(out_ref, Sequence<T, TStorage>(elem_space, all));
        va.RebuildValue(owners_ref, owners);
        return;
    }

    PlacedKeys<Key>& placed = va.MutateValue(placed_ref);
    placed.keys.clear();
    bool order_only = !source.SelectionChanged();
    if constexpr (OrderedKeySource<Source>) {
        source.keys.CollectOrderTouched(placed.keys);
        if (!placed.keys.empty()) order_only = false;
    }

    if (order_only) {
        source.ForEachWritten([&](auto, const auto& ref) {
            if (KeysViewOf(va.GetValue(ref)).Changed()) order_only = false;
        });
    }
    if (order_only) {
        source.ForEachWritten([&](auto, const auto& ref) {
            const auto& container = va.GetValue(ref);
            const auto view = KeysViewOf(container);
            if constexpr (SequenceContainer<typename decltype(view)::container_type>) {
                if (view.OrderTouched()) view.ReplayOrderOpsInto(va.MutateValue(out_ref));
            }
        });
        return;
    }

    placed.marked.clear();
    placed.named_spans.clear();
    std::vector<T>& named = va.MutateValue(touched_ref);
    std::vector<T>& own = va.MutateValue(own_ref);
    named.clear();
    source.ForEachWritten([&](const auto key, const auto& ref) {
        const auto& container = va.GetValue(ref);
        if constexpr (requires { CollectOrderTouchedElems(container, named); }) {
            const auto named_begin = static_cast<std::ptrdiff_t>(named.size());
            CollectOrderTouchedElems(container, named);
            if (named.begin() + named_begin == named.end()) return;
            placed.Mark(key, PlacedKeys<Key>::kNamed);
            own.clear();
            AppendNetMembershipElems(container, own);
            const auto transient = [&](const T elem) {
                return !ContainsElem(container, elem) && !std::binary_search(own.begin(), own.end(), elem);
            };
            named.erase(std::remove_if(named.begin() + named_begin, named.end(), transient), named.end());
            std::sort(named.begin() + named_begin, named.end());
            named.erase(std::unique(named.begin() + named_begin, named.end()), named.end());
            placed.named_spans.emplace_back(static_cast<std::uint32_t>(named_begin),
                                            static_cast<std::uint32_t>(named.size()));
            if constexpr (nacre::kIsDebug) {
                if (placed.named_spans.size() != placed.marked.size()) [[unlikely]] {
                    throw nacre::util::Exception("連結の入力が 1 回の伝播で 2 度書かれたと報告されました。key = " +
                                                     nacre::util::ToString(key));
                }
            }
        }
    });
    source.ForEachNetChurned(
        placed.churned, [&placed](const auto key, const auto&) { placed.keys.push_back(key); },
        [&](auto, const auto& ref) { AppendStartElems(va.GetValue(ref), named); });

    std::vector<std::pair<std::size_t, T>>& pairs = va.MutateValue(reinsert_ref);
    pairs.clear();
    {
        const Sequence<T, TStorage>& out = va.GetValue(out_ref);
        const auto collect_present = [&](const T elem) {
            if (out.contains(elem)) pairs.emplace_back(out.GetPosition(elem), elem);
        };
        for (const T elem : named) collect_present(elem);
        for (const auto key : placed.keys) {
            if (!source.contains(key)) continue;
            for (const T elem : va.GetValue(source[key])) collect_present(elem);
        }
    }
    if (pairs.size() > 1) {
        std::sort(pairs.begin(), pairs.end());
        pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());
    }
    const std::size_t erase_count = pairs.size();

    for (const auto key : placed.keys) {
        if (source.contains(key)) placed.Mark(key, PlacedKeys<Key>::kSegment);
    }
    placed.placements.clear();
    for (std::size_t i = 0; i < placed.marked.size(); ++i) {
        const Key key = placed.marked[i];
        const std::uint8_t how = placed.Take(key);
        if (!source.contains(key)) continue;
        const auto [named_begin, named_end] =
            i < placed.named_spans.size() ? placed.named_spans[i] : std::pair<std::uint32_t, std::uint32_t>{};
        placed.placements.emplace_back(KeyRank(source.keys, key), key, how, named_begin, named_end);
    }
    if (!std::is_sorted(placed.placements.begin(), placed.placements.end())) {
        std::sort(placed.placements.begin(), placed.placements.end());
    }

    ConcatOwners<T, Key>& owners = va.MutateValue(owners_ref);
    const Sequence<T, TStorage>& out = va.GetValue(out_ref);
    const auto place = [&](const typename PlacedKeys<Key>::Placement& placement, const std::size_t offset) {
        const auto& container = va.GetValue(source[placement.key]);
        if ((placement.how & PlacedKeys<Key>::kSegment) != 0) {
            std::size_t index = 0;
            for (const T elem : container) {
                if constexpr (nacre::kIsDebug) {
                    CheckSingleOwner(va, source, elem);
                }
                pairs.emplace_back(offset + index, elem);
                owners.Set(elem, placement.key);
                ++index;
            }
            return;
        }
        for (std::uint32_t i = placement.named_begin; i < placement.named_end; ++i) {
            const T elem = named[i];
            if (!ContainsElem(container, elem)) continue;
            if constexpr (nacre::kIsDebug) {
                CheckSingleOwner(va, source, elem);
            }
            pairs.emplace_back(offset + container.GetPosition(elem), elem);
            owners.Set(elem, placement.key);
        }
    };
    if (source.size() <= kConcatSweepMaxInputs) {
        auto next = placed.placements.begin();
        std::size_t offset = 0;
        for (const auto& [key, ref] : source) {
            if (next == placed.placements.end()) break;
            if (key == next->key) place(*next++, offset);
            offset += va.GetValue(ref).size();
        }
        if constexpr (nacre::kIsDebug) {
            if (next != placed.placements.end()) [[unlikely]] {
                throw nacre::util::Exception("連結の入力の並びとキーの順位の順が食い違いました。key = " +
                                                 nacre::util::ToString(next->key));
            }
        }
    } else {
        const auto owner_rank = [&](const T elem) { return KeyRank(source.keys, owners.Of(elem)); };
        std::size_t kept_before = 0;
        std::size_t inserted_before = 0;
        std::size_t next_rank = 0;
        bool next_follows_segment = false;
        for (const auto& placement : placed.placements) {
            if (!(next_follows_segment && placement.rank == next_rank)) {
                const std::span<const std::pair<std::size_t, T>> erased(pairs.data(), erase_count);
                kept_before = CountKeptBefore(out, erased, placement.rank, owner_rank, kept_before);
            }
            next_rank = placement.rank + 1;
            next_follows_segment = (placement.how & PlacedKeys<Key>::kSegment) != 0;
            const std::size_t placed_begin = pairs.size();
            place(placement, kept_before + inserted_before);
            inserted_before += pairs.size() - placed_begin;
        }
    }
    for (const T elem : named) {
        if (!out.contains(elem)) continue;
        const Key owner = owners.Of(elem);
        if (!source.contains(owner) || !ContainsElem(va.GetValue(source[owner]), elem)) owners.Drop(elem);
    }
    const auto inserted_begin = pairs.begin() + static_cast<std::ptrdiff_t>(erase_count);
    if (!std::is_sorted(inserted_begin, pairs.end())) std::sort(inserted_begin, pairs.end());

    if (pairs.empty()) return;
    const std::span<const std::pair<std::size_t, T>> all(pairs);
    va.MutateValue(out_ref).EraseInsert(all.first(erase_count), all.subspan(erase_count));
}

template <class Value>
consteval void RequireSortKeyValue() {
    static_assert(std::totally_ordered<nacre::util::UnwrapOptionalT<Value>>,
                  "ソートキーの値型は全順序 (< > <= >= と ==) を持つ必要があります。");
}

template <ChurnedSelectionSource Input>
const Input& CombineSource(const Input& input) {
    return input;
}

template <class Core>
concept StatefulCombineCore = requires {
    typename Core::state_type;
    { Core::kStateSuffix } -> std::convertible_to<std::string_view>;
};

template <class Core, nacre::util::StrongIdType T>
struct WithCoverageCounter : Core {
    using state_type = CoverageCounter<T>;
    static constexpr std::string_view kStateSuffix = "counts";
};

template <class Core, class Input, class OutputRefs, class WorkRefs, std::size_t... I>
void PropagateCombineNode(const Core& core, VarAccessor& va, const PropagationMode mode, const Input& input,
                          OutputRefs& output_refs, const WorkRefs& work_refs, std::index_sequence<0, I...>) {
    const auto& [touched_ref, batch_ref, reinsert_ref, key_ref] = work_refs;
    auto& out_ref = std::get<0>(output_refs);
    const auto& source = CombineSource(input);
    if (mode == PropagationMode::Incremental && SelectionChanges::NeedsFullScanOf(va, source)) [[unlikely]] {
        (ClearCoverage(va, std::get<I>(output_refs)), ...);
        core.Build(va, out_ref, source, touched_ref, batch_ref, reinsert_ref, key_ref, std::get<I>(output_refs)...);
        return;
    }
    core(va, mode, out_ref, source, touched_ref, batch_ref, reinsert_ref, key_ref, std::get<I>(output_refs)...);
}

template <class OutT, nacre::util::StrongIdType T, class Input, class Core>
Var<OutT> RegisterCombineNode(Model& model, const std::string_view label, const detail::InvariantKey& output_key,
                              const InSpec<Input>& in_spec, Core core) {
    const detail::InvariantKey key = OutputTypedKey<OutT>(output_key);
    const bool already_built = detail::DerivedKeyAccess::HasVar<OutT>(model, key);
    Var<OutT> out_var = detail::DerivedKeyAccess::GetOrAddDerivedVar<OutT>(model, key);
    if (already_built) return out_var;

    const auto outs = [&] {
        if constexpr (StatefulCombineCore<Core>) {
            return Out(out_var, detail::DerivedKeyAccess::GetOrAddDerivedVar<typename Core::state_type>(
                                    model, key.Suffixed(Core::kStateSuffix)));
        } else {
            return Out(out_var);
        }
    }();
    const auto works =
        Work(model.AddWork<std::vector<T>>(), model.AddWork<std::vector<T>>(),
             model.AddWork<std::vector<std::pair<std::size_t, T>>>(), model.AddWork<typename Core::key_scratch_type>());
    model.GetOrAddInvariant(
        detail::LibraryLabel(label), in_spec, outs, works,
        [core](VarAccessor& va, PropagationMode mode, const auto& inputs, auto& output_refs, const auto& work_refs) {
            const auto& [input] = inputs;
            PropagateCombineNode(
                core, va, mode, input, output_refs, work_refs,
                std::make_index_sequence<std::tuple_size_v<std::remove_cvref_t<decltype(output_refs)>>>{});
        });
    return out_var;
}

inline NoCoverageCounter CounterOrNone() noexcept { return {}; }
template <class CounterRef>
const CounterRef& CounterOrNone(const CounterRef& counter_ref) noexcept {
    return counter_ref;
}

template <nacre::util::StrongIdType T, class S = SetStorage<T>>
struct UnionCore {
    using key_scratch_type = CoverageScratch<T>;

    template <ChurnedSelectionSource Source, class... CounterRef>
    void operator()(VarAccessor& va, const PropagationMode mode, const VarWriteRef<Set<T, S>>& out_ref,
                    const Source& source, const WorkRef<std::vector<T>>&, const WorkRef<std::vector<T>>&,
                    const WorkRef<std::vector<std::pair<std::size_t, T>>>&,
                    const WorkRef<key_scratch_type>& scratch_ref, const CounterRef&... counter_ref) const {
        MaintainUnion(va, mode, out_ref, CounterOrNone(counter_ref...), source, scratch_ref);
    }
    template <ChurnedSelectionSource Source, class... CounterRef>
    void Build(VarAccessor& va, const VarWriteRef<Set<T, S>>& out_ref, const Source& source,
               const WorkRef<std::vector<T>>& members_ref, const WorkRef<std::vector<T>>&,
               const WorkRef<std::vector<std::pair<std::size_t, T>>>&, const WorkRef<key_scratch_type>&,
               const CounterRef&... counter_ref) const {
        std::vector<T>& members = va.MutateValue(members_ref);
        CoverMembers<T>(va, source, CounterOrNone(counter_ref...), members);
        std::sort(members.begin(), members.end());
        members.erase(std::unique(members.begin(), members.end()), members.end());
        WriteSetTo(va, out_ref, members);
    }
    template <ChurnedSelectionSource Source, class... CounterRef>
    void Clear(VarAccessor& va, const VarWriteRef<Set<T, S>>& out_ref, const Source& source,
               const WorkRef<std::vector<T>>& members_ref, const WorkRef<std::vector<T>>&,
               const WorkRef<std::vector<std::pair<std::size_t, T>>>&, const WorkRef<key_scratch_type>&,
               const CounterRef&... counter_ref) const {
        UncoverStartMembers<T>(va, source, CounterOrNone(counter_ref...), va.MutateValue(members_ref));
        WriteSetTo(va, out_ref, std::vector<T>{});
    }
    template <class... CounterRef>
    void Reset(VarAccessor& va, const VarWriteRef<Set<T, S>>& out_ref, const CounterRef&... counter_ref) const {
        va.RebuildValue(out_ref, Set<T, S>{});
        ResetCoverage(va, CounterOrNone(counter_ref...));
    }
};

template <nacre::util::StrongIdType T, class S = SetStorage<T>>
struct IntersectionCore {
    using key_scratch_type = CoverageScratch<T>;

    template <ChurnedSelectionSource Source, class CounterRef>
    void operator()(VarAccessor& va, const PropagationMode mode, const VarWriteRef<Set<T, S>>& out_ref,
                    const Source& source, const WorkRef<std::vector<T>>&, const WorkRef<std::vector<T>>&,
                    const WorkRef<std::vector<std::pair<std::size_t, T>>>&,
                    const WorkRef<key_scratch_type>& scratch_ref, const CounterRef& counter_ref) const {
        MaintainIntersection(va, mode, out_ref, counter_ref, source, scratch_ref);
    }
    template <ChurnedSelectionSource Source, class CounterRef>
    void Build(VarAccessor& va, const VarWriteRef<Set<T, S>>& out_ref, const Source& source,
               const WorkRef<std::vector<T>>& members_ref, const WorkRef<std::vector<T>>&,
               const WorkRef<std::vector<std::pair<std::size_t, T>>>&, const WorkRef<key_scratch_type>&,
               const CounterRef& counter_ref) const {
        std::vector<T>& members = va.MutateValue(members_ref);
        CoverMembers<T>(va, source, counter_ref, members);
        members.clear();
        const auto& counter = va.GetValue(counter_ref);
        const auto level = static_cast<std::int64_t>(source.size());
        WithSmallestInput(va, source, [&](const auto& smallest) {
            for (const T elem : smallest) {
                if (counter.Count(elem) == level) members.push_back(elem);
            }
        });
        std::sort(members.begin(), members.end());
        WriteSetTo(va, out_ref, members);
    }
    template <ChurnedSelectionSource Source, class CounterRef>
    void Clear(VarAccessor& va, const VarWriteRef<Set<T, S>>& out_ref, const Source& source,
               const WorkRef<std::vector<T>>& members_ref, const WorkRef<std::vector<T>>&,
               const WorkRef<std::vector<std::pair<std::size_t, T>>>&, const WorkRef<key_scratch_type>&,
               const CounterRef& counter_ref) const {
        UncoverStartMembers<T>(va, source, counter_ref, va.MutateValue(members_ref));
        WriteSetTo(va, out_ref, std::vector<T>{});
    }
    template <class CounterRef>
    void Reset(VarAccessor& va, const VarWriteRef<Set<T, S>>& out_ref, const CounterRef& counter_ref) const {
        va.RebuildValue(out_ref, Set<T, S>{});
        ResetCoverage(va, counter_ref);
    }
};

template <nacre::util::StrongIdType T, class Value>
struct SortedRowCore {
    using key_scratch_type = CoverageScratch<T>;
    const nacre::util::IdVector<T, Value>* sort_key;
    KeySpace<T> elem_space;
    SortOrder order;

    template <ChurnedSelectionSource Source, class... CounterRef, class TStorage>
    void operator()(VarAccessor& va, const PropagationMode mode, const VarWriteRef<Sequence<T, TStorage>>& out_ref,
                    const Source& source, const WorkRef<std::vector<T>>& erased_ref,
                    const WorkRef<std::vector<T>>& inserted_ref,
                    const WorkRef<std::vector<std::pair<std::size_t, T>>>& placed_ref,
                    const WorkRef<key_scratch_type>& scratch_ref, const CounterRef&... counter_ref) const {
        if (order == SortOrder::Ascending) {
            MaintainSorted<SortOrder::Ascending>(va, mode, out_ref, CounterOrNone(counter_ref...), source, *sort_key,
                                                 elem_space, erased_ref, inserted_ref, placed_ref, scratch_ref);
        } else {
            MaintainSorted<SortOrder::Descending>(va, mode, out_ref, CounterOrNone(counter_ref...), source, *sort_key,
                                                  elem_space, erased_ref, inserted_ref, placed_ref, scratch_ref);
        }
    }
    template <ChurnedSelectionSource Source, class... CounterRef, class TStorage>
    void Build(VarAccessor& va, const VarWriteRef<Sequence<T, TStorage>>& out_ref, const Source& source,
               const WorkRef<std::vector<T>>& members_ref, const WorkRef<std::vector<T>>&,
               const WorkRef<std::vector<std::pair<std::size_t, T>>>& placed_ref, const WorkRef<key_scratch_type>&,
               const CounterRef&... counter_ref) const {
        std::vector<T>& members = va.MutateValue(members_ref);
        CoverMembers<T>(va, source, CounterOrNone(counter_ref...), members);
        std::sort(members.begin(), members.end());
        members.erase(std::unique(members.begin(), members.end()), members.end());
        if (order == SortOrder::Ascending) {
            std::sort(members.begin(), members.end(), [&](const T a, const T b) {
                return SortsBefore<SortOrder::Ascending, Value>((*sort_key)[a], a, (*sort_key)[b], b);
            });
        } else {
            std::sort(members.begin(), members.end(), [&](const T a, const T b) {
                return SortsBefore<SortOrder::Descending, Value>((*sort_key)[a], a, (*sort_key)[b], b);
            });
        }
        WriteSequenceTo(
            va, out_ref, members.size(), [&](const std::size_t i) { return members[i]; }, va.MutateValue(placed_ref));
    }
    template <ChurnedSelectionSource Source, class... CounterRef, class TStorage>
    void Clear(VarAccessor& va, const VarWriteRef<Sequence<T, TStorage>>& out_ref, const Source& source,
               const WorkRef<std::vector<T>>& members_ref, const WorkRef<std::vector<T>>&,
               const WorkRef<std::vector<std::pair<std::size_t, T>>>& placed_ref, const WorkRef<key_scratch_type>&,
               const CounterRef&... counter_ref) const {
        UncoverStartMembers<T>(va, source, CounterOrNone(counter_ref...), va.MutateValue(members_ref));
        WriteSequenceTo(va, out_ref, 0, [](std::size_t) { return T::FromIndex(0); }, va.MutateValue(placed_ref));
    }
    template <class... CounterRef, class TStorage>
    void Reset(VarAccessor& va, const VarWriteRef<Sequence<T, TStorage>>& out_ref,
               const CounterRef&... counter_ref) const {
        va.RebuildValue(out_ref, Sequence<T, TStorage>(elem_space, {}));
        ResetCoverage(va, CounterOrNone(counter_ref...));
    }
};

template <nacre::util::StrongIdType T, class Value>
struct SortedCore {
    using key_scratch_type = CoverageScratch<T>;
    std::shared_ptr<const nacre::util::IdVector<T, Value>> sort_key;
    KeySpace<T> elem_space;
    SortOrder order;

    template <ChurnedSelectionSource Source, class... CounterRef, class TStorage>
    void operator()(VarAccessor& va, const PropagationMode mode, const VarWriteRef<Sequence<T, TStorage>>& out_ref,
                    const Source& source, const WorkRef<std::vector<T>>& erased_ref,
                    const WorkRef<std::vector<T>>& inserted_ref,
                    const WorkRef<std::vector<std::pair<std::size_t, T>>>& placed_ref,
                    const WorkRef<key_scratch_type>& scratch_ref, const CounterRef&... counter_ref) const {
        Row()(va, mode, out_ref, source, erased_ref, inserted_ref, placed_ref, scratch_ref, counter_ref...);
    }
    template <ChurnedSelectionSource Source, class... Rest, class TStorage>
    void Build(VarAccessor& va, const VarWriteRef<Sequence<T, TStorage>>& out_ref, const Source& source,
               const Rest&... rest) const {
        Row().Build(va, out_ref, source, rest...);
    }
    template <ChurnedSelectionSource Source, class... Rest, class TStorage>
    void Clear(VarAccessor& va, const VarWriteRef<Sequence<T, TStorage>>& out_ref, const Source& source,
               const Rest&... rest) const {
        Row().Clear(va, out_ref, source, rest...);
    }
    template <class... CounterRef, class TStorage>
    void Reset(VarAccessor& va, const VarWriteRef<Sequence<T, TStorage>>& out_ref,
               const CounterRef&... counter_ref) const {
        Row().Reset(va, out_ref, counter_ref...);
    }

   private:
    SortedRowCore<T, Value> Row() const { return {sort_key.get(), elem_space, order}; }
};

template <nacre::util::StrongIdType T, class Value>
struct DynamicSortedCore {
    using key_scratch_type = std::vector<std::pair<Value, T>>;
    KeySpace<T> elem_space;
    SortOrder order;

    template <class Source, class TStorage>
    void operator()(VarAccessor& va, const PropagationMode mode, const VarWriteRef<Sequence<T, TStorage>>& out_ref,
                    const Source& source, const WorkRef<std::vector<T>>& touched_ref, const WorkRef<std::vector<T>>&,
                    const WorkRef<std::vector<std::pair<std::size_t, T>>>& placed_ref,
                    const WorkRef<key_scratch_type>& keyed_ref) const {
        if (order == SortOrder::Ascending) {
            MaintainSortedByValue<SortOrder::Ascending>(va, mode, out_ref, source, elem_space, touched_ref, placed_ref,
                                                        keyed_ref);
        } else {
            MaintainSortedByValue<SortOrder::Descending>(va, mode, out_ref, source, elem_space, touched_ref, placed_ref,
                                                         keyed_ref);
        }
    }
    template <class Source, class TStorage>
    void Build(VarAccessor& va, const VarWriteRef<Sequence<T, TStorage>>& out_ref, const Source& source,
               const WorkRef<std::vector<T>>&, const WorkRef<std::vector<T>>&,
               const WorkRef<std::vector<std::pair<std::size_t, T>>>& placed_ref,
               const WorkRef<key_scratch_type>& keyed_ref) const {
        if (order == SortOrder::Ascending) {
            ResortByValue<SortOrder::Ascending>(va, PropagationMode::Incremental, out_ref, source, elem_space,
                                                placed_ref, keyed_ref);
        } else {
            ResortByValue<SortOrder::Descending>(va, PropagationMode::Incremental, out_ref, source, elem_space,
                                                 placed_ref, keyed_ref);
        }
    }
};

template <nacre::util::StrongIdType T, nacre::util::StrongIdType Key>
struct ConcatCore {
    using key_scratch_type = PlacedKeys<Key>;
    using state_type = ConcatOwners<T, Key>;
    static constexpr std::string_view kStateSuffix = "owners";
    static constexpr bool kReadsOrder = true;
    KeySpace<T> elem_space;

    template <ChurnedSelectionSource Source, class TStorage>
    void operator()(VarAccessor& va, const PropagationMode mode, const VarWriteRef<Sequence<T, TStorage>>& out_ref,
                    const Source& source, const WorkRef<std::vector<T>>& touched_ref,
                    const WorkRef<std::vector<T>>& own_ref,
                    const WorkRef<std::vector<std::pair<std::size_t, T>>>& reinsert_ref,
                    const WorkRef<key_scratch_type>& placed_ref, const VarWriteRef<state_type>& owners_ref) const {
        MaintainConcat(va, mode, out_ref, source, elem_space, touched_ref, own_ref, reinsert_ref, placed_ref,
                       owners_ref);
    }
    template <ChurnedSelectionSource Source, class TStorage>
    void Build(VarAccessor& va, const VarWriteRef<Sequence<T, TStorage>>& out_ref, const Source& source,
               const WorkRef<std::vector<T>>& touched_ref, const WorkRef<std::vector<T>>& own_ref,
               const WorkRef<std::vector<std::pair<std::size_t, T>>>& reinsert_ref, const WorkRef<key_scratch_type>&,
               const VarWriteRef<state_type>& owners_ref) const {
        std::vector<T>& all = va.MutateValue(touched_ref);
        state_type& owners = va.MutateValue(owners_ref);
        for (const T elem : va.GetValue(out_ref)) owners.Drop(elem);
        all.clear();
        for (const auto& [key, ref] : source) {
            const auto& container = va.GetValue(ref);
            all.insert(all.end(), container.begin(), container.end());
            for (const T elem : container) owners.Set(elem, key);
        }
        if constexpr (nacre::kIsDebug) {
            std::vector<T>& sorted = va.MutateValue(own_ref);
            sorted.assign(all.begin(), all.end());
            std::sort(sorted.begin(), sorted.end());
            if (const auto dup = std::adjacent_find(sorted.begin(), sorted.end()); dup != sorted.end()) [[unlikely]] {
                throw nacre::util::Exception("複数の入力に同じ要素が含まれています。elem = " +
                                                 nacre::util::ToString(*dup));
            }
        }
        WriteSequenceTo(
            va, out_ref, all.size(), [&](const std::size_t i) { return all[i]; }, va.MutateValue(reinsert_ref));
    }
    template <ChurnedSelectionSource Source, class TStorage>
    void Clear(VarAccessor& va, const VarWriteRef<Sequence<T, TStorage>>& out_ref, const Source&,
               const WorkRef<std::vector<T>>&, const WorkRef<std::vector<T>>&,
               const WorkRef<std::vector<std::pair<std::size_t, T>>>& reinsert_ref, const WorkRef<key_scratch_type>&,
               const VarWriteRef<state_type>& owners_ref) const {
        state_type& owners = va.MutateValue(owners_ref);
        for (const T elem : va.GetValue(out_ref)) owners.Drop(elem);
        WriteSequenceTo(va, out_ref, 0, [](std::size_t) { return T::FromIndex(0); }, va.MutateValue(reinsert_ref));
    }
    template <class TStorage>
    void Reset(VarAccessor& va, const VarWriteRef<Sequence<T, TStorage>>& out_ref,
               const VarWriteRef<state_type>& owners_ref) const {
        va.RebuildValue(out_ref, Sequence<T, TStorage>(elem_space, {}));
        va.RebuildValue(owners_ref, state_type{});
    }
};

template <class S, nacre::util::StrongIdType T>
using SelectionConcatCoreT = ConcatCore<T, typename S::key_type>;

template <nacre::util::StrongIdType T, class Value>
std::pair<SortedCore<T, Value>, ConstantId> MakeSortedCore(Model& model, const ConstArray<T, Value>& sort_key,
                                                           const SortOrder order) {
    RequireSortKeyValue<Value>();
    const KeySpace<T> elem_space = model.GetKeySpace<T>();
    auto interned = InternedTable(model, sort_key);
    return {SortedCore<T, Value>{std::move(interned.value), elem_space, order}, interned.id};
}

inline std::uint8_t OrderParam(const SortOrder order) noexcept { return static_cast<std::uint8_t>(order); }

template <class X, class T>
concept StaticSortKeyFor = IsConstArrayV<X> && ConstTableOf<RawTableT<X>, T>::kValid &&
                           nacre::util::DeterministicHashable<typename ConstTableOf<RawTableT<X>, T>::elem_type>;

template <class X, class T>
concept SortKeyFor = StaticSortKeyFor<X, T> || DenseTable<X>;

template <nacre::util::StrongIdType T, DenseTable SortKey>
KeySpace<T> CheckDynamicSortKey(Model& model, const SortKey& sort_key) {
    static_assert(std::same_as<IndexKeyOfT<WrappedT<SortKey>>, T>,
                  "ソートキーの表のキー型が要素型と一致しません。表は要素型で引く 1 次元の表を渡してください。");
    const KeySpace<T> elem_space = model.GetKeySpace<T>();
    if (const std::size_t size = ArraySize(WrapOperand(sort_key)); size != elem_space.size()) [[unlikely]] {
        throw nacre::util::Exception("ソートキー表のサイズが要素キー空間のサイズと一致しません。sort_key=" +
                                         std::to_string(size) + " キー空間=" + std::to_string(elem_space.size()));
    }
    return elem_space;
}

template <nacre::util::StrongIdType T, class TStorage = detail::OrderedStorage<T>, DenseTable SortKey, class Keys>
Var<Sequence<T, TStorage>> RegisterDynamicSorted(Model& model, Keys&& keys, const SortKey& sort_key,
                                                 const SortOrder order) {
    const KeySpace<T> elem_space = CheckDynamicSortKey<T>(model, sort_key);
    auto selection = Select(sort_key, std::forward<Keys>(keys));
    using Value = SelectedValueT<decltype(selection)>;
    static_assert(std::totally_ordered<nacre::util::UnwrapOptionalT<Value>>,
                  "ソートキーの値型は全順序 (< > <= >= と ==) を持つ必要があります。");
    const auto in = InternInputs(model, In(std::move(selection)));
    return RegisterCombineNode<Sequence<T, TStorage>, T>(
        model, "sort_dynamic",
        detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("sort_dynamic"), in, OrderParam(order)), in,
        DynamicSortedCore<T, Value>{elem_space, order});
}

template <nacre::util::StrongIdType T, class TStorage = detail::OrderedStorage<T>>
std::vector<T> PermutationElems(Model& model, const Var<Permutation<T, TStorage>>& permutation_var) {
    if (model.GetVarKind(permutation_var) == VarKind::Derived) [[unlikely]] {
        throw nacre::util::Exception(
            "順列の要素は登録時の値で定数にするので、派生変数の順列は受けません。var_name = " +
            model.GetName(permutation_var));
    }
    const std::size_t n = detail::DefinitionValueAccess::Get(model, permutation_var).size();
    std::vector<T> elems;
    elems.reserve(n);
    for (std::size_t i = 0; i < n; ++i) elems.push_back(T::FromIndex(i));
    return elems;
}

template <class KeyP>
inline constexpr bool kPermutationKeys = false;
template <PermutationContainer C>
inline constexpr bool kPermutationKeys<VarKeys<C>> = true;
template <nacre::util::StrongIdType BlockKey, PermutationContainer C>
inline constexpr bool kPermutationKeys<BlockKeys<BlockKey, C>> = true;

template <ContainerArgument X>
auto PermutationAsConstKeys(Model& model, const X& containers) {
    using KeyP = ContainerKeyPolicyT<X>;
    if constexpr (kPermutationKeys<KeyP>) {
        using T = typename KeyP::key_type;
        const auto keys = KeyPolicyOf(containers);
        if constexpr (KeyP::kShape == SelectShape::One) {
            std::vector<T> elems = PermutationElems(model, keys.var);
            return ConstKeys<T>(std::move(elems), Issuer::Internal());
        } else {
            using BlockKey = typename KeyP::block_key_type;
            nacre::util::IdVector<BlockKey, std::vector<T>> blocks;
            blocks.reserve(keys.vars.size());
            for (const auto& var : keys.vars) blocks.push_back(PermutationElems(model, var));
            return ConstBlockKeys<BlockKey, T, false>(std::move(blocks), Issuer::Internal());
        }
    } else {
        return containers;
    }
}

template <class Pattern>
void CheckPattern(const Pattern& pattern, const KeySpace<typename Pattern::value_type>& elem_space) {
    for (const auto elem : pattern) {
        if (!elem_space.contains(elem)) [[unlikely]] {
            throw nacre::util::Exception("定数パターンの要素がキー空間の範囲外です。elem = " +
                                             nacre::util::ToString(elem));
        }
    }
}

template <class S, class T>
void CheckSelectionPatterns(const S& selection, const KeySpace<T>& elem_space) {
    selection.table.ForEachConstValue([&](const auto& pattern) { CheckPattern(pattern, elem_space); });
}

template <nacre::util::StrongIdType T, class Input>
VarArray<T, std::int64_t> RegisterCountContaining(Model& model, const KeySpace<T>& elem_space,
                                                  const detail::InvariantKey& key, const InSpec<Input>& in_spec) {
    if (elem_space.empty()) [[unlikely]] {
        throw nacre::util::Exception("CountContaining の要素キー空間が空です。");
    }
    const bool already_built = detail::OutputArrayBuilt<std::int64_t>(model, key, elem_space.size());
    nacre::util::IdVector<T, Var<std::int64_t>> vars(elem_space.size());
    for (const T elem : vars.GetKeys()) {
        vars[elem] = detail::DerivedKeyAccess::GetOrAddDerivedVar<std::int64_t>(model, key.Indexed(elem.ToIndex()));
    }
    if (!already_built) {
        model.GetOrAddInvariant(
            detail::LibraryLabel("count_containing"), in_spec, Out(vars),
            Work(model.AddWork<std::vector<std::size_t>>()),
            [](VarAccessor& va, PropagationMode mode, const auto& inputs, auto& output_refs, const auto& work_refs) {
                const auto& [input] = inputs;
                auto& [out_refs] = output_refs;
                const auto& [churned_ref] = work_refs;
                MaintainCountContaining<T>(va, mode, out_refs, CombineSource(input), va.MutateValue(churned_ref));
            });
    }
    return IssueOutputArray(model, std::move(vars));
}

template <nacre::util::StrongIdType T>
struct CountContainingArrayCore {
    static constexpr std::size_t kCellOutputs = 1;

    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Count(va, PropagationMode::Full, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Count(va, PropagationMode::Incremental, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Build(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& out_refs = std::get<0>(outs)[k];
        for (const auto& [key, ref] : CombineSource(block)) {
            for (const T elem : va.GetValue(ref)) va.SetValue(out_refs[elem], va.GetValue(out_refs[elem]) + 1);
        }
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Clear(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        const auto& source = CombineSource(block);
        if (SelectionChanges::NeedsFullScanOf(va, source)) [[unlikely]] {
            Reset(va, k, outs, works);
            return;
        }
        auto& out_refs = std::get<0>(outs)[k];
        std::vector<T>& start_elems = va.MutateValue(std::get<1>(works));
        source.keys.ForEachAtStart([&](const auto key) {
            start_elems.clear();
            AppendStartElems(va.GetValue(source.lookup(key)), start_elems);
            for (const T elem : start_elems) va.SetValue(out_refs[elem], va.GetValue(out_refs[elem]) - 1);
        });
    }
    template <class BlockKey, class Outs, class Works>
    void Reset(VarAccessor& va, const BlockKey k, Outs& outs, const Works&) const {
        auto& out_refs = std::get<0>(outs)[k];
        for (const T elem : out_refs.GetKeys()) va.SetValue(out_refs[elem], std::int64_t{0});
    }

   private:
    template <class BlockKey, class Outs, class Works, class Block>
    void Count(VarAccessor& va, const PropagationMode mode, const BlockKey k, Outs& outs, const Works& works,
               const Block& block) const {
        MaintainCountContaining<T>(va, mode, std::get<0>(outs)[k], CombineSource(block),
                                   va.MutateValue(std::get<0>(works)));
    }
};

template <nacre::util::StrongIdType T, nacre::util::StrongIdType BlockKey, class Input>
auto RegisterCountContainingArray(Model& model, const KeySpace<T>& elem_space, const InSpec<Input>& in_spec,
                                  const std::size_t block_count) {
    if (elem_space.empty()) [[unlikely]] {
        throw nacre::util::Exception("CountContaining の要素キー空間が空です。");
    }
    const detail::InvariantKey key =
        detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("count_containing"), in_spec);
    return std::get<0>(RegisterLiftedArray<BlockKey>(
        model, "count_containing", in_spec, block_count, CountContainingArrayCore<T>{},
        std::tuple{LiftedOutputArray<T, std::int64_t>{key, elem_space.size()}}, std::tuple{},
        model.AddWork<std::vector<std::size_t>>(), model.AddWork<std::vector<T>>()));
}

template <class S>
inline constexpr bool kSelectsOrderedElemsV = SequenceContainer<typename S::value_type>;
template <class S>
inline constexpr bool kSelectsSetElemsV = SetContainer<typename S::value_type>;

template <class S>
concept OrderedSelection = Selection<S> && kSelectsOrderedElemsV<S>;

template <class S>
concept SetSelection = Selection<S> && kSelectsSetElemsV<S>;

template <class S>
concept KeySelection = Selection<S> && KeyContainer<typename S::value_type>;

// 制約付きの別名を戻り値型に置くと MSVC
// は他のオーバーロードの解決で制約不成立をハードエラーにするので、別名は制約しない
template <class S>
using SelectedElemT = typename S::value_type::value_type;

template <class S>
concept OrderedSelectionArray = SelectionArray<S> && kSelectsOrderedElemsV<S>;

template <class S>
concept KeySelectionArray = SelectionArray<S> && KeyContainer<typename S::value_type>;

template <class S>
using SelectedArrayElemT = typename S::value_type::value_type;

template <class Core>
struct CombineArrayCore {
    static constexpr std::size_t kCellOutputs = 1;
    static constexpr bool kReadsOrder = requires { requires Core::kReadsOrder; };

    Core core;

    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Run(va, PropagationMode::Full, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Run(va, PropagationMode::Incremental, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Replace(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        std::apply([&](auto&, auto&... counter_refs) { (ClearCoverage(va, counter_refs[k]), ...); }, outs);
        Build(va, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Build(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        const auto& [touched_ref, batch_ref, reinsert_ref, key_ref] = works;
        std::apply(
            [&](auto& out_refs, auto&... counter_refs) {
                core.Build(va, out_refs[k], CombineSource(block), touched_ref, batch_ref, reinsert_ref, key_ref,
                           counter_refs[k]...);
            },
            outs);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Clear(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        const auto& [touched_ref, batch_ref, reinsert_ref, key_ref] = works;
        std::apply(
            [&](auto& out_refs, auto&... counter_refs) {
                core.Clear(va, out_refs[k], CombineSource(block), touched_ref, batch_ref, reinsert_ref, key_ref,
                           counter_refs[k]...);
            },
            outs);
    }
    template <class BlockKey, class Outs, class Works>
    void Reset(VarAccessor& va, const BlockKey k, Outs& outs, const Works&) const {
        std::apply([&](auto& out_refs, auto&... counter_refs) { core.Reset(va, out_refs[k], counter_refs[k]...); },
                   outs);
    }

   private:
    template <class BlockKey, class Outs, class Works, class Block>
    void Run(VarAccessor& va, const PropagationMode mode, const BlockKey k, Outs& outs, const Works& works,
             const Block& block) const {
        const auto& [touched_ref, batch_ref, reinsert_ref, key_ref] = works;
        std::apply(
            [&](auto& out_refs, auto&... counter_refs) {
                core(va, mode, out_refs[k], CombineSource(block), touched_ref, batch_ref, reinsert_ref, key_ref,
                     counter_refs[k]...);
            },
            outs);
    }
};

template <class OutT, nacre::util::StrongIdType T, nacre::util::StrongIdType BlockKey, class Input, class Core>
auto RegisterCombineNodeArray(Model& model, const std::string_view label, const detail::InvariantKey& output_key,
                              const InSpec<Input>& in_spec, const std::size_t block_count, Core core) {
    const detail::InvariantKey key = OutputTypedKey<OutT>(output_key);
    const auto states = [] {
        if constexpr (StatefulCombineCore<Core>) {
            return std::tuple{LiftedState<typename Core::state_type>{Core::kStateSuffix}};
        } else {
            return std::tuple{};
        }
    }();
    return std::get<0>(RegisterLiftedArray<BlockKey>(
        model, label, in_spec, block_count, CombineArrayCore<Core>{std::move(core)},
        std::tuple{LiftedOutput<OutT>{key}}, states, model.AddWork<std::vector<T>>(), model.AddWork<std::vector<T>>(),
        model.AddWork<std::vector<std::pair<std::size_t, T>>>(), model.AddWork<typename Core::key_scratch_type>()));
}

template <nacre::util::StrongIdType T, class Value>
void SortElemsBy(const SortedCore<T, Value>& core, std::vector<T>& elems) {
    const auto& keys = *core.sort_key;
    const bool ascending = core.order == SortOrder::Ascending;
    std::sort(elems.begin(), elems.end(), [&keys, ascending](const T a, const T b) {
        return ascending ? SortsBefore<SortOrder::Ascending, Value>(keys[a], a, keys[b], b)
                         : SortsBefore<SortOrder::Descending, Value>(keys[a], a, keys[b], b);
    });
}

template <nacre::util::StrongIdType T, nacre::util::StrongIdType BlockKey,
          class TStorage = detail::OrderedStorage<T>, class S, class Core>
auto RegisterSortedUnionArray(Model& model, S selection, const std::size_t block_count, Core core,
                              const ConstantId key_id) {
    const auto in = InternInputs(model, In(AsUnordered(std::move(selection))));
    const auto key = detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("sorted_union"), in, key_id,
                                                       OrderParam(core.order));
    return RegisterCombineNodeArray<Sequence<T, TStorage>, T, BlockKey>(model, "sorted_union", key, in, block_count,
                                                                        WithCoverageCounter<Core, T>{std::move(core)});
}

template <nacre::util::StrongIdType T, class V, class TStorage = detail::OrderedStorage<T>>
struct SortedSelectionCore {
    static constexpr std::size_t kCellOutputs = 1;
    using work_types = std::tuple<std::vector<T>, std::vector<std::pair<std::size_t, T>>, std::vector<std::pair<V, T>>>;

    KeySpace<T> elem_space;
    SortOrder order;

    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Maintain(va, PropagationMode::Full, std::get<0>(outs)[k], works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Maintain(va, PropagationMode::Incremental, std::get<0>(outs)[k], works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Replace(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Resort(va, std::get<0>(outs)[k], works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Build(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Resort(va, std::get<0>(outs)[k], works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Clear(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block&) const {
        WriteSequenceTo(
            va, std::get<0>(outs)[k], 0, [](std::size_t) { return T{}; }, va.MutateValue(std::get<1>(works)));
    }
    template <class BlockKey, class Outs, class Works>
    void Reset(VarAccessor& va, const BlockKey k, Outs& outs, const Works&) const {
        va.RebuildValue(std::get<0>(outs)[k], Sequence<T, TStorage>(elem_space, std::vector<T>{}));
    }

   private:
    template <class Ref, class Works, class Block>
    void Maintain(VarAccessor& va, const PropagationMode mode, const Ref& out_ref, const Works& works,
                  const Block& block) const {
        if (order == SortOrder::Ascending) {
            MaintainSortedByValue<SortOrder::Ascending>(va, mode, out_ref, block, elem_space, std::get<0>(works),
                                                        std::get<1>(works), std::get<2>(works));
        } else {
            MaintainSortedByValue<SortOrder::Descending>(va, mode, out_ref, block, elem_space, std::get<0>(works),
                                                         std::get<1>(works), std::get<2>(works));
        }
    }
    template <class Ref, class Works, class Block>
    void Resort(VarAccessor& va, const Ref& out_ref, const Works& works, const Block& block) const {
        if (order == SortOrder::Ascending) {
            ResortByValue<SortOrder::Ascending>(va, PropagationMode::Incremental, out_ref, block, elem_space,
                                                std::get<1>(works), std::get<2>(works));
        } else {
            ResortByValue<SortOrder::Descending>(va, PropagationMode::Incremental, out_ref, block, elem_space,
                                                 std::get<1>(works), std::get<2>(works));
        }
    }
};

template <nacre::util::StrongIdType T, class V, class TStorage = detail::OrderedStorage<T>>
struct ConstKeySortedSelectionCore : SortedSelectionCore<T, V, TStorage> {
    SortedCore<T, V> sorted;

    template <class View>
    Sequence<T, TStorage> Value(const View& view) const {
        std::vector<T> elems(view.begin(), view.end());
        SortElemsBy(sorted, elems);
        return Sequence<T, TStorage>(sorted.elem_space, elems);
    }
};

template <class X, class T>
concept SortKeyLookupFor = IsArrayLookupV<X> && (std::remove_cvref_t<X>::kRemaining == 1) &&
                           std::same_as<typename std::remove_cvref_t<X>::key_type, T>;

template <class X, class T>
concept ScalarSortKeyLookupFor = SortKeyLookupFor<X, T> && !kLookupIndexedV<std::remove_cvref_t<X>>;

template <class X, class T>
concept UnindexedSortKeyFor = AuxTableArg<X, ConstTableOf, T>::kUnindexed;

template <class X, class SortKeys>
concept ReorderArgs =
    ContainerArgument<X> && (SortKeyFor<SortKeys, typename ContainerKeyPolicyT<X>::key_type> ||
                             SortKeyLookupFor<SortKeys, typename ContainerKeyPolicyT<X>::key_type> ||
                             UnindexedSortKeyFor<SortKeys, typename ContainerKeyPolicyT<X>::key_type>);

template <class SortKeys, class T>
constexpr void RequireIndexedSortKey() {
    static_assert(!UnindexedSortKeyFor<SortKeys, T>,
                  "要素ごとのソートキーは添字で引いて渡してください (Sort(model, seqs[t], keys[t]) など。"
                  "t = model.Each<Key>())。種類で選ぶなら keys[kind[t]]、キー変数で選ぶなら keys[k] と書けます。");
}

template <template <class> class OutSeq, ContainerArgument X0, class SortKeys>
auto LiftSorted(Model& model, const X0& containers_in, const SortKeys& sort_keys, const SortOrder order) {
    static_assert(
        !IsVarArrayV<X0> && !IsConstArrayV<X0>,
        "容器の配列は添字で引いて渡してください (Sort(model, seqs[t], sort_key) など。t = model.Each<Key>())。");
    const auto containers = PermutationAsConstKeys(model, containers_in);
    using X = std::remove_cvref_t<decltype(containers)>;
    using T = typename ContainerKeyPolicyT<X>::key_type;
    using R = OutSeq<T>;
    using RStorage = typename OrderedStorageOf<R>::type;
    RequireIndexedSortKey<SortKeys, T>();
    if constexpr (UnindexedSortKeyFor<SortKeys, T>) {
        return Var<R>{};
    } else if constexpr (SortKeyLookupFor<SortKeys, T>) {
        const auto lift_selection = [&] {
            auto selection = Select(sort_keys, containers);
            using V = SelectedValueT<decltype(selection)>;
            RequireSortKeyValue<V>();
            const KeySpace<T> elem_space = model.GetKeySpace<T>();
            return LiftContainerSelection<R>(model, "sort_selection", containers, std::move(selection),
                                             SortedSelectionCore<T, V, RStorage>{elem_space, order}, std::tuple{},
                                             OrderParam(order));
        };
        if constexpr (IsConstArrayV<decltype(sort_keys.array)>) {
            const auto part = DecomposeAuxTable(model, sort_keys);
            using Folded = decltype(LiftSorted<OutSeq>(
                model, containers, LeadingRowArray<std::tuple_size_v<decltype(sort_keys.keys)>>(sort_keys.array),
                order));
            if constexpr (kAuxFoldable<X0, kLookupIndexedV<SortKeys>> &&
                          std::is_same_v<Folded, decltype(lift_selection())>) {
                if (!part.rows.empty() && AuxPartUniform(part)) {
                    return LiftSorted<OutSeq>(
                        model, containers,
                        LeadingRowArray<std::tuple_size_v<decltype(sort_keys.keys)>>(sort_keys.array), order);
                }
            }
            return lift_selection();
        } else {
            return lift_selection();
        }
    } else if constexpr (DenseTable<SortKeys>) {
        const KeySpace<T> elem_space = CheckDynamicSortKey<T>(model, sort_keys);
        auto selection = Select(sort_keys, containers);
        using V = SelectedValueT<decltype(selection)>;
        RequireSortKeyValue<V>();
        return LiftContainerSelection<R>(model, "sort_selection", containers, std::move(selection),
                                         SortedSelectionCore<T, V, RStorage>{elem_space, order}, std::tuple{},
                                         OrderParam(order));
    } else {
        const auto made = MakeSortedCore(model, sort_keys, order);
        const auto& core = made.first;
        using V = typename std::remove_cvref_t<decltype(*core.sort_key)>::value_type;
        return LiftContainerSelection<R>(model, "sort_selection", containers, Select(sort_keys, containers),
                                         ConstKeySortedSelectionCore<T, V, RStorage>{{core.elem_space, order}, core},
                                         std::tuple{}, OrderParam(order));
    }
}
template <nacre::util::StrongIdType T, class S = SetStorage<T>>
struct MembersCore {
    static constexpr std::size_t kCellOutputs = 1;
    using work_types = std::tuple<std::vector<T>, std::vector<T>>;

    template <class View>
    Set<T, S> Value(const View& view) const {
        return Set<T, S>(std::vector<T>(view.begin(), view.end()));
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        va.RebuildValue(std::get<0>(outs)[k], Value(block.keys));
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        std::vector<T>& inserted = va.MutateValue(std::get<0>(works));
        std::vector<T>& erased = va.MutateValue(std::get<1>(works));
        CollectNetMembershipChangesOf(block.keys, inserted, erased);
        if (inserted.empty() && erased.empty()) return;
        Set<T, S>& out = va.MutateValue(std::get<0>(outs)[k]);
        if (!erased.empty()) out.EraseRange(erased);
        if (!inserted.empty()) out.InsertRange(inserted);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Replace(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        std::vector<T>& target = va.MutateValue(std::get<0>(works));
        target.assign(block.keys.begin(), block.keys.end());
        std::sort(target.begin(), target.end());
        WriteSetTo(va, std::get<0>(outs)[k], target);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Build(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        if (block.keys.empty()) return;
        std::vector<T>& elems = va.MutateValue(std::get<0>(works));
        elems.assign(block.keys.begin(), block.keys.end());
        va.MutateValue(std::get<0>(outs)[k]).InsertRange(elems);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Clear(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block&) const {
        const Set<T, S>& out = va.GetValue(std::get<0>(outs)[k]);
        if (out.empty()) return;
        std::vector<T>& elems = va.MutateValue(std::get<0>(works));
        elems.assign(out.begin(), out.end());
        va.MutateValue(std::get<0>(outs)[k]).EraseRange(elems);
    }
    template <class BlockKey, class Outs, class Works>
    void Reset(VarAccessor& va, const BlockKey k, Outs& outs, const Works&) const {
        va.RebuildValue(std::get<0>(outs)[k], Set<T, S>{});
    }
};

}  // namespace detail

/**
 * @brief 順序容器 (Sequence / PartitionSequence / Permutation) をソートキーで並べ替えた Sequence を維持する不変量
 *        ノードを登録する。出力は入力の要素を (sort_key[e], e) で並べたもの。
 *
 * 同一入力・同一内容・同じ向きで複数回呼んでもノード登録をスキップし既存の変数を返す。
 * @tparam X 主入力の型 (順序容器の容器の役割)。
 * @tparam SortKeys ソートキーの型: 定数配列 `ConstArray<T, Value>` (Value は < 比較可能かつ DeterministicHashable)、
 *   変数表 `VarArray<T, V>`、T で引く添字付きの式、または入れ子の定数配列・変数配列を前の軸から引いて要素の軸を残した
 *   形 (`keys[t]` / `keys[kind[t]]` / `keys[k]` など)。値は < 比較可能な型かその optional。
 * @param model 不変量ノードを登録するモデル。
 * @param sequences 並べ替える順序容器。
 * @param sort_keys 要素ごとのソートキー。サイズは T のキー空間と一致すること。
 * @param order 整列の向き (既定は昇順)。
 * @return 単一の主入力なら整列 Sequence の変数 (定数の容器に静的なソートキーなら `Const<Sequence<T>>`)、容器の配列
 *   なら `VarArray<位置, Sequence<T>>` (束縛が動く配列 (`xs[a[t]]` など) はセルの出力への参照 `CellRefArray`)。
 * @pre T のキー空間が model に宣言済みであること。順列の変数は値が登録時に定まっていること (決定変数)。
 * @post 出力は入力と同じ要素集合を持ち、隣接する任意の要素 (a, b) で a が b より前 (`SortOrder` の規則)。キーが「無」の
 *   容器は空の列。
 * @throws nacre::util::Exception T のキー空間が未宣言の場合、動的なソートキーのサイズがキー空間と一致しない場合、
 *   ソートキーを引く添字の位置の数が容器の配列の大きさと一致しない場合 (いずれも登録時)。順列が派生変数の場合
 *   (登録時)。Debug ビルドでは動的なソートキーの値に非有限値が現れた場合 (評価時)。
 * @complexity 静的なソートキーの変数の Sequence: 初回 O(N log N)、差分更新 O(t log t + |出力|) (t は Insert / Erase
 *   された要素数)。順序操作のみの伝播は O(|ops|) の走査だけで出力を変えない。動的なソートキーと選択で受ける形: 初回
 *   O(N log N)、差分更新 O(t log t + t log N + 書き込み) (t は出入りした要素と値が書かれた要素の数)、スカラーの葉が
 *   変化した伝播と参照先が替わった伝播は O(N log N)。容器の配列は位置ごとに、出力を写す O(書き込み) が加わる。
 *   想定規模は列の長さ N = 1〜10⁵ (典型 10³)、t = 1〜N (典型は数件、伝播の下流では多数)。
 */
template <template <class> class OutSeq = detail::DefaultSequence, detail::ContainerArgument X, class SortKeys>
    requires detail::ContainerKeyPolicyT<X>::kIsOrdered && detail::ReorderArgs<X, SortKeys>
auto Sort(Model& model, const X& sequences, SortKeys sort_keys, const SortOrder order = SortOrder::Ascending) {
    return detail::LiftSorted<OutSeq>(model, sequences, sort_keys, order);
}

/**
 * @brief 集合 (Set / PartitionSet) をソートキーで並べた Sequence へ変換する不変量ノードを登録する。出力は集合の
 *        要素を (sort_key[e], e) で並べたもの。
 *
 * 同一入力・同一内容・同じ向きで複数回呼んでもノード登録をスキップし既存の変数を返す。
 * @tparam X 主入力の型 (集合の容器の役割)。
 * @tparam SortKeys ソートキーの型 (`Sort` と同じ)。
 * @param model 不変量ノードを登録するモデル。
 * @param sets 変換する集合。
 * @param sort_keys 要素ごとのソートキー。サイズは要素のキー空間と一致すること。
 * @param order 整列の向き (既定は昇順)。
 * @return `Sort` と同じ形 (単一なら `Var` / `Const`、容器の配列なら `VarArray<位置, Sequence<T>>`。束縛が動く配列
 * (`xs[a[t]]` など) はセルの出力への参照 `CellRefArray`)。
 * @pre 要素のキー空間が model に宣言済みであること。
 * @post 出力は入力と同じ要素集合を持ち、隣接する任意の要素 (a, b) で a が b より前 (`SortOrder` の規則)。キーが「無」の
 *   容器は空の列。
 * @throws nacre::util::Exception `Sort` に準ずる。
 * @complexity `Sort` に同じ。
 */
template <template <class> class OutSeq = detail::DefaultSequence, detail::ContainerArgument X, class SortKeys>
    requires(!detail::ContainerKeyPolicyT<X>::kIsOrdered) && detail::ReorderArgs<X, SortKeys>
auto ToSequence(Model& model, const X& sets, SortKeys sort_keys, const SortOrder order = SortOrder::Ascending) {
    return detail::LiftSorted<OutSeq>(model, sets, sort_keys, order);
}

/**
 * @brief 順序容器 (Sequence / PartitionSequence / Permutation) の要素集合を Set へ変換する不変量ノードを登録する。
 *        主入力は容器の全形を受ける。
 *
 * 同一入力に対して複数回呼んでもノード登録をスキップし既存の変数を返す。
 * @tparam OutSet 出力の集合の型 (`Set` か、記憶域をビット集合にした `BitmapSet`)。既定は `Set`。出力の型ごとに
 *   別のノードになる。
 * @tparam X 主入力の型 (順序容器の容器の役割)。
 * @param model 不変量ノードを登録するモデル。
 * @param sequences 変換する順序容器。
 * @return 単一の主入力なら要素集合の変数 (定数の容器と変数の順列なら `Const<Set<T>>`)、容器の配列なら
 *   `VarArray<位置, Set<T>>`
 *   (束縛が動く配列 (`xs[a[t]]` など) はセルの出力への参照 `CellRefArray`)。
 * @pre 順列の変数は値が登録時に定まっていること (決定変数)。
 * @post 出力の要素集合は入力の要素集合と一致する。キーが「無」の容器は空集合。
 * @throws nacre::util::Exception 順列が派生変数の場合 (登録時)。
 * @complexity 初回 O(N log N)、差分更新 O(t log t + |出力|) (t は Insert / Erase された要素数)。参照先が替わった伝播は
 *   O(N log N)。容器の配列は位置ごとに、出力を写す O(書き込み) が加わる。
 *   想定規模は列の長さ N = 1〜10⁵ (典型 10³)、t = 1〜N (典型は数件、伝播の下流では多数)。
 */
template <template <class> class OutSet = detail::DefaultSet, detail::ContainerArgument X>
    requires detail::ContainerKeyPolicyT<X>::kIsOrdered
auto ToSet(Model& model, const X& sequences) {
    using T = typename detail::ContainerKeyPolicyT<X>::key_type;
    using R = OutSet<T>;
    return detail::LiftContainer<R>(model, "to_set_selection", detail::PermutationAsConstKeys(model, sequences),
                                    detail::MembersCore<T, typename detail::SetStorageOf<R>::type>{}, std::tuple{});
}

/**
 * @brief キー集合で選んだ要素列をキーの順に連結した Sequence を維持する不変量ノードを登録する。
 *
 * result = ++_{k ∈ keys (キーの順)} table[k]。キーの順は、キーが順序を持つ容器の変数
 * (Sequence / Permutation) や定数のキーの列 `Const<Sequence<Key>>` ならその並び、それ以外は昇順。
 * 同一入力・同一内容で複数回呼んでもノード登録をスキップし既存の変数を返す。
 * @tparam S 順序を持つ要素列の選択記述子型 (表の値が `Sequence<T>`。変数表でも定数表でもよい)。
 * @param model 不変量ノードを登録するモデル。
 * @param selection 選択記述子。各キーは表の範囲内であること。
 * @return 連結 Sequence の変数。
 * @pre T のキー空間が model に宣言済みであること。
 * @pre 同じ要素が選択中の複数の入力に同時に含まれないこと (Debug ビルドの評価時に検査)。
 * @post 出力は選択中の入力をキーの順に連結したものに一致する。
 * @throws nacre::util::Exception 登録時に T のキー空間が未宣言、または定数表のパターンにキー空間外の
 *   要素がある場合。Debug ビルドでは評価時にキーが表の範囲外なら送出する。
 * @complexity 初回 O(N)。差分更新は入力の順序操作のみなら O(|トリガ列|) と各操作の入力側のコストの 2 倍、
 *   それ以外は O(Σ|ops| + |トリガ列| + t log t + |出力| + m log² N) (t は触れた要素数。出入りしたキーと位置が
 *   動き得たキーの要素列は全要素を数える。m は要素を置き直す入力の数。Reverse と Insert / Erase を同一伝播で
 *   混ぜると、t は影響区間幅になる)。選択中の入力が 64 個を越えるとき、置き直す入力の位置は入力の並びを歩かずに
 *   出力の上の二分探索で求めるので、入力の並びのどこにあっても費用は変わらない。64 個以下のときは位置を入力の並びの
 *   先頭から数え、m log² N の項は |keys| に代わる。変数表の購読更新は初回 O(|keys|)、差分更新 O(|ops|)。全キーへ
 *   及ぶ入力 (添字付きの式の表のスカラーの葉) が変わった伝播と、キーの容器が差し替わった伝播は、
 *   O(Σ|入力| + |旧出力|) で作り直す。
 *   想定規模は出力の長さ N = 10〜10⁵ (典型 10³)、|keys| = 1〜N (典型 N)、t = 1〜N (典型は数件、伝播の下流では多数)、
 *   m = 1〜|keys| (典型は数件、伝播の下流では多数)。
 * @note 出力に今ある要素ごとに持ち主の入力を引く表を状態として持つ。大きさは出力に現れた要素の添字の最大値に比例する
 *   (要素 1 つあたり 4 バイト)。
 */
template <template <class> class OutSeq = detail::DefaultSequence, detail::OrderedSelection S>
Var<OutSeq<detail::SelectedElemT<S>>> Concat(Model& model, S selection) {
    using T = detail::SelectedElemT<S>;
    const KeySpace<T> elem_space = model.GetKeySpace<T>();
    detail::CheckSelectionPatterns(selection, elem_space);
    const auto in = detail::InternInputs(model, In(std::move(selection)));
    return detail::RegisterCombineNode<OutSeq<T>, T>(
        model, "concat", detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("concat"), in), in,
        detail::SelectionConcatCoreT<S, T>{elem_space});
}

/**
 * @brief キー集合で選んだ集合群の和集合を維持する不変量ノードを登録する。
 *
 * result = ∪_{k ∈ keys} table[k]。選択中の入力どうしは重なってよい。
 * 同一入力・同一内容で複数回呼んでもノード登録をスキップし既存の変数を返す。
 * @tparam OutSet 出力の集合の型 (`Set` か、記憶域をビット集合にした `BitmapSet`)。既定は `Set`。出力の型ごとに
 *   別のノードになる。
 * @tparam S キーの容器の選択記述子型 (表の値が `KeyContainer`。変数表でも定数表でもよい)。
 * @param model 不変量ノードを登録するモデル。
 * @param selection 選択記述子。各キーは表の範囲内であること。
 * @return 和集合 Set の変数。
 * @post 出力の要素集合は選択中の入力の要素集合の和に一致する。
 * @throws nacre::util::Exception Debug ビルドでは評価時にキーが表の範囲外なら送出する。
 * @complexity 初回 O(N log N)、差分更新 O(Σ|ops| + Σ|出入りした集合| + b log b) と、書き込みがあれば O(|出力| + b)
 *   (b は被覆数が 0 と 1 の間を行き来した要素数)。変数表の購読更新は初回 O(|keys|)、差分更新 O(|ops|)。全キーへ
 *   及ぶ入力 (添字付きの式の表のスカラーの葉) が変わった伝播と、キーの容器が差し替わった伝播は、
 *   O(Σ|旧入力| + Σ|入力| log Σ|入力| + |旧出力|) で作り直す (Σ|旧入力| は試行開始時に選択中だった入力の要素数の和)。
 *   想定規模は要素数 N = 10〜10⁵ (典型 10³)、|keys| = 1〜10⁵ (典型 10³)、
 *   Σ|ops|・Σ|出入りした集合|・b は 1〜N (典型は数件、伝播の下流では多数)。
 */
template <template <class> class OutSet = detail::DefaultSet, detail::KeySelection S>
Var<OutSet<detail::SelectedElemT<S>>> Union(Model& model, S selection) {
    using T = detail::SelectedElemT<S>;
    using R = OutSet<T>;
    const auto in = detail::InternInputs(model, In(detail::AsUnordered(std::move(selection))));
    return detail::RegisterCombineNode<R, T>(
        model, "union", detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("union"), in), in,
        detail::WithCoverageCounter<detail::UnionCore<T, typename detail::SetStorageOf<R>::type>, T>{});
}

/**
 * @brief キー集合で選んだ容器群について、要素ごとの被覆数 (要素を含む選択中の容器の数) の配列を 1 ノードで維持する
 *        不変量ノードを登録する。
 *
 * result[e] = |{k ∈ keys : e ∈ table[k]}| を要素のキー空間の全 e について保持する。選択中の入力どうしは重なってよく、
 * 同じ容器を複数のキーで選べばキーごとに数える。同一入力・同一内容で複数回呼んでもノード登録をスキップし既存の
 * 変数の配列を返す。
 * @tparam S キーの容器の選択記述子型 (表の値が `KeyContainer`。変数表でも定数表でもよい)。
 * @param model 不変量ノードを登録するモデル。
 * @param selection 選択記述子。各キーは表の範囲内であること。
 * @return 被覆数の変数配列 (`VarArray<T, std::int64_t>`)。要素数は T のキー空間のサイズ。
 * @pre 要素のキー空間 T が model に宣言済みであること。
 * @post 伝播ごとに全 e で result[e] が e を含む選択中の入力の数に一致する。
 * @throws nacre::util::Exception 登録時に T のキー空間が未宣言か空、または定数表のパターンにキー空間外の
 *   要素がある場合。全構築と、全キーへ及ぶ入力 (添字付きの式の表のスカラーの葉) が変わった差分伝播で、
 *   入力の要素がキー空間の範囲外の場合。Debug ビルドでは評価時にキーが表の範囲外なら送出する。
 * @complexity 初回 O(N + Σ|入力|) (N は T のキー空間のサイズ)、差分更新 O(Σ|ops| + Σ|出入りした入力|)。変数表の
 *   購読更新は初回 O(|keys|)、差分更新 O(|ops|)。全キーへ及ぶ入力 (添字付きの式の表のスカラーの葉) が変わった
 *   伝播と、キーの容器が差し替わった伝播は、O(N + Σ|入力|) で数え直す。
 *   想定規模は N = 10〜10⁵ (典型 10³)、|keys| = 1〜10⁵ (典型 10³)、
 *   Σ|ops| と Σ|出入りした入力| は 1〜N (典型は数件、伝播の下流では多数)。
 */
template <detail::KeySelection S>
VarArray<detail::SelectedElemT<S>, std::int64_t> CountContaining(Model& model, S selection) {
    using T = detail::SelectedElemT<S>;
    const KeySpace<T> elem_space = model.GetKeySpace<T>();
    detail::CheckSelectionPatterns(selection, elem_space);
    const auto in = detail::InternInputs(model, In(detail::AsUnordered(std::move(selection))));
    return detail::RegisterCountContaining<T>(
        model, elem_space, detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("count_containing"), in), in);
}

/**
 * @brief キー集合で選んだ容器群の共通部分を維持する不変量ノードを登録する。
 *
 * result = ∩_{k ∈ keys} table[k]。選択中の入力の数 K (キーの数。同じ容器を複数のキーで選べばキーごとに数える) が
 * 1 以上なら被覆数が K に等しい要素の集合で、選択が空 (K = 0) なら空集合とする。選択中の入力どうしは重なってよい。
 * 同一入力・同一内容で複数回呼んでもノード登録をスキップし既存の変数を返す。
 * @tparam OutSet 出力の集合の型 (`Set` か、記憶域をビット集合にした `BitmapSet`)。既定は `Set`。出力の型ごとに
 *   別のノードになる。
 * @tparam S キーの容器の選択記述子型 (表の値が `KeyContainer`。変数表でも定数表でもよい)。
 * @param model 不変量ノードを登録するモデル。
 * @param selection 選択記述子。各キーは表の範囲内であること。
 * @return 共通部分 Set の変数。
 * @post 選択が空でなければ、出力の要素集合は選択中の入力の要素集合の共通部分に一致する。選択が空なら空。
 * @throws nacre::util::Exception Debug ビルドでは評価時にキーが表の範囲外なら送出する。
 * @complexity 初回 O(N log N)、差分更新 O(Σ|ops| + Σ|出入りした集合| + b log b) と、K が変わった伝播では
 *   O(|旧出力| + K + min|入力| log |旧出力|) を加え、書き込みがあれば O(|出力| + b) (b は出入りした要素数)。
 *   変数表の購読更新は初回 O(|keys|)、差分更新 O(|ops|)。全キーへ及ぶ入力 (添字付きの式の表のスカラーの葉) が
 *   変わった伝播と、キーの容器が差し替わった伝播は、O(Σ|旧入力| + Σ|入力| log Σ|入力| + |旧出力|) で作り直す
 *   (Σ|旧入力| は試行開始時に選択中だった入力の要素数の和)。
 *   想定規模は要素数 N = 10〜10⁵ (典型 10³)、K = |keys| = 1〜10⁵ (典型 10³)、
 *   Σ|ops|・Σ|出入りした集合|・b は 1〜N (典型は数件、伝播の下流では多数)。
 */
template <template <class> class OutSet = detail::DefaultSet, detail::KeySelection S>
Var<OutSet<detail::SelectedElemT<S>>> Intersection(Model& model, S selection) {
    using T = detail::SelectedElemT<S>;
    using R = OutSet<T>;
    const auto in = detail::InternInputs(model, In(detail::AsUnordered(std::move(selection))));
    return detail::RegisterCombineNode<R, T>(
        model, "intersection", detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("intersection"), in), in,
        detail::WithCoverageCounter<detail::IntersectionCore<T, typename detail::SetStorageOf<R>::type>, T>{});
}

/**
 * @brief キー集合で選んだ入力群の要素の和集合をソートキーで整列した Sequence を維持する不変量ノードを登録する。
 *
 * result = 選択中の入力の全要素を (sort_key[e], e) で並べたもの。ソートキーの形・向き・同じ値・nullopt の規則は
 * `Sort` と同じ。同一入力・同一内容・同じ向きで複数回呼んでもノード登録をスキップし既存の変数を返す。
 * @tparam S キーの容器の選択記述子型 (表の値が `KeyContainer`。変数表でも定数表でもよい)。
 * @tparam SortKey ソートキーの型 (`Sort` と同じ。入れ子の配列を引いた形は、出力が 1 つの列なので単一のキーで引いた
 *   `keys[k]` だけを受ける)。
 * @param model 不変量ノードを登録するモデル。
 * @param selection 選択記述子。各キーは表の範囲内であること。
 * @param sort_key 要素ごとのソートキー。サイズは T のキー空間と一致すること。
 * @param order 整列の向き (既定は昇順)。
 * @return 整列 Sequence の変数。
 * @pre T のキー空間が model に宣言済みであること。
 * @post 出力は選択中の入力の要素集合の和を持ち、隣接する任意の要素 (a, b) で a が b より前 (`SortOrder` の規則)。
 * @throws nacre::util::Exception 登録時に T のキー空間が未宣言、動的なソートキーのサイズがキー空間と一致しない、
 *   または定数表のパターンにキー空間外の要素がある場合。Debug ビルドでは評価時にキーが表の
 *   範囲外なら送出する。
 * @complexity 静的なソートキー: 初回 O(N log N)、差分更新 O(Σ|ops| + Σ|出入りした入力| + b log b + |出力|) (b は
 *   被覆数が 0 と 1 の間を行き来した要素数)。変数表の購読更新は初回 O(|keys|)、差分更新 O(|ops|)。全キーへ及ぶ
 *   入力 (添字付きの式の表のスカラーの葉) が変わった伝播と、キーの容器が差し替わった伝播は、
 *   O(Σ|旧入力| + Σ|入力| log Σ|入力| + |旧出力|) で作り直す (Σ|旧入力| は試行開始時に選択中だった入力の要素数の和)。
 *   動的なソートキー: 和集合の段と `Sort` の動的なソートキーの計算量の和。
 *   想定規模は要素数 N = 10〜10⁵ (典型 10³)、|keys| = 1〜10⁵ (典型 10³)、
 *   Σ|ops|・Σ|出入りした入力|・b は 1〜N (典型は数件、伝播の下流では多数)。
 */
template <template <class> class OutSeq = detail::DefaultSequence, detail::KeySelection S, class SortKey>
    requires(detail::SortKeyFor<SortKey, detail::SelectedElemT<S>> ||
             detail::ScalarSortKeyLookupFor<SortKey, detail::SelectedElemT<S>>)
Var<OutSeq<detail::SelectedElemT<S>>> SortedUnion(Model& model, S selection, SortKey sort_key,
                                                  const SortOrder order = SortOrder::Ascending) {
    using T = detail::SelectedElemT<S>;
    const KeySpace<T> elem_space = model.GetKeySpace<T>();
    detail::CheckSelectionPatterns(selection, elem_space);
    const auto in = detail::InternInputs(model, In(detail::AsUnordered(std::move(selection))));
    if constexpr (detail::ScalarSortKeyLookupFor<SortKey, T>) {
        const auto union_var = detail::RegisterCombineNode<Set<T>, T>(
            model, "union", detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("union"), in), in,
            detail::WithCoverageCounter<detail::UnionCore<T>, T>{});
        return detail::LiftSorted<OutSeq>(model, union_var, sort_key, order);
    } else if constexpr (detail::DenseTable<SortKey>) {
        const auto union_var = detail::RegisterCombineNode<Set<T>, T>(
            model, "union", detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("union"), in), in,
            detail::WithCoverageCounter<detail::UnionCore<T>, T>{});
        return detail::RegisterDynamicSorted<T, typename detail::OrderedStorageOf<OutSeq<T>>::type>(model, union_var,
                                                                                                    sort_key, order);
    } else {
        auto [core, key_id] = detail::MakeSortedCore(model, sort_key, order);
        return detail::RegisterCombineNode<OutSeq<T>, T>(
            model, "sorted_union",
            detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("sorted_union"), in, key_id,
                                              detail::OrderParam(order)),
            in, detail::WithCoverageCounter<decltype(core), T>{std::move(core)});
    }
}

/**
 * @brief 選択の配列について、ブロックごとにキー集合で選んだ要素列をキーの順に連結した Sequence の配列を
 *        1 ノードで維持する不変量ノードを登録する。
 *
 * result[k] = ++_{e ∈ S_k (キーの順)} table[e] (S_k はブロック k のキー集合)。キーの順は単一の選択版と同じ。
 * 空のブロックは空の Sequence。同一入力・同一内容で複数回呼んでもノード登録をスキップし既存の変数群を返す。
 * @tparam S 順序を持つ要素列の選択の配列の記述子型 (変数表なら `Sequence<T>`、定数表なら `std::vector<T>`)。
 * @param model 不変量ノードを登録するモデル。
 * @param selection 選択の配列の記述子。各キーは表の範囲内であること。
 * @return 連結 Sequence の変数群 (選択の配列のブロックと同じキー空間)。
 * @pre T のキー空間が model に宣言済みであること。
 * @pre 同じ要素が 1 ブロック内で選択中の複数の入力に同時に含まれないこと (Debug ビルドの評価時に検査。
 *   ブロック間では同じ要素列を選んでよい)。
 * @throws nacre::util::Exception 登録時に T のキー空間が未宣言、または定数表のパターンにキー空間外の
 *   要素がある場合。Debug ビルドでは評価時にキーが表の範囲外なら送出する。
 * @complexity 初回 O(Σ_k N_k)。差分更新は対象ブロックごとに単一の選択版と同じ。
 *   想定規模はブロック数 K = 1〜10³ (典型 10〜10²)、Σ_k N_k = 10〜10⁵ (典型 10³)、対象ブロック数 1〜K (典型 数件)。
 * @note 単一の選択版の持ち主の表をブロックごとに持つ。ブロックの表の大きさは、そのブロックの出力に現れた要素の添字の
 *   最大値に比例する (要素 1 つあたり 4 バイト)。
 */
template <template <class> class OutSeq = detail::DefaultSequence, detail::OrderedSelectionArray S>
auto Concat(Model& model, S selection) {
    using T = detail::SelectedArrayElemT<S>;
    using BlockKey = typename S::block_key_type;
    const KeySpace<T> elem_space = model.GetKeySpace<T>();
    detail::CheckSelectionPatterns(selection, elem_space);
    const std::size_t block_count = selection.keys.Count();
    const auto in = detail::InternInputs(model, In(std::move(selection)));
    return detail::RegisterCombineNodeArray<OutSeq<T>, T, BlockKey>(
        model, "concat", detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("concat"), in), in, block_count,
        detail::SelectionConcatCoreT<S, T>{elem_space});
}

/**
 * @brief 選択の配列について、ブロックごとにキー集合で選んだ集合群の和集合の配列を 1 ノードで維持する不変量
 *        ノードを登録する。
 *
 * result[k] = ∪_{e ∈ S_k} table[e] (S_k はブロック k のキー集合)。ブロック内の選択中の入力どうしは重なってよい。
 * 空のブロックは空の Set。同一入力・同一内容で複数回呼んでもノード登録をスキップし既存の変数群を返す。
 * @tparam OutSet 出力の集合の型 (`Set` か、記憶域をビット集合にした `BitmapSet`)。既定は `Set`。出力の型ごとに
 *   別のノードになる。
 * @tparam S キーの容器の選択の配列の記述子型 (表の値が `KeyContainer`。変数表でも定数表でもよい)。
 * @param model 不変量ノードを登録するモデル。
 * @param selection 選択の配列の記述子。各キーは表の範囲内であること。
 * @return 和集合 Set の変数群 (選択の配列のブロックと同じキー空間)。
 * @throws nacre::util::Exception Debug ビルドでは評価時にキーが表の範囲外なら送出する。
 * @complexity 初回 O(Σ_k N_k log N_k)。差分更新は対象ブロックごとに単一の選択版と同じ。
 *   想定規模はブロック数 K = 1〜10³ (典型 10〜10²)、要素のキー空間 N = 10〜10⁵ (典型 10³)、
 *   対象ブロック数 1〜K (典型 数件)。
 * @note メモリはブロック数 × 要素のキー空間 × 4 バイトに比例する (1000 ブロック × 10⁶ 要素で約 4GB)。
 */
template <template <class> class OutSet = detail::DefaultSet, detail::KeySelectionArray S>
auto Union(Model& model, S selection) {
    using T = detail::SelectedArrayElemT<S>;
    using R = OutSet<T>;
    using BlockKey = typename S::block_key_type;
    const std::size_t block_count = selection.keys.Count();
    const auto in = detail::InternInputs(model, In(detail::AsUnordered(std::move(selection))));
    return detail::RegisterCombineNodeArray<R, T, BlockKey>(
        model, "union", detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("union"), in), in, block_count,
        detail::WithCoverageCounter<detail::UnionCore<T, typename detail::SetStorageOf<R>::type>, T>{});
}

/**
 * @brief 選択の配列について、ブロックごとにキー集合で選んだ容器群の共通部分の配列を 1 ノードで維持する不変量
 *        ノードを登録する。
 *
 * result[k] = ∩_{e ∈ S_k} table[e] (S_k はブロック k のキー集合)。空のブロックは空の Set。
 * 同一入力・同一内容で複数回呼んでもノード登録をスキップし既存の変数群を返す。
 * @tparam OutSet 出力の集合の型 (`Set` か、記憶域をビット集合にした `BitmapSet`)。既定は `Set`。出力の型ごとに
 *   別のノードになる。
 * @tparam S キーの容器の選択の配列の記述子型 (表の値が `KeyContainer`。変数表でも定数表でもよい)。
 * @param model 不変量ノードを登録するモデル。
 * @param selection 選択の配列の記述子。各キーは表の範囲内であること。
 * @return 共通部分 Set の変数群 (選択の配列のブロックと同じキー空間)。
 * @throws nacre::util::Exception Debug ビルドでは評価時にキーが表の範囲外なら送出する。
 * @complexity 初回 O(Σ_k N_k log N_k)。差分更新は対象ブロックごとに単一の選択版と同じ。
 *   想定規模はブロック数 K = 1〜10³ (典型 10〜10²)、要素のキー空間 N = 10〜10⁵ (典型 10³)、
 *   対象ブロック数 1〜K (典型 数件)。
 * @note メモリはブロック数 × 要素のキー空間 × 4 バイトに比例する (1000 ブロック × 10⁶ 要素で約 4GB)。
 */
template <template <class> class OutSet = detail::DefaultSet, detail::KeySelectionArray S>
auto Intersection(Model& model, S selection) {
    using T = detail::SelectedArrayElemT<S>;
    using R = OutSet<T>;
    using BlockKey = typename S::block_key_type;
    const std::size_t block_count = selection.keys.Count();
    const auto in = detail::InternInputs(model, In(detail::AsUnordered(std::move(selection))));
    return detail::RegisterCombineNodeArray<R, T, BlockKey>(
        model, "intersection", detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("intersection"), in), in,
        block_count,
        detail::WithCoverageCounter<detail::IntersectionCore<T, typename detail::SetStorageOf<R>::type>, T>{});
}

/**
 * @brief 選択の配列について、ブロックごとにキー集合で選んだ容器群の要素ごとの被覆数の配列を 1 ノードで維持する
 *        不変量ノードを登録する。
 *
 * result[b][e] = |{k ∈ S_b : e ∈ table[k]}| (S_b はブロック b のキー集合) を全ブロック b と要素のキー空間の全 e に
 * ついて保持する。各ブロックの値は単一の選択版と同じで、空のブロックは全要素 0。同一入力・同一内容で複数回呼んでも
 * ノード登録をスキップし既存の変数群を返す。
 * @tparam S キーの容器の選択の配列の記述子型 (表の値が `KeyContainer`。変数表でも定数表でもよい)。
 * @param model 不変量ノードを登録するモデル。
 * @param selection 選択の配列の記述子。各キーは表の範囲内であること。
 * @return ブロックごとの被覆数の配列 (`VarArray<BlockKey, VarArray<T, std::int64_t>>`。束縛が動く配列
 *   (`Select(xs[a[t]], keys[t])` など) はセルの出力への参照 `CellRefArray<BlockKey, VarArray<T, std::int64_t>>`)。
 * @pre 要素のキー空間 T が model に宣言済みであること。
 * @throws nacre::util::Exception 登録時に T のキー空間が未宣言か空、または定数表のパターンにキー空間外の
 *   要素がある場合。全構築と、全キーへ及ぶ入力 (添字付きの式の表のスカラーの葉) が変わった差分伝播で、入力の要素が
 *   キー空間の範囲外の場合。Debug ビルドでは評価時にキーが表の範囲外なら送出する。
 * @complexity 初回 O(ブロック数 × N + Σ|入力|) (N は T のキー空間のサイズ)。差分更新は対象ブロックごとに単一の
 *   選択版と同じ。束縛が動いてブロックが移ったセルは O(Σ|旧入力| + Σ|入力|) で数え直す。
 *   想定規模はブロック数 K = 1〜10³ (典型 10〜10²)、N = 10〜10⁵ (典型 10³) で K × N ≤ 10⁶。
 * @note 出力はブロックごとに要素のキー空間全体の派生変数を持つ (K × N 変数)。K = 10³、N = 10⁵ では 10⁸ 変数となり、
 *   変数ごとの管理費 (名前・索引・値) で数十 GB に達する。
 */
template <detail::KeySelectionArray S>
auto CountContaining(Model& model, S selection) {
    using T = detail::SelectedArrayElemT<S>;
    using BlockKey = typename S::block_key_type;
    const KeySpace<T> elem_space = model.GetKeySpace<T>();
    detail::CheckSelectionPatterns(selection, elem_space);
    const std::size_t block_count = selection.keys.Count();
    const auto in = detail::InternInputs(model, In(detail::AsUnordered(std::move(selection))));
    return detail::RegisterCountContainingArray<T, BlockKey>(model, elem_space, in, block_count);
}

/**
 * @brief 選択の配列について、ブロックごとにキー集合で選んだ入力群の要素をソートキーで整列した Sequence の配列を
 *        維持する不変量ノードを登録する。
 *
 * result[k] = ブロック k で選択中の入力の全要素を (sort_key_k[e], e) で並べたもの。向き・同じ値・nullopt の規則は
 * `Sort` と同じ。ソートキーは配列で共有する 1 枚 (定数配列 / 変数表 / 添字付きの式)、または入れ子の配列を前の軸から
 * 引いた形 (ブロックの添字で引く `keys[t]`・種類で選ぶ `keys[kind[t]]`・キー変数で選ぶ `keys[k]`、定数配列と変数配列)。
 * 空のブロックは空の Sequence。同一入力・同一内容・同じ向きで複数回呼んでもノード登録をスキップし既存の変数群を返す。
 * @tparam S キーの容器の選択の配列の記述子型 (表の値が `KeyContainer`。変数表でも定数表でもよい)。
 * @tparam SortKeys ソートキーの型 (共有 1 枚、または入れ子の配列を引いた形)。
 * @param model 不変量ノードを登録するモデル。
 * @param selection 選択の配列の記述子。各キーは表の範囲内であること。
 * @param sort_keys ソートキー。各表のサイズは T のキー空間と一致すること。
 * @param order 整列の向き (既定は昇順)。
 * @return 整列 Sequence の配列 (選択の配列のブロックと同じキー空間。束縛が動く配列はセルの出力への参照
 *   `CellRefArray`)。
 * @pre T のキー空間が model に宣言済みであること。
 * @throws nacre::util::Exception 登録時に T のキー空間が未宣言、ソートキーを引く添字の位置の数がブロック数と
 *   一致しない、動的なソートキーの表のサイズがキー空間と一致しない、または定数表のパターンにキー空間外の
 *   要素がある場合。Debug ビルドでは評価時にキーが表の範囲外なら送出する。
 * @complexity 共有 1 枚の静的なソートキー: 登録 O(Σ|表|) (全行の比較)。初回 O(Σ_k N_k log N_k)。差分更新は
 *   対象ブロックごとに単一の選択版と同じ。それ以外: 和集合の段とブロックごとの `Sort` の計算量の和。
 *   想定規模はブロック数 K = 1〜10³ (典型 10〜10²)、要素のキー空間 N = 10〜10⁵ (典型 10³)、
 *   対象ブロック数 1〜K (典型 数件)。
 * @note メモリはブロック数 × 要素のキー空間 × 4 バイトに比例する (1000 ブロック × 10⁶ 要素で約 4GB)。
 */
template <template <class> class OutSeq = detail::DefaultSequence, detail::KeySelectionArray S, class SortKeys>
    requires(detail::SortKeyFor<SortKeys, detail::SelectedArrayElemT<S>> ||
             detail::SortKeyLookupFor<SortKeys, detail::SelectedArrayElemT<S>> ||
             detail::UnindexedSortKeyFor<SortKeys, detail::SelectedArrayElemT<S>>)
auto SortedUnion(Model& model, S selection, const SortKeys& sort_keys, const SortOrder order = SortOrder::Ascending) {
    using T = detail::SelectedArrayElemT<S>;
    using BlockKey = typename S::block_key_type;
    detail::RequireIndexedSortKey<SortKeys, T>();
    const KeySpace<T> elem_space = model.GetKeySpace<T>();
    detail::CheckSelectionPatterns(selection, elem_space);
    const std::size_t block_count = selection.keys.Count();
    const auto register_unions = [&](S sel) {
        const auto in = detail::InternInputs(model, In(detail::AsUnordered(std::move(sel))));
        return detail::RegisterCombineNodeArray<Set<T>, T, BlockKey>(
            model, "union", detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("union"), in), in,
            block_count, detail::WithCoverageCounter<detail::UnionCore<T>, T>{});
    };

    if constexpr (detail::UnindexedSortKeyFor<SortKeys, T>) {
        return VarArray<BlockKey, OutSeq<T>>{};
    } else if constexpr (detail::IsConstArrayV<SortKeys>) {
        const auto [core, key_id] = detail::MakeSortedCore(model, sort_keys, order);
        return detail::RegisterSortedUnionArray<T, BlockKey, typename detail::OrderedStorageOf<OutSeq<T>>::type>(
            model, std::move(selection), block_count, core, key_id);
    } else {
        using Unions = decltype(register_unions(std::declval<S>()));
        using TwoStage = decltype(detail::LiftSorted<OutSeq>(
            model, std::declval<const Unions&>()[model.Each<BlockKey>()], sort_keys, order));
        if constexpr (!detail::DenseTable<SortKeys>) {
            if constexpr (detail::IsConstArrayV<decltype(sort_keys.array)>) {
                using Folded = decltype(SortedUnion<OutSeq>(
                    model, std::move(selection),
                    detail::LeadingRowArray<std::tuple_size_v<decltype(sort_keys.keys)>>(sort_keys.array), order));
                if constexpr (std::is_same_v<Folded, TwoStage>) {
                    const auto part = detail::DecomposeAuxTable(model, sort_keys);
                    if (!part.rows.empty() && detail::AuxPartUniform(part)) {
                        return SortedUnion<OutSeq>(
                            model, std::move(selection),
                            detail::LeadingRowArray<std::tuple_size_v<decltype(sort_keys.keys)>>(sort_keys.array),
                            order);
                    }
                }
            }
        }
        const auto unions = register_unions(std::move(selection));
        return detail::LiftSorted<OutSeq>(model, unions[model.Each<BlockKey>()], sort_keys, order);
    }
}

/**
 * @brief 容器の族 (配列の全要素) をキー順に連結した Sequence を維持する不変量ノードを登録する。
 *
 * result = ++_{k (昇順)} vars[k]。族は、添字なしの変数配列 `VarArray<K, C>`・定数配列 `ConstArray<K, C>`、
 * 素の葉 `xs[t]` / `cs[t]`、定数のキーで引いた葉 `xs[ca[t]]`、束縛が動く族 (`xs[a[t]]` / `xs[a[b[t]]]` /
 * 容器値の If `If(s[t], A[t], B[t])`) で受ける。同じ容器を指す位置は 1 つに畳み、同じ容器を 2 度連結しない。
 * 差分の規則・前提・計算量は選択版に同じ。
 * @tparam X 束の型 (容器は Sequence / PartitionSequence)。
 * @param model 不変量ノードを登録するモデル。
 * @param vars 連結する順序コンテナの族 (キー昇順に連結)。
 * @return 連結 Sequence の変数。
 * @pre T のキー空間が model に宣言済みであること。同じ要素が複数の入力に同時に含まれないこと。
 * @throws nacre::util::Exception vars の発行元が model と違う (未発行の配列を含む)、または T のキー空間が未宣言の
 *   場合 (登録時)。空の配列は空の列を出力する。
 */
template <template <class> class OutSeq = detail::DefaultSequence, detail::ContainerBundleArray X>
    requires SequenceContainer<detail::ContainerBundleContainerT<X>>
Var<OutSeq<typename detail::ContainerBundleContainerT<X>::value_type>> Concat(Model& model, const X& vars) {
    return Concat<OutSeq>(model, detail::BundleSelectionOf(model, vars));
}

/**
 * @brief 容器の族 (配列の全要素) の和集合を維持する不変量ノードを登録する。
 *
 * result = ∪_k vars[k]。族の形は `Concat` に同じ。差分の規則・計算量は選択版に同じ。
 * @tparam OutSet 出力の集合の型 (`Set` か、記憶域をビット集合にした `BitmapSet`)。既定は `Set`。出力の型ごとに
 *   別のノードになる。
 * @tparam X 束の型 (容器は `KeyContainer`)。
 * @param model 不変量ノードを登録するモデル。
 * @param vars 合成する容器の族。
 * @return 和集合 Set の変数。
 * @post 出力の要素集合は全入力の要素集合の和に一致する。
 * @throws nacre::util::Exception vars の発行元が model と違う場合 (未発行の配列を含む。登録時)。空の配列は空集合を
 *   出力する。
 */
template <template <class> class OutSet = detail::DefaultSet, detail::ContainerBundleArray X>
Var<OutSet<typename detail::ContainerBundleContainerT<X>::value_type>> Union(Model& model, const X& vars) {
    return Union<OutSet>(model, detail::BundleSelectionOf(model, vars));
}

/**
 * @brief 容器の族 (配列の全要素) の要素の和集合をソートキーで整列した Sequence を維持する不変量ノードを登録する。
 *
 * result = 全入力の要素を (sort_key[e], e) で並べたもの。族の形は `Concat` に同じ。ソートキーの形・向き・同じ値・
 * nullopt の規則は `Sort` と同じ。
 * @tparam X 束の型 (容器は `KeyContainer`)。
 * @tparam SortKey ソートキーの型 (`Sort` と同じ。入れ子の配列を引いた形は、出力が 1 つの列なので単一のキーで引いた
 *   `keys[k]` だけを受ける)。
 * @param model 不変量ノードを登録するモデル。
 * @param vars 合成するコンテナの族。
 * @param sort_key 要素ごとのソートキー。サイズは要素のキー空間と一致すること。
 * @param order 整列の向き (既定は昇順)。
 * @return 整列 Sequence の変数。
 * @pre 要素のキー空間が model に宣言済みであること。
 * @post 出力は全入力の要素集合の和を持ち、隣接する任意の要素 (a, b) で a が b より前 (`SortOrder` の規則)。
 * @throws nacre::util::Exception vars の発行元が model と違う場合 (未発行の配列を含む)。その他は `Sort` に準ずる。
 *   空の配列は空の列を出力する。
 */
template <template <class> class OutSeq = detail::DefaultSequence, detail::ContainerBundleArray X, class SortKey>
    requires(detail::SortKeyFor<SortKey, typename detail::ContainerBundleContainerT<X>::value_type> ||
             detail::ScalarSortKeyLookupFor<SortKey, typename detail::ContainerBundleContainerT<X>::value_type>)
Var<OutSeq<typename detail::ContainerBundleContainerT<X>::value_type>> SortedUnion(
    Model& model, const X& vars, SortKey sort_key, const SortOrder order = SortOrder::Ascending) {
    if constexpr (detail::kContainerBundleIsVar<X> && !PermutationContainer<detail::ContainerBundleContainerT<X>>) {
        const auto containers = detail::BundleVarsOf(model, vars);
        if (containers.size() == 1) return detail::LiftSorted<OutSeq>(model, *containers.begin(), sort_key, order);
    }
    return SortedUnion<OutSeq>(model, detail::BundleSelectionOf(model, vars), sort_key, order);
}

/**
 * @brief 容器の族 (配列の全要素) について、要素ごとの被覆数 (要素を含む容器の数) の配列を 1 ノードで維持する不変量
 *        ノードを登録する。
 *
 * result[e] = |{k : e ∈ vars[k]}| を要素のキー空間の全 e について保持する。族の形は `Concat` に同じ。同じ容器を指す
 * 位置が複数あっても 1 度しか数えない (位置ごとに数えるなら選択の配列 `Select(table, xs[a[t]])` を渡す)。
 * 差分の規則・計算量は選択版に同じ。
 * @tparam X 束の型 (容器は `KeyContainer`)。
 * @param model 不変量ノードを登録するモデル。
 * @param sets 被覆数を数える容器の族。
 * @return 被覆数の変数配列 (`VarArray<T, std::int64_t>`)。要素数は T のキー空間のサイズ。
 * @pre 要素のキー空間 T が model に宣言済みであること。
 * @throws nacre::util::Exception sets の発行元が model と違う (未発行の配列を含む)、または T のキー空間が未宣言か
 *   空の場合 (登録時。空の配列は全要素の被覆数 0)。全構築で入力の要素がキー空間の範囲外の場合。
 */
template <detail::ContainerBundleArray X>
VarArray<typename detail::ContainerBundleContainerT<X>::value_type, std::int64_t> CountContaining(Model& model,
                                                                                                  const X& sets) {
    return CountContaining(model, detail::BundleSelectionOf(model, sets));
}

/**
 * @brief 容器の族 (配列の全要素) の共通部分を維持する不変量ノードを登録する。
 *
 * result = ∩_k sets[k]。族の形は `Concat` に同じ。同じ容器を指す位置は 1 つに畳む。
 * @tparam OutSet 出力の集合の型 (`Set` か、記憶域をビット集合にした `BitmapSet`)。既定は `Set`。出力の型ごとに
 *   別のノードになる。
 * @tparam X 束の型 (容器は `KeyContainer`)。
 * @param model 不変量ノードを登録するモデル。
 * @param sets 共通部分を取る容器の族。
 * @return 共通部分 Set の変数。
 * @post 出力の要素集合は全入力の要素集合の共通部分に一致する (空の族は空集合)。
 * @throws nacre::util::Exception sets の発行元が model と違う場合 (未発行の配列を含む。登録時)。
 */
template <template <class> class OutSet = detail::DefaultSet, detail::ContainerBundleArray X>
Var<OutSet<typename detail::ContainerBundleContainerT<X>::value_type>> Intersection(Model& model, const X& sets) {
    if constexpr (detail::kContainerBundleIsVar<X>) {
        if (detail::BundleVarsOf(model, sets).size() == 1) return Union<OutSet>(model, sets);
    }
    return Intersection<OutSet>(model, detail::BundleSelectionOf(model, sets));
}

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_COMBINE_H
