#ifndef NACRE_CBLS_MEMBERSHIP_OP_H
#define NACRE_CBLS_MEMBERSHIP_OP_H

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <variant>
#include <vector>

#include "nacre/cbls/permutation.h"
#include "nacre/cbls/sequence_op.h"
#include "nacre/cbls/set_op.h"
#include "nacre/util/traits.h"

namespace nacre::cbls {

namespace detail {

template <nacre::util::StrongIdType Key, class OnInsert, class OnErase>
void ForEachMembershipOp(const SetOperations<Key>& ops, OnInsert&& on_insert, OnErase&& on_erase) {
    using Ops = SetOperations<Key>;
    static_assert(std::variant_size_v<typename Ops::Operation> == 4);
    for (const auto& operation : ops) {
        if (const auto* insert = std::get_if<typename Ops::InsertOp>(&operation)) {
            on_insert(insert->elem);
        } else if (const auto* erase = std::get_if<typename Ops::EraseOp>(&operation)) {
            on_erase(erase->elem);
        } else if (const auto* insert_range = std::get_if<typename Ops::InsertRangeOp>(&operation)) {
            for (const Key key : ops.ElemsOf(*insert_range)) on_insert(key);
        } else {
            for (const Key key : ops.ElemsOf(std::get<typename Ops::EraseRangeOp>(operation))) on_erase(key);
        }
    }
}

template <nacre::util::StrongIdType Key, class OnInsert, class OnErase>
void ForEachMembershipOp(const SequenceOperations<Key>& ops, OnInsert&& on_insert, OnErase&& on_erase) {
    using Ops = SequenceOperations<Key>;
    for (const auto& operation : ops) {
        if (const auto* insert = std::get_if<typename Ops::InsertOp>(&operation)) {
            on_insert(insert->elem);
        } else if (const auto* erase = std::get_if<typename Ops::EraseOp>(&operation)) {
            on_erase(erase->elem);
        } else if (const auto* insert_range = std::get_if<typename Ops::InsertRangeOp>(&operation)) {
            for (const Key key : ops.ElemsOf(*insert_range)) on_insert(key);
        } else if (const auto* erase_range = std::get_if<typename Ops::EraseRangeOp>(&operation)) {
            for (const Key key : ops.ElemsOf(*erase_range)) on_erase(key);
        } else if (const auto* erase_insert = std::get_if<typename Ops::EraseInsertOp>(&operation)) {
            const auto erased = ops.ErasedOf(*erase_insert);
            for (auto it = erased.rbegin(); it != erased.rend(); ++it) on_erase(it->second);
            for (const auto& [index, key] : ops.InsertedOf(*erase_insert)) on_insert(key);
        }
    }
}

template <nacre::util::StrongIdType Key, class OnInsert, class OnErase>
void ForEachMembershipOp(const PermutationOperations<Key>&, OnInsert&&, OnErase&&) noexcept {}

template <nacre::util::StrongIdType Key>
bool HasMembershipOp(const SetOperations<Key>& ops) noexcept {
    return !ops.empty();
}
template <nacre::util::StrongIdType Key>
bool HasMembershipOp(const SequenceOperations<Key>& ops) noexcept {
    using Ops = SequenceOperations<Key>;
    for (const auto& operation : ops) {
        if (std::holds_alternative<typename Ops::InsertOp>(operation) ||
            std::holds_alternative<typename Ops::EraseOp>(operation) ||
            std::holds_alternative<typename Ops::InsertRangeOp>(operation) ||
            std::holds_alternative<typename Ops::EraseRangeOp>(operation) ||
            std::holds_alternative<typename Ops::EraseInsertOp>(operation)) {
            return true;
        }
    }
    return false;
}
template <nacre::util::StrongIdType Key>
constexpr bool HasMembershipOp(const PermutationOperations<Key>&) noexcept {
    return false;
}

template <class Ops, nacre::util::StrongIdType T>
void CollectMembershipOpElems(const Ops& ops, std::vector<T>& out) {
    const auto push = [&](const T elem) { out.push_back(elem); };
    ForEachMembershipOp(ops, push, push);
}

template <nacre::util::StrongIdType T>
void KeepOddOccurrences(std::vector<T>& out, const std::size_t first) {
    std::sort(out.begin() + static_cast<std::ptrdiff_t>(first), out.end());
    std::size_t write = first;
    for (std::size_t read = first; read < out.size();) {
        const T elem = out[read];
        std::size_t count = 0;
        for (; read < out.size() && out[read] == elem; ++read) ++count;
        if (count % 2 == 1) out[write++] = elem;
    }
    out.resize(write);
}

template <class Ops, nacre::util::StrongIdType T>
void AppendNetMembershipOpElems(const Ops& ops, std::vector<T>& out) {
    const std::size_t first = out.size();
    CollectMembershipOpElems(ops, out);
    KeepOddOccurrences(out, first);
}

}  // namespace detail

/**
 * @brief 表を引くキーの容器 (Set / PartitionSet / Sequence / Permutation) を表す concept。
 *        順序を持つ容器では走査がその順序に従い、順序操作は所属の変化として現れない。
 */
template <class C>
concept KeyContainer =
    nacre::util::StrongIdType<typename C::value_type> && requires(const C c, const typename C::value_type e) {
        { c.contains(e) } -> std::convertible_to<bool>;
        { c.size() } -> std::convertible_to<std::size_t>;
        { c.empty() } -> std::convertible_to<bool>;
        { c.begin() };
        { c.end() };
        { detail::HasMembershipOp(c.GetOperations()) } -> std::convertible_to<bool>;
    };

namespace detail {

template <KeyContainer C>
void CollectNetMembershipChanges(const C& container, std::vector<typename C::value_type>& inserted,
                                 std::vector<typename C::value_type>& erased) {
    inserted.clear();
    erased.clear();
    AppendNetMembershipOpElems(container.GetOperations(), inserted);
    std::size_t write = 0;
    for (std::size_t read = 0; read < inserted.size(); ++read) {
        const auto elem = inserted[read];
        if (container.contains(elem)) {
            inserted[write++] = elem;
        } else {
            erased.push_back(elem);
        }
    }
    inserted.resize(write);
}

}  // namespace detail

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_MEMBERSHIP_OP_H
