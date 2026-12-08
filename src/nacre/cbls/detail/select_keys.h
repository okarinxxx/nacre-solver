#ifndef NACRE_CBLS_DETAIL_SELECT_KEYS_H
#define NACRE_CBLS_DETAIL_SELECT_KEYS_H

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/cbls/definition.h"
#include "nacre/cbls/detail/const_order.h"
#include "nacre/cbls/detail/indexed_expr_binding.h"
#include "nacre/cbls/detail/invariant_key.h"
#include "nacre/cbls/detail/select_shape.h"
#include "nacre/cbls/diff.h"
#include "nacre/cbls/input_slot.h"
#include "nacre/cbls/membership_op.h"
#include "nacre/cbls/model.h"
#include "nacre/cbls/ordered_container.h"
#include "nacre/cbls/ordered_op.h"
#include "nacre/cbls/sequence.h"
#include "nacre/cbls/set_op.h"
#include "nacre/cbls/subscription_manager.h"
#include "nacre/cbls/trigger_list.h"
#include "nacre/cbls/var.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/cbls/var_expr.h"
#include "nacre/cbls/var_ref.h"
#include "nacre/util/exception.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/strong_id.h"
#include "nacre/util/traits.h"

namespace nacre::cbls::detail {
template <class V>
concept KeysView = requires(const V v, const typename V::Key key, void (*fn)(typename V::Key)) {
    { V::kIsOrdered } -> std::convertible_to<bool>;
    v.begin();
    v.end();
    { v.size() } -> std::convertible_to<std::size_t>;
    { v.empty() } -> std::convertible_to<bool>;
    { v.contains(key) } -> std::convertible_to<bool>;
    { v.Changed() } -> std::convertible_to<bool>;
    { v.Replaced() } -> std::convertible_to<bool>;
    v.ForEachMembershipChange(fn, fn);
    v.ForEachAtStart(fn);
} && (!V::kIsOrdered || requires(const V v, const typename V::Key key, std::vector<typename V::Key>& out) {
                       { v.GetPosition(key) } -> std::convertible_to<std::size_t>;
                       v.CollectOrderTouched(out);
                       { v.OrderAffectedRange() } -> std::same_as<AffectedIndexRange>;
                       { v.Front() } -> std::same_as<std::optional<typename V::Key>>;
                       { v.Back() } -> std::same_as<std::optional<typename V::Key>>;
                       { v.At(std::size_t{}) } -> std::convertible_to<typename V::Key>;
                       { v.SizeAtStart() } -> std::convertible_to<std::size_t>;
                       { v.OrderTouched() } -> std::convertible_to<bool>;
                   });

template <class View, nacre::util::StrongIdType Key>
void CollectNetMembershipChangesOf(const View& view, std::vector<Key>& inserted, std::vector<Key>& erased) {
    inserted.clear();
    erased.clear();
    const auto push = [&inserted](const Key key) { inserted.push_back(key); };
    view.ForEachMembershipChange(push, push);
    KeepOddOccurrences(inserted, 0);
    std::size_t write = 0;
    for (std::size_t read = 0; read < inserted.size(); ++read) {
        const Key key = inserted[read];
        if (view.contains(key)) {
            inserted[write++] = key;
        } else {
            erased.push_back(key);
        }
    }
    inserted.resize(write);
}

template <KeyContainer C, class Fn>
void ForEachMemberAtStart(const C& container, Fn&& fn) {
    using Key = typename C::value_type;
    const auto& ops = container.GetOperations();
    if (!HasMembershipOp(ops)) {
        for (const Key key : container) fn(key);
        return;
    }
    std::vector<Key> churned;
    const auto collect = [&](const Key key) { churned.push_back(key); };
    ForEachMembershipOp(ops, collect, collect);
    std::sort(churned.begin(), churned.end());
    const auto flipped = [&](const Key key) {
        const auto [first, last] = std::equal_range(churned.begin(), churned.end(), key);
        return (last - first) % 2 == 1;
    };
    for (const Key key : container) {
        if (!flipped(key)) fn(key);
    }
    for (auto it = churned.begin(); it != churned.end();) {
        const auto run_end = std::upper_bound(it, churned.end(), *it);
        const bool was_member_at_start = (run_end - it) % 2 == 1 && !container.contains(*it);
        if (was_member_at_start) fn(*it);
        it = run_end;
    }
}

template <OrderedContainer C>
std::size_t SizeAtStartOf(const C& container) {
    std::size_t len = container.size();
    if constexpr (SequenceContainer<C>) {
        using SeqOps = SequenceOperations<typename C::value_type>;
        for (const auto& operation : container.GetOperations()) {
            nacre::util::VisitVariant(
                operation, [&](const typename SeqOps::InsertOp&) { --len; },
                [&](const typename SeqOps::InsertRangeOp& op) { len -= op.count; },
                [&](const typename SeqOps::EraseOp&) { ++len; },
                [&](const typename SeqOps::EraseRangeOp& op) { len += op.count; },
                [&](const typename SeqOps::EraseInsertOp& op) { len = len + op.erased_count - op.inserted_count; },
                [](const typename SeqOps::MoveOp&) {}, [](const typename SeqOps::SwapOp&) {},
                [](const typename SeqOps::ReverseOp&) {}, [](const typename SeqOps::MoveRangeOp&) {});
        }
    }
    return len;
}

template <nacre::util::StrongIdType T, class TStorage = detail::OrderedStorage<T>>
void ReplayOrderOps(Sequence<T, TStorage>& out, const SequenceOperations<T>& operations, const std::size_t offset) {
    using Ops = SequenceOperations<T>;
    for (const auto& operation : operations) {
        nacre::util::VisitVariant(
            operation, [&](const typename Ops::MoveOp& op) { out.Move(op.src_index + offset, op.dst_index + offset); },
            [&](const typename Ops::SwapOp& op) { out.Swap(op.pos1 + offset, op.pos2 + offset); },
            [&](const typename Ops::ReverseOp& op) { out.Reverse(op.start + offset, op.end + offset); },
            [&](const typename Ops::MoveRangeOp& op) {
                out.MoveRange(op.src_index + offset, op.length, op.dst_index + offset);
            },
            [](const typename Ops::InsertOp&) {
                throw nacre::util::Exception("順序操作の再生に Insert が含まれています。");
            },
            [](const typename Ops::EraseOp&) {
                throw nacre::util::Exception("順序操作の再生に Erase が含まれています。");
            },
            [](const typename Ops::InsertRangeOp&) {
                throw nacre::util::Exception("順序操作の再生に InsertRange が含まれています。");
            },
            [](const typename Ops::EraseRangeOp&) {
                throw nacre::util::Exception("順序操作の再生に EraseRange が含まれています。");
            },
            [](const typename Ops::EraseInsertOp&) {
                throw nacre::util::Exception("順序操作の再生に EraseInsert が含まれています。");
            });
    }
}

template <nacre::util::StrongIdType T>
std::size_t PositionBeforeOrderOps(const SequenceOperations<T>& operations, std::size_t pos) {
    using Ops = SequenceOperations<T>;
    for (auto it = operations.rbegin(); it != operations.rend(); ++it) {
        nacre::util::VisitVariant(
            *it,
            [&](const typename Ops::MoveOp& op) {
                const bool slid_down_by_forward_move =
                    op.src_index < op.dst_index && op.src_index <= pos && pos < op.dst_index;
                const bool slid_up_by_backward_move =
                    op.dst_index < op.src_index && op.dst_index < pos && pos <= op.src_index;
                if (pos == op.dst_index) {
                    pos = op.src_index;
                } else if (slid_down_by_forward_move) {
                    ++pos;
                } else if (slid_up_by_backward_move) {
                    --pos;
                }
            },
            [&](const typename Ops::SwapOp& op) {
                if (pos == op.pos1) {
                    pos = op.pos2;
                } else if (pos == op.pos2) {
                    pos = op.pos1;
                }
            },
            [&](const typename Ops::ReverseOp& op) {
                if (op.start <= pos && pos <= op.end) pos = op.start + op.end - pos;
            },
            [&](const typename Ops::MoveRangeOp& op) {
                const bool inside_moved_range = op.dst_index <= pos && pos < op.dst_index + op.length;
                const bool slid_down_by_forward_move =
                    op.src_index < op.dst_index && op.src_index <= pos && pos < op.dst_index;
                const bool slid_up_by_backward_move =
                    op.dst_index < op.src_index && op.dst_index + op.length <= pos && pos < op.src_index + op.length;
                if (inside_moved_range) {
                    pos = op.src_index + (pos - op.dst_index);
                } else if (slid_down_by_forward_move) {
                    pos += op.length;
                } else if (slid_up_by_backward_move) {
                    pos -= op.length;
                }
            },
            [](const auto&) {});
    }
    return pos;
}

template <class Keys>
auto KeysIteratorAt(const Keys& keys, const std::size_t i) {
    if constexpr (requires { keys.IteratorAt(i); }) {
        return keys.IteratorAt(i);
    } else {
        return keys.begin() + static_cast<std::ptrdiff_t>(i);
    }
}

template <KeyContainer C>
struct ContainerKeysView {
    using container_type = C;
    using Key = typename C::value_type;
    using value_type = Key;
    static constexpr bool kIsOrdered = OrderedContainer<C>;

    const C* keys;

    auto begin() const { return keys->begin(); }
    auto end() const { return keys->end(); }
    std::size_t size() const { return keys->size(); }
    bool empty() const { return keys->empty(); }
    bool contains(const Key key) const { return keys->contains(key); }
    bool Changed() const noexcept { return HasMembershipOp(keys->GetOperations()); }
    static constexpr bool Replaced() noexcept { return false; }

    template <class OnInsert, class OnErase>
    void ForEachMembershipChange(OnInsert&& on_insert, OnErase&& on_erase) const {
        const auto& ops = keys->GetOperations();
        if (ops.empty()) return;
        ForEachMembershipOp(ops, on_insert, on_erase);
    }
    template <class Fn>
    void ForEachAtStart(Fn&& fn) const {
        ForEachMemberAtStart(*keys, fn);
    }

    std::size_t GetPosition(const Key key) const
        requires kIsOrdered
    {
        return keys->GetPosition(key);
    }
    void CollectOrderTouched(std::vector<Key>& out) const
        requires kIsOrdered
    {
        CollectOrderTouchedElems(*keys, out);
    }
    AffectedIndexRange OrderAffectedRange() const
        requires kIsOrdered
    {
        return GetAffectedIndexRange(keys->GetOperations());
    }
    std::optional<Key> Front() const
        requires requires(const C c) { c.front(); }
    {
        return keys->empty() ? std::nullopt : std::optional<Key>{keys->front()};
    }
    std::optional<Key> Back() const
        requires requires(const C c) { c.back(); }
    {
        return keys->empty() ? std::nullopt : std::optional<Key>{keys->back()};
    }
    Key At(const std::size_t i) const
        requires kIsOrdered
    {
        return (*keys)[i];
    }
    auto IteratorAt(const std::size_t i) const
        requires requires(const C& c) { c.IteratorAt(i); }
    {
        return keys->IteratorAt(i);
    }
    std::size_t Rank(const Key key) const
        requires requires(const C& c) { c.Rank(key); }
    {
        return keys->Rank(key);
    }
    std::size_t SizeAtStart() const
        requires kIsOrdered
    {
        return SizeAtStartOf(*keys);
    }
    bool OrderTouched() const noexcept
        requires kIsOrdered
    {
        return !keys->GetOperations().empty();
    }
    void CollectNetMembershipChanged(std::vector<Key>& out) const {
        AppendNetMembershipOpElems(keys->GetOperations(), out);
    }
    template <class OutStorage>
    void ReplayOrderOpsInto(Sequence<Key, OutStorage>& out) const
        requires SequenceContainer<C>
    {
        const auto& ops = keys->GetOperations();
        if (ops.empty()) return;
        const std::size_t keys_start_in_out = out.GetPosition((*keys)[0]) - PositionBeforeOrderOps(ops, 0);
        ReplayOrderOps(out, ops, keys_start_in_out);
    }

    template <class Fn>
    void ForEachCurrent(Fn& fn) const {
        for (const Key k : *keys) fn(static_cast<std::uint32_t>(k.ToIndex()), k);
    }
    template <class OnInsert, class OnErase>
    void ForEachChurned(OnInsert& on_insert, OnErase& on_erase) const {
        const auto& ops = keys->GetOperations();
        if (!HasMembershipOp(ops)) return;
        ForEachMembershipOp(
            ops, [&](const Key k) { on_insert(static_cast<std::uint32_t>(k.ToIndex()), k); },
            [&](const Key k) { on_erase(static_cast<std::uint32_t>(k.ToIndex()), k); });
    }
};

template <KeyContainer C>
ContainerKeysView<C> KeysViewOf(const C& container) noexcept {
    return {&container};
}

template <nacre::util::StrongIdType K>
struct ConstKeysView {
    using Key = K;
    using value_type = K;
    static constexpr bool kIsOrdered = false;

    const std::vector<Key>* keys;

    auto begin() const noexcept { return keys->begin(); }
    auto end() const noexcept { return keys->end(); }
    std::size_t size() const noexcept { return keys->size(); }
    bool empty() const noexcept { return keys->empty(); }
    bool contains(const Key key) const noexcept {
        const std::size_t i = key.ToIndex();
        const bool is_stored_at_own_index = i < keys->size() && (*keys)[i] == key;
        if (is_stored_at_own_index) return true;
        return std::binary_search(keys->begin(), keys->end(), key);
    }
    static constexpr bool Changed() noexcept { return false; }
    static constexpr bool Replaced() noexcept { return false; }
    std::optional<Key> Front() const noexcept {
        return keys->empty() ? std::nullopt : std::optional<Key>{keys->front()};
    }
    std::optional<Key> Back() const noexcept { return keys->empty() ? std::nullopt : std::optional<Key>{keys->back()}; }
    template <class OnInsert, class OnErase>
    static void ForEachMembershipChange(OnInsert&&, OnErase&&) noexcept {}
    template <class Fn>
    void ForEachAtStart(Fn&& fn) const {
        for (const Key k : *keys) fn(k);
    }
    template <class Fn>
    void ForEachCurrent(Fn& fn) const {
        for (const Key k : *keys) fn(static_cast<std::uint32_t>(k.ToIndex()), k);
    }
};

template <bool kOrdered, nacre::util::StrongIdType Key>
void NormalizeConstKeys(std::vector<Key>& keys) {
    if constexpr (kOrdered) {
        std::vector<Key> sorted = keys;
        std::sort(sorted.begin(), sorted.end());
        if (std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end()) [[unlikely]] {
            throw nacre::util::Exception("Select の定数キー列に同じキーが 2 度現れます。");
        }
    } else {
        std::sort(keys.begin(), keys.end());
        if (std::adjacent_find(keys.begin(), keys.end()) != keys.end()) [[unlikely]] {
            throw nacre::util::Exception("Select の定数キー集合に同じキーが 2 度現れます。");
        }
    }
}

template <class KeyT>
struct EntryKeyOf {
    using type = KeyT;
};
template <class Key>
struct EntryKeyOf<std::optional<Key>> {
    using type = Key;
};

template <class KeyT>
struct EntryKeyView {
    static constexpr bool kIsOptional = nacre::util::IsOptionalV<KeyT>;
    static constexpr bool kIsOrdered = false;
    using Key = typename EntryKeyOf<KeyT>::type;

    const VarAccessor* va;
    const VarReadRef<KeyT>* ref;

    const KeyT& Current() const { return va->GetValue(*ref); }
    bool Changed() const { return va->IsChanged(*ref); }
    const KeyT& Previous() const { return va->GetPrevValue(*ref); }

    template <class Fn>
    void ForEachCurrent(Fn& fn) const {
        Visit(Current(), [&](const Key k) { fn(static_cast<std::uint32_t>(k.ToIndex()), k); });
    }
    template <class OnInsert, class OnErase>
    void ForEachChurned(OnInsert& on_insert, OnErase& on_erase) const {
        if (!Changed()) return;
        Visit(Previous(), [&](const Key k) { on_erase(static_cast<std::uint32_t>(k.ToIndex()), k); });
        Visit(Current(), [&](const Key k) { on_insert(static_cast<std::uint32_t>(k.ToIndex()), k); });
    }

   private:
    template <class Fn>
    static void Visit(const KeyT& key, Fn&& fn) {
        if constexpr (kIsOptional) {
            if (key) fn(*key);
        } else {
            fn(key);
        }
    }
};

template <class KeyT>
struct EntryKeysView : EntryKeyView<KeyT> {
    using Base = EntryKeyView<KeyT>;
    using Key = typename Base::Key;
    using value_type = Key;

    const Key* begin() const { return KeyPtr(this->Current()); }
    const Key* end() const {
        const Key* first = begin();
        return first ? first + 1 : nullptr;
    }
    std::size_t size() const { return begin() ? 1 : 0; }
    bool empty() const { return begin() == nullptr; }
    bool contains(const Key key) const {
        const Key* first = begin();
        return first && *first == key;
    }
    bool Changed() const { return this->va->IsChanged(*this->ref); }
    static constexpr bool Replaced() noexcept { return false; }
    template <class OnInsert, class OnErase>
    void ForEachMembershipChange(OnInsert&& on_insert, OnErase&& on_erase) const {
        if (!Changed()) return;
        if (const Key* prev = KeyPtr(this->va->GetPrevValue(*this->ref))) on_erase(*prev);
        if (const Key* cur = begin()) on_insert(*cur);
    }
    template <class Fn>
    void ForEachAtStart(Fn&& fn) const {
        if (const Key* start = KeyPtr(Changed() ? this->va->GetPrevValue(*this->ref) : this->Current())) fn(*start);
    }
    template <class OnInsert, class OnErase>
    void ForEachChurned(OnInsert& on_insert, OnErase& on_erase) const {
        if (Changed()) Base::ForEachChurned(on_insert, on_erase);
    }

   private:
    static const Key* KeyPtr(const KeyT& key) {
        if constexpr (Base::kIsOptional) {
            return key ? &*key : nullptr;
        } else {
            return &key;
        }
    }
};

template <nacre::util::StrongIdType BlockKey, KeyContainer C>
struct BlocksView {
    using container_type = C;
    using block_key_type = BlockKey;
    using Key = typename C::value_type;

    const VarAccessor* va;
    const detail::VarRefArray<BlockKey, VarReadRef<C>>* refs;
    const TriggerList* triggers;
    std::uint32_t channel;
    BlockSlotCodec codec;

    using BlockView = ContainerKeysView<C>;

    auto Keys() const noexcept { return refs->GetKeys(); }
    std::size_t size() const noexcept { return refs->size(); }
    const C& Set(const BlockKey k) const { return va->GetValue((*refs)[k]); }
    BlockView Block(const BlockKey k) const { return {&Set(k)}; }
    ChangedKeys<BlockKey> ChangedBlocks() const noexcept { return ChangedKeys<BlockKey>(*triggers, channel); }

    template <class Fn>
    void ForEachCurrent(Fn& fn) const {
        for (const BlockKey k : Keys()) {
            for (const Key e : Set(k)) fn(codec.Encode(k.ToIndex(), e.ToIndex()), e);
        }
    }
    template <class OnInsert, class OnErase>
    void ForEachChurned(OnInsert& on_insert, OnErase& on_erase) const {
        for (const BlockKey k : ChangedBlocks()) {
            const std::size_t block = k.ToIndex();
            ForEachMembershipOp(
                Set(k).GetOperations(), [&](const Key e) { on_insert(codec.Encode(block, e.ToIndex()), e); },
                [&](const Key e) { on_erase(codec.Encode(block, e.ToIndex()), e); });
        }
    }
};

template <nacre::util::StrongIdType BlockKey, nacre::util::StrongIdType K, bool kOrdered = false>
struct ConstBlocksView {
    using block_key_type = BlockKey;
    using Key = K;
    using BlockStorage = std::conditional_t<kOrdered, ConstOrder<K>, std::vector<K>>;
    using BlockView = std::conditional_t<kOrdered, ContainerKeysView<ConstOrder<K>>, ConstKeysView<K>>;

    const nacre::util::IdVector<BlockKey, BlockStorage>* blocks;
    BlockSlotCodec codec;

    auto Keys() const noexcept { return blocks->GetKeys(); }
    std::size_t size() const noexcept { return blocks->size(); }
    BlockView Block(const BlockKey k) const { return {&(*blocks)[k]}; }
    static constexpr std::span<const BlockKey> ChangedBlocks() noexcept { return {}; }
    template <class Fn>
    void ForEachCurrent(Fn& fn) const {
        for (const BlockKey k : blocks->GetKeys()) {
            for (const Key e : (*blocks)[k]) fn(codec.Encode(k.ToIndex(), e.ToIndex()), e);
        }
    }
};

template <class KeyT, SelectShape Shape = SelectShape::Entry>
struct VarKeyRef {
    using View = std::conditional_t<Shape == SelectShape::Entry, EntryKeyView<KeyT>, EntryKeysView<KeyT>>;
    using Key = typename View::Key;
    static constexpr SelectShape kShape = Shape;
    static constexpr bool kIsVariable = true;

    VarReadRef<KeyT> ref;

    View MakeView(const VarAccessor& va) const noexcept { return {&va, &ref}; }
    template <class Fn>
    void ForEachOwnSlot(Fn& fn) const {
        fn(ref.GetVarId(), kNoInputSlot);
    }
};

template <KeyContainer C>
struct VarKeysRef {
    using View = ContainerKeysView<C>;
    using Key = typename C::value_type;
    static constexpr SelectShape kShape = SelectShape::One;
    static constexpr bool kIsVariable = true;

    VarReadRef<C> ref;

    View MakeView(const VarAccessor& va) const { return {&va.GetValue(ref)}; }
    template <class Fn>
    void ForEachOwnSlot(Fn& fn) const {
        fn(ref.GetVarId(), kNoInputSlot);
    }
};

template <class KeyT>
struct ConstKeyRef {
    static constexpr bool kIsOptional = nacre::util::IsOptionalV<KeyT>;
    using Key = typename EntryKeyOf<KeyT>::type;
    static constexpr SelectShape kShape = SelectShape::Entry;
    static constexpr bool kIsVariable = false;

    KeyT key;

    const KeyT& Current() const noexcept { return key; }
    const ConstKeyRef& MakeView(const VarAccessor&) const noexcept { return *this; }
    template <class Fn>
    void ForEachOwnSlot(Fn&) const noexcept {}
    template <class Fn>
    void ForEachDeclaredSlot(std::size_t, Fn& fn) const {
        ForEachCurrent(fn);
    }
    template <class Fn>
    void ForEachCurrent(Fn& fn) const {
        if constexpr (kIsOptional) {
            if (key) fn(static_cast<std::uint32_t>(key->ToIndex()), *key);
        } else {
            fn(static_cast<std::uint32_t>(key.ToIndex()), key);
        }
    }
};

template <nacre::util::StrongIdType K, bool kOrdered = false>
struct ConstKeysRef {
    using View = std::conditional_t<kOrdered, ContainerKeysView<ConstOrder<K>>, ConstKeysView<K>>;
    using Key = K;
    static constexpr SelectShape kShape = SelectShape::One;
    static constexpr bool kIsVariable = false;

    std::conditional_t<kOrdered, ConstOrder<K>, std::vector<K>> keys;

    View MakeView(const VarAccessor&) const noexcept { return {&keys}; }
    template <class Fn>
    void ForEachOwnSlot(Fn&) const noexcept {}
    template <class Fn>
    void ForEachDeclaredSlot(std::size_t, Fn& fn) const {
        for (const K k : keys) fn(static_cast<std::uint32_t>(k.ToIndex()), k);
    }
};

template <nacre::util::StrongIdType BlockKey, KeyContainer C>
struct BlockKeysRef {
    using View = BlocksView<BlockKey, C>;
    using Key = typename C::value_type;
    using block_key_type = BlockKey;
    static constexpr SelectShape kShape = SelectShape::Blocks;
    static constexpr bool kIsVariable = true;

    detail::VarRefArray<BlockKey, VarReadRef<C>> refs;
    std::uint32_t channel;
    BlockSlotCodec codec;

    auto GetKeys() const noexcept { return refs.GetKeys(); }

    View MakeView(const VarAccessor& va, const TriggerList& triggers) const noexcept {
        return {&va, &refs, &triggers, channel, codec};
    }
    template <class Fn>
    void ForEachOwnSlot(Fn& fn) const {
        for (const BlockKey k : refs.GetKeys()) {
            fn(refs[k].GetVarId(), InputSlot(channel, static_cast<std::uint32_t>(k.ToIndex())));
        }
    }
    template <class Fn>
    void ForEachDeclaredPosition(Fn& fn) const {
        for (const BlockKey k : refs.GetKeys()) fn(static_cast<std::uint32_t>(k.ToIndex()), k);
    }
};

template <nacre::util::StrongIdType BlockKey, nacre::util::StrongIdType K, bool kOrdered = false>
struct ConstBlockKeysRef {
    using View = ConstBlocksView<BlockKey, K, kOrdered>;
    using Key = K;
    using block_key_type = BlockKey;
    static constexpr SelectShape kShape = SelectShape::Blocks;
    static constexpr bool kIsVariable = false;

    nacre::util::IdVector<BlockKey, typename View::BlockStorage> blocks;
    BlockSlotCodec codec;

    auto GetKeys() const noexcept { return blocks.GetKeys(); }
    View MakeView(const VarAccessor&, const TriggerList&) const noexcept { return {&blocks, codec}; }
    template <class Fn>
    void ForEachOwnSlot(Fn&) const noexcept {}
    template <class Fn>
    void ForEachDeclaredSlot(std::size_t, Fn& fn) const {
        for (const BlockKey k : blocks.GetKeys()) {
            for (const K e : blocks[k]) fn(codec.Encode(k.ToIndex(), e.ToIndex()), e);
        }
    }
    template <class Fn>
    void ForEachDeclaredPosition(Fn& fn) const {
        for (const BlockKey k : blocks.GetKeys()) fn(static_cast<std::uint32_t>(k.ToIndex()), k);
    }
    template <class Fn>
    void ForEachDeclaredPositionKey(Fn& fn) const {
        for (const BlockKey k : blocks.GetKeys()) {
            for (const K e : blocks[k]) fn(codec.Encode(k.ToIndex(), e.ToIndex()), k, e);
        }
    }
};

template <IndexedExpr E>
typename E::value_type ConstKeyAt(const E& expr, const IndexKeyOfT<E> k) {
    static_assert(!IndexedLayout<E>::kHasVariableInput, "定数のキーの添字付きの式にだけ使える。");
    return ExprEvaluator<E, 0>::Eval(expr, ConstArrayReader<IndexKeyOfT<E>>{k}, CollectVarsByRef(expr));
}

template <IndexedExpr E, class Views>
struct IndexedKeyView {
    using Layout = IndexedLayout<E>;
    using Key = typename E::value_type;
    using IndexKey = typename Layout::Key;
    static constexpr bool kIsOptional = nacre::util::IsOptionalV<Key>;
    static constexpr bool kIsOrdered = false;
    static constexpr bool kIsIndexed = true;
    static constexpr std::uint32_t kChannelCount = Layout::kChannelCount;

    const E* expr;
    Views views;
    const VarAccessor* va;
    std::size_t size;

    nacre::util::KeyRange<IndexKey> GetKeys() const noexcept { return nacre::util::KeyRange<IndexKey>(size); }
    Key EvalCur(const IndexKey k) const { return Layout::EvalCur(*expr, *va, views, k); }
    Key EvalPrev(const IndexKey k) const { return Layout::EvalPrev(*expr, *va, views, k); }
    template <bool kPrev, class Fn>
    void ForEachElemVar(const IndexKey e, Fn& fn) const {
        Layout::template ForEachElemVar<kPrev>(views, e, fn);
    }
    template <class Fn>
    void ForEachChanged(Fn&& fn) const {
        for (const IndexKey k : Layout::ChangedKeys(views)) fn(k);
    }
    bool AnyScalarChanged() const { return Layout::AnyScalarChanged(*va, views); }

    template <class Fn>
    void ForEachCurrent(Fn& fn) const {
        for (const IndexKey k : GetKeys()) {
            Visit(EvalCur(k), [&](const auto key) { fn(static_cast<std::uint32_t>(k.ToIndex()), key); });
        }
    }
    template <class OnInsert, class OnErase, class OnRekey>
    void ForEachRekeyed(OnInsert& on_insert, OnErase& on_erase, OnRekey& on_rekey) const {
        auto churn = [&](const IndexKey k) {
            const Key prev = EvalPrev(k);
            const Key cur = EvalCur(k);
            if (prev == cur) return;
            const auto slot = static_cast<std::uint32_t>(k.ToIndex());
            if constexpr (kIsOptional) {
                if (prev && cur) {
                    on_rekey(slot, *prev, *cur);
                } else if (prev) {
                    on_erase(slot, *prev);
                } else {
                    on_insert(slot, *cur);
                }
            } else {
                on_rekey(slot, prev, cur);
            }
        };
        if (AnyScalarChanged()) [[unlikely]] {
            for (const IndexKey k : GetKeys()) churn(k);
        } else {
            for (const IndexKey k : Layout::ChangedKeys(views)) churn(k);
        }
    }

   private:
    template <class Fn>
    static void Visit(const Key& key, Fn&& fn) {
        if constexpr (kIsOptional) {
            if (key) fn(*key);
        } else {
            fn(key);
        }
    }
};

template <IndexedExpr E, class Refs>
struct IndexedKeyRef {
    using Layout = IndexedLayout<E>;
    using Key = typename EntryKeyOf<typename E::value_type>::type;
    using IndexKey = typename Layout::Key;
    static constexpr SelectShape kShape = SelectShape::Indexed;
    static constexpr bool kIsVariable = Layout::kHasVariableInput;

    E expr;
    Refs refs;
    std::uint32_t channel_base;
    std::size_t size;

    nacre::util::KeyRange<IndexKey> GetKeys() const noexcept { return nacre::util::KeyRange<IndexKey>(size); }
    auto MakeView(const VarAccessor& va, const TriggerList& triggers) const {
        auto views = Layout::BindLeaves(refs, va, triggers, channel_base);
        return IndexedKeyView<E, decltype(views)>{&expr, std::move(views), &va, size};
    }
    auto MakeView(VarAccessor& va, Subscriber& sub, const PropagationMode mode, const TriggerList& triggers) const
        requires Layout::kHasRewiringLeaf
    {
        auto views = Layout::BindLeaves(refs, va, sub, mode, triggers, channel_base);
        return IndexedKeyView<E, decltype(views)>{&expr, std::move(views), &va, size};
    }
    template <class Fn>
    void ForEachOwnSlot(Fn& fn) const {
        Layout::ForEachStaticSlot(refs, channel_base, fn);
    }
    template <class Fn>
    void ForEachRetainedSlot(Fn& fn) const {
        Layout::template ForEachStaticSlot<true>(refs, channel_base, fn);
    }
    typename E::value_type ConstKeyAt(const IndexKey k) const
        requires(!kIsVariable)
    {
        return detail::ConstKeyAt(expr, k);
    }
    template <class Fn>
    void ForEachDeclaredSlot(std::size_t, Fn& fn) const
        requires(!kIsVariable)
    {
        for (const IndexKey k : GetKeys()) {
            const auto slot = static_cast<std::uint32_t>(k.ToIndex());
            VisitKey(ConstKeyAt(k), [&](const Key key) { fn(slot, key); });
        }
    }
    template <class Fn>
    void ForEachDeclaredPositionKey(Fn& fn) const
        requires(!kIsVariable)
    {
        for (const IndexKey k : GetKeys()) {
            const auto slot = static_cast<std::uint32_t>(k.ToIndex());
            VisitKey(ConstKeyAt(k), [&](const Key key) { fn(slot, k, key); });
        }
    }
    template <class Fn>
    void ForEachDeclaredPosition(Fn& fn) const {
        for (const IndexKey k : GetKeys()) fn(static_cast<std::uint32_t>(k.ToIndex()), k);
    }
    template <class KeyRef, class Fn>
    void ForEachDeclaredSlot(const KeyRef& keys, const std::uint32_t base, Fn& fn) const {
        Layout::ForEachDeclaredSlot(refs, keys, base, fn);
    }
    void CollectScalarVars(std::vector<VarId>& out) const { Layout::CollectScalarVars(refs, out); }
    bool AnyScalarChanged(const VarAccessor& va) const { return Layout::AnyScalarChanged(va, refs); }
    bool AnyRewiringScalarChanged(const VarAccessor& va) const { return Layout::AnyRewiringScalarChanged(va, refs); }

    template <class Fn>
    static void VisitKey(const typename E::value_type& key, Fn&& fn) {
        if constexpr (nacre::util::IsOptionalV<typename E::value_type>) {
            if (key) fn(*key);
        } else {
            fn(key);
        }
    }
};

template <class KeyT>
struct VarKey {
    static constexpr bool kIsOptional = nacre::util::IsOptionalV<KeyT>;
    static constexpr bool kIsOrdered = false;
    using key_type = typename detail::EntryKeyOf<KeyT>::type;
    static constexpr SelectShape kShape = SelectShape::Entry;
    static constexpr bool kIsVariable = true;
    static constexpr std::uint32_t kChannelCount = 0;
    static constexpr bool kHasRewiringLeaf = false;
    static constexpr std::array<bool, kChannelCount> RewiringKeyChannels() { return {}; }

    Var<KeyT> var;

    auto StaticInputs() const { return std::tie(var); }
    void AppendIdentity(detail::IdentityRecord& record) const { detail::AppendVarStructure(record, var); }
    void Intern(Model&) {}
    void CheckConstants(const ConstCheck&) const noexcept {}
    template <class MakeRef>
    detail::VarKeyRef<KeyT> ToRef(const MakeRef& make_ref, std::uint32_t, std::size_t) const {
        return {make_ref(var)};
    }
};

template <class KeyT>
struct EntryKeys {
    static constexpr bool kIsOptional = false;
    static constexpr bool kIsOrdered = false;
    using key_type = typename detail::EntryKeyOf<KeyT>::type;
    static constexpr SelectShape kShape = SelectShape::One;
    static constexpr bool kIsVariable = true;
    static constexpr std::uint32_t kChannelCount = 0;
    static constexpr bool kHasRewiringLeaf = false;
    static constexpr std::array<bool, kChannelCount> RewiringKeyChannels() { return {}; }

    Var<KeyT> var;

    auto StaticInputs() const { return std::tie(var); }
    void AppendIdentity(detail::IdentityRecord& record) const {
        detail::AppendVarStructure(record, var);
        record.AddString("entry");
    }
    void Intern(Model&) {}
    void CheckConstants(const ConstCheck&) const noexcept {}
    template <class MakeRef>
    detail::VarKeyRef<KeyT, SelectShape::One> ToRef(const MakeRef& make_ref, std::uint32_t, std::size_t) const {
        return {make_ref(var)};
    }
};

template <class KeyT>
struct ConstKey {
    static constexpr bool kIsOptional = nacre::util::IsOptionalV<KeyT>;
    static constexpr bool kIsOrdered = false;
    using key_type = typename detail::EntryKeyOf<KeyT>::type;
    static constexpr SelectShape kShape = SelectShape::Entry;
    static constexpr bool kIsVariable = false;
    static constexpr std::uint32_t kChannelCount = 0;
    static constexpr bool kHasRewiringLeaf = false;
    static constexpr std::array<bool, kChannelCount> RewiringKeyChannels() { return {}; }

    KeyT key;

    std::tuple<> StaticInputs() const { return {}; }
    void AppendIdentity(detail::IdentityRecord& record) const { record.AddValue(key); }
    void Intern(Model&) {}
    void CheckConstants(const ConstCheck&) const noexcept {}
    template <class Fn>
    void ForEachConstKey(Fn& fn) const {
        if constexpr (kIsOptional) {
            if (key) fn(*key);
        } else {
            fn(key);
        }
    }
    template <class MakeRef>
    detail::ConstKeyRef<KeyT> ToRef(const MakeRef&, std::uint32_t, const std::size_t table_size) const {
        if constexpr (kIsOptional) {
            if (key) nacre::util::CheckInvalid(*key, table_size);
        } else {
            nacre::util::CheckInvalid(key, table_size);
        }
        return {key};
    }
};

template <KeyContainer C>
struct VarKeys {
    static constexpr bool kIsOptional = false;
    static constexpr bool kIsOrdered = OrderedContainer<C>;
    using key_type = typename C::value_type;
    using container_type = C;
    static constexpr SelectShape kShape = SelectShape::One;
    static constexpr bool kIsVariable = true;
    static constexpr std::uint32_t kChannelCount = 0;
    static constexpr bool kHasRewiringLeaf = false;
    static constexpr std::array<bool, kChannelCount> RewiringKeyChannels() { return {}; }

    Var<C> var;

    const Var<C>& CountSource() const noexcept { return var; }
    bool operator==(const VarKeys& other) const noexcept { return var.GetVarId() == other.var.GetVarId(); }
    auto StaticInputs() const { return std::tie(var); }
    void AppendIdentity(detail::IdentityRecord& record) const { detail::AppendVarStructure(record, var); }
    void Intern(Model&) {}
    void CheckConstants(const ConstCheck&) const noexcept {}
    template <class MakeRef>
    detail::VarKeysRef<C> ToRef(const MakeRef& make_ref, std::uint32_t, std::size_t) const {
        return {make_ref(var)};
    }
};

inline void AppendOrderedConstKeysTag(IdentityRecord& record) { record.AddString("ordered_const_keys"); }

template <nacre::util::StrongIdType Key, bool kOrdered = false>
struct ConstKeys {
    static constexpr bool kIsOptional = false;
    static constexpr bool kIsOrdered = kOrdered;
    using key_type = Key;
    static constexpr SelectShape kShape = SelectShape::One;
    static constexpr bool kIsVariable = false;
    static constexpr std::uint32_t kChannelCount = 0;
    static constexpr bool kHasRewiringLeaf = false;
    static constexpr std::array<bool, kChannelCount> RewiringKeyChannels() { return {}; }

    std::vector<Key> keys;

    ConstKeys(std::vector<Key> keys_, const Issuer issuer) : keys(std::move(keys_)), issuer_(issuer) {
        detail::NormalizeConstKeys<kOrdered>(keys);
    }

    std::int64_t CountSource() const noexcept { return static_cast<std::int64_t>(keys.size()); }
    bool CoversAll(const std::size_t size) const noexcept
        requires(!kOrdered)
    {
        return !keys.empty() && keys.size() == size && keys.back().ToIndex() < size;
    }
    ConstKeys<Key> Unordered() const
        requires kOrdered
    {
        return ConstKeys<Key>(keys, issuer_);
    }
    Issuer GetIssuer() const noexcept { return issuer_; }
    bool operator==(const ConstKeys& other) const noexcept { return keys == other.keys; }
    std::tuple<> StaticInputs() const { return {}; }
    void AppendIdentity(detail::IdentityRecord& record) const {
        if constexpr (kOrdered) detail::AppendOrderedConstKeysTag(record);
        record.AddValue(keys);
    }
    void Intern(Model& model) const { CheckConstants(ConstCheck{model.GetModelId()}); }
    void CheckConstants(const ConstCheck& check) const {
        check.Issued(issuer_, "Select の定数のキー集合", IssuedKind::KeySet);
    }
    template <class Fn>
    void ForEachConstKey(Fn& fn) const {
        for (const Key k : keys) fn(k);
    }
    template <class MakeRef>
    detail::ConstKeysRef<Key, kOrdered> ToRef(const MakeRef&, std::uint32_t, const std::size_t table_size) const {
        for (const Key k : keys) nacre::util::CheckInvalid(k, table_size);
        if constexpr (kOrdered) {
            return {ConstOrder<Key>(table_size, keys)};
        } else {
            return {keys};
        }
    }

   private:
    Issuer issuer_;
};

template <nacre::util::StrongIdType BlockKey, KeyContainer C>
struct BlockKeys {
    static constexpr bool kIsOptional = false;
    static constexpr bool kIsOrdered = OrderedContainer<C>;
    using key_type = typename C::value_type;
    using container_type = C;
    using block_key_type = BlockKey;
    static constexpr SelectShape kShape = SelectShape::Blocks;
    static constexpr bool kIsVariable = true;
    static constexpr std::uint32_t kChannelCount = 1;
    static constexpr bool kHasRewiringLeaf = false;
    static constexpr std::array<bool, kChannelCount> RewiringKeyChannels() { return {}; }

    nacre::util::IdVector<BlockKey, Var<C>> vars;

    std::size_t Count() const noexcept { return vars.size(); }
    const nacre::util::IdVector<BlockKey, Var<C>>& CountSource() const noexcept { return vars; }
    bool operator==(const BlockKeys& other) const noexcept {
        if (vars.size() != other.vars.size()) return false;
        for (const BlockKey k : vars.GetKeys()) {
            if (vars[k].GetVarId() != other.vars[k].GetVarId()) return false;
        }
        return true;
    }
    auto StaticInputs() const { return std::tie(vars); }
    void AppendIdentity(detail::IdentityRecord& record) const {
        record.AddValueType<BlockKey>();
        detail::AppendVarStructure(record, vars);
    }
    void Intern(Model&) {}
    void CheckConstants(const ConstCheck&) const noexcept {}
    template <class MakeRef>
    detail::BlockKeysRef<BlockKey, C> ToRef(const MakeRef& make_ref, const std::uint32_t channel,
                                            const std::size_t table_size) const {
        return {make_ref(vars), channel, detail::MakeBlockSlotCodec(table_size)};
    }
};

template <nacre::util::StrongIdType BlockKey, nacre::util::StrongIdType Key, bool kOrdered = false>
struct ConstBlockKeys {
    static constexpr bool kIsOptional = false;
    static constexpr bool kIsOrdered = kOrdered;
    using key_type = Key;
    using block_key_type = BlockKey;
    static constexpr SelectShape kShape = SelectShape::Blocks;
    static constexpr bool kIsVariable = false;
    static constexpr std::uint32_t kChannelCount = 0;
    static constexpr bool kHasRewiringLeaf = false;
    static constexpr std::array<bool, kChannelCount> RewiringKeyChannels() { return {}; }

    nacre::util::IdVector<BlockKey, std::vector<Key>> blocks;

    ConstBlockKeys(nacre::util::IdVector<BlockKey, std::vector<Key>> blocks_, const Issuer issuer)
        : blocks(std::move(blocks_)), issuer_(issuer) {
        for (const BlockKey k : blocks.GetKeys()) detail::NormalizeConstKeys<kOrdered>(blocks[k]);
    }
    ConstBlockKeys<BlockKey, Key> Unordered() const
        requires kOrdered
    {
        return ConstBlockKeys<BlockKey, Key>(blocks, issuer_);
    }
    Issuer GetIssuer() const noexcept { return issuer_; }

    std::size_t Count() const noexcept { return blocks.size(); }
    nacre::util::IdVector<BlockKey, std::int64_t> CountSource() const {
        nacre::util::IdVector<BlockKey, std::int64_t> counts;
        counts.reserve(blocks.size());
        for (const auto& block : blocks) counts.push_back(static_cast<std::int64_t>(block.size()));
        return counts;
    }
    bool operator==(const ConstBlockKeys& other) const noexcept { return blocks == other.blocks; }
    std::tuple<> StaticInputs() const { return {}; }
    void AppendIdentity(detail::IdentityRecord& record) const {
        if constexpr (kOrdered) detail::AppendOrderedConstKeysTag(record);
        record.AddValueType<BlockKey>();
        record.AddValue(blocks);
    }
    void Intern(Model& model) const { CheckConstants(ConstCheck{model.GetModelId()}); }
    void CheckConstants(const ConstCheck& check) const {
        check.Issued(issuer_, "Select の定数のキー集合の配列", IssuedKind::Array);
    }
    template <class Fn>
    void ForEachConstKey(Fn& fn) const {
        for (const BlockKey k : blocks.GetKeys()) {
            for (const Key e : blocks[k]) fn(e);
        }
    }
    template <class Fn>
    void ForEachConstPositionKey(Fn& fn) const {
        for (const BlockKey k : blocks.GetKeys()) {
            for (const Key e : blocks[k]) fn(k, e);
        }
    }
    template <class MakeRef>
    detail::ConstBlockKeysRef<BlockKey, Key, kOrdered> ToRef(const MakeRef&, std::uint32_t,
                                                             const std::size_t table_size) const {
        for (const BlockKey k : blocks.GetKeys()) {
            for (const Key e : blocks[k]) nacre::util::CheckInvalid(e, table_size);
        }
        const detail::BlockSlotCodec codec = detail::MakeBlockSlotCodec(table_size);
        if constexpr (kOrdered) {
            nacre::util::IdVector<BlockKey, ConstOrder<Key>> orders;
            orders.reserve(blocks.size());
            for (const auto& block : blocks) orders.push_back(ConstOrder<Key>(table_size, block));
            return {std::move(orders), codec};
        } else {
            return {blocks, codec};
        }
    }

   private:
    Issuer issuer_;
};

template <IndexedExpr E>
struct IndexedKey {
    using Layout = detail::IndexedLayout<E>;
    using key_type = typename detail::EntryKeyOf<typename E::value_type>::type;
    static_assert(nacre::util::StrongIdType<key_type>,
                  "Select のキーの添字付きの式の値型は表のキー型 (StrongId) またはその optional でなければ"
                  "なりません。");
    static constexpr bool kIsOptional = nacre::util::IsOptionalV<typename E::value_type>;
    static constexpr bool kIsOrdered = false;
    using index_key_type = typename Layout::Key;
    static constexpr SelectShape kShape = SelectShape::Indexed;
    static constexpr bool kIsVariable = Layout::kHasVariableInput;
    static constexpr std::uint32_t kChannelCount = Layout::kChannelCount;
    static constexpr bool kHasRewiringLeaf = Layout::kHasRewiringLeaf;
    static constexpr auto RewiringKeyChannels() { return Layout::RewiringKeyChannels(); }

    E expr;
    std::string shape;
    std::size_t size;

    explicit IndexedKey(E expr_) : expr(std::move(expr_)), size(detail::ArraySize(expr)) {}

    std::size_t Count() const noexcept { return size; }
    auto StaticInputs() const { return detail::CollectVars(expr); }
    void AppendIdentity(detail::IdentityRecord& record) const {
        RequireBound();
        record.AddValueType<index_key_type>();
        std::apply([&](const auto&... leaf) { (detail::AppendInputIdentity(record, leaf), ...); },
                   detail::CollectVars(expr));
        record.AddString(shape);
    }
    void Intern(Model& model) {
        if (!shape.empty()) return;
        detail::InternConstants(model, expr);
        detail::ExprToString(expr, shape, detail::IndexedShapeResolver{model});
    }
    void CheckConstants(const ConstCheck& check) const { check.Expr(expr); }
    typename E::value_type ConstKeyAt(const index_key_type k) const
        requires(!kIsVariable)
    {
        return detail::ConstKeyAt(expr, k);
    }
    template <class ModelT>
    typename E::value_type ReadKeyAt(const ModelT& model, const index_key_type k) const {
        return detail::ReadIndexedExprAt(model, expr, k);
    }
    template <class Fn>
    void ForEachConstKey(Fn& fn) const
        requires(!kIsVariable)
    {
        for (const index_key_type k : nacre::util::KeyRange<index_key_type>(size)) VisitKey(ConstKeyAt(k), fn);
    }
    template <class Fn>
    void ForEachConstPositionKey(Fn& fn) const
        requires(!kIsVariable)
    {
        for (const index_key_type k : nacre::util::KeyRange<index_key_type>(size)) {
            VisitKey(ConstKeyAt(k), [&](const key_type key) { fn(k, key); });
        }
    }
    template <class Fn>
    static void VisitKey(const typename E::value_type& key, Fn&& fn) {
        if constexpr (kIsOptional) {
            if (key) fn(*key);
        } else {
            fn(key);
        }
    }
    template <class MakeRef>
    auto ToRef(const MakeRef& make_ref, const std::uint32_t channel_base, std::size_t) const {
        RequireBound();
        auto refs = Layout::MakeRefs(expr, make_ref, channel_base);
        return detail::IndexedKeyRef<E, decltype(refs)>{expr, std::move(refs), channel_base, size};
    }

   private:
    void RequireBound() const {
        if (shape.empty()) [[unlikely]] {
            throw nacre::util::Exception("キーの添字付きの式の Select が登録前に束縛されていません。");
        }
    }
};
}  // namespace nacre::cbls::detail

#endif  // NACRE_CBLS_DETAIL_SELECT_KEYS_H
