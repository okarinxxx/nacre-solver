#ifndef NACRE_CBLS_DETAIL_CONTAINER_WRITE_H
#define NACRE_CBLS_DETAIL_CONTAINER_WRITE_H

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <span>
#include <utility>
#include <vector>

#include "nacre/cbls/ordered_container.h"
#include "nacre/cbls/sequence.h"
#include "nacre/cbls/set.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/cbls/var_ref.h"
#include "nacre/util/strong_id.h"

namespace nacre::cbls::detail {

template <nacre::util::StrongIdType T, class At, class TStorage = detail::OrderedStorage<T>>
void WriteSequenceTo(VarAccessor& va, const VarWriteRef<Sequence<T, TStorage>>& out_ref, const std::size_t size,
                     const At& at, std::vector<std::pair<std::size_t, T>>& placed) {
    const Sequence<T, TStorage>& out = va.GetValue(out_ref);
    const std::size_t common = std::min(out.size(), size);
    std::size_t head = 0;
    while (head < common && out[head] == at(head)) ++head;
    std::size_t tail = 0;
    while (tail < common - head && out[out.size() - 1 - tail] == at(size - 1 - tail)) ++tail;
    placed.clear();
    for (std::size_t i = head; i + tail < out.size(); ++i) placed.emplace_back(i, out[i]);
    const std::size_t erase_count = placed.size();
    for (std::size_t i = head; i + tail < size; ++i) placed.emplace_back(i, at(i));
    const std::span<const std::pair<std::size_t, T>> all(placed);
    WriteSubsequenceDiff(va, out_ref, all.first(erase_count), all.subspan(erase_count));
}

template <nacre::util::StrongIdType T, class S, class Range>
void WriteSetTo(VarAccessor& va, const VarWriteRef<Set<T, S>>& out_ref, const Range& target) {
    const Set<T, S>& out = va.GetValue(out_ref);
    std::vector<T> erased;
    std::vector<T> inserted;
    std::set_difference(out.begin(), out.end(), target.begin(), target.end(), std::back_inserter(erased));
    std::set_difference(target.begin(), target.end(), out.begin(), out.end(), std::back_inserter(inserted));
    if (erased.empty() && inserted.empty()) return;
    Set<T, S>& mutable_out = va.MutateValue(out_ref);
    if (!erased.empty()) mutable_out.EraseRange(erased);
    if (!inserted.empty()) mutable_out.InsertRange(inserted);
}

}  // namespace nacre::cbls::detail

#endif  // NACRE_CBLS_DETAIL_CONTAINER_WRITE_H
