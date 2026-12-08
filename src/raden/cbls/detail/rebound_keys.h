#ifndef RADEN_CBLS_DETAIL_REBOUND_KEYS_H
#define RADEN_CBLS_DETAIL_REBOUND_KEYS_H

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

#include "raden/cbls/definition.h"
#include "raden/cbls/detail/invariant_key.h"
#include "raden/cbls/detail/select_keys.h"
#include "raden/cbls/detail/select_ref.h"
#include "raden/cbls/detail/select_shape.h"
#include "raden/cbls/detail/select_tables.h"
#include "raden/cbls/input_descriptor.h"
#include "raden/cbls/input_slot.h"
#include "raden/cbls/model.h"
#include "raden/cbls/ordered_container.h"
#include "raden/cbls/ordered_op.h"
#include "raden/cbls/subscription_manager.h"
#include "raden/cbls/trigger_list.h"
#include "raden/cbls/var_accessor.h"
#include "raden/cbls/var_ref.h"
#include "raden/util/strong_id.h"
#include "raden/util/traits.h"

namespace raden::cbls::detail {
template <class S>
struct SelectionInputTraits;

template <KeyContainer C>
const C& EmptyContainer() {
    static const C empty{};
    return empty;
}

template <KeyContainer C>
struct ReboundKeysView {
    using container_type = C;
    using Key = typename C::value_type;
    using value_type = Key;
    static constexpr bool kIsOrdered = OrderedContainer<C>;

    const C* cur;
    const C* start;

    auto begin() const { return cur->begin(); }
    auto end() const { return cur->end(); }
    std::size_t size() const { return cur->size(); }
    bool empty() const { return cur->empty(); }
    bool contains(const Key key) const { return cur->contains(key); }
    bool Replaced() const noexcept { return cur != start; }
    bool Changed() const { return Replaced() || Current().Changed(); }

    template <class OnInsert, class OnErase>
    void ForEachMembershipChange(OnInsert&& on_insert, OnErase&& on_erase) const {
        if (Replaced()) {
            ForEachMemberAtStart(*start, on_erase);
            for (const Key key : *cur) on_insert(key);
            return;
        }
        Current().ForEachMembershipChange(on_insert, on_erase);
    }
    template <class Fn>
    void ForEachAtStart(Fn&& fn) const {
        ForEachMemberAtStart(*start, fn);
    }

    std::size_t GetPosition(const Key key) const
        requires kIsOrdered
    {
        return cur->GetPosition(key);
    }
    void CollectOrderTouched(std::vector<Key>& out) const
        requires kIsOrdered
    {
        if (Replaced()) {
            ForEachMemberAtStart(*start, [&out](const Key key) { out.push_back(key); });
            for (const Key key : *cur) out.push_back(key);
            return;
        }
        Current().CollectOrderTouched(out);
    }
    AffectedIndexRange OrderAffectedRange() const
        requires kIsOrdered
    {
        if (Replaced()) {
            constexpr AffectedIndexRange kNoIndexAffected{std::numeric_limits<std::size_t>::max(), 0};
            if (cur->empty()) return kNoIndexAffected;
            return {0, cur->size() - 1};
        }
        return Current().OrderAffectedRange();
    }
    std::optional<Key> Front() const
        requires requires(const C c) { c.front(); }
    {
        return Current().Front();
    }
    std::optional<Key> Back() const
        requires requires(const C c) { c.back(); }
    {
        return Current().Back();
    }
    Key At(const std::size_t i) const
        requires kIsOrdered
    {
        return Current().At(i);
    }
    auto IteratorAt(const std::size_t i) const
        requires requires { cur->IteratorAt(i); }
    {
        return cur->IteratorAt(i);
    }
    std::size_t Rank(const Key key) const
        requires requires { cur->Rank(key); }
    {
        return cur->Rank(key);
    }
    std::size_t SizeAtStart() const
        requires kIsOrdered
    {
        return SizeAtStartOf(*start);
    }
    bool OrderTouched() const
        requires kIsOrdered
    {
        return Replaced() || Current().OrderTouched();
    }

    template <class Fn>
    void ForEachCurrent(Fn& fn) const {
        for (const Key k : *cur) fn(static_cast<std::uint32_t>(k.ToIndex()), k);
    }
    template <class OnInsert, class OnErase>
    void ForEachChurned(OnInsert& on_insert, OnErase& on_erase) const {
        ForEachMembershipChange([&](const Key k) { on_insert(static_cast<std::uint32_t>(k.ToIndex()), k); },
                                [&](const Key k) { on_erase(static_cast<std::uint32_t>(k.ToIndex()), k); });
    }

   private:
    ContainerKeysView<C> Current() const noexcept { return {cur}; }
};

template <KeyContainer C>
const C* ContainerAt(const VarAccessor& va, const VarReadRef<C>& ref) {
    return &va.GetValue(ref);
}
template <KeyContainer C>
const C* ContainerAt(const VarAccessor& va, const OptionalVarRef<C>& ref) {
    return ref.ref ? &va.GetValue(*ref.ref) : &EmptyContainer<C>();
}

enum class KeyTime { Current, Start };

template <KeyContainer C, class Row, class KeyT>
const C* ContainerOfKey(const VarAccessor& va, const Row& row, const KeyT& key, const KeyTime time) {
    if constexpr (raden::util::IsOptionalV<KeyT>) {
        if (!key) return &EmptyContainer<C>();
        return ContainerOfKey<C>(va, row, *key, time);
    } else if constexpr (Row::kSwitchesRows) {
        return time == KeyTime::Start ? ContainerAt(va, row.PrevRef(key)) : ContainerAt(va, row(key));
    } else {
        return ContainerAt(va, row(key));
    }
}

template <raden::util::StrongIdType BlockKey, KeyContainer C, class Lookup, class KeysT>
struct ReboundBlocksView {
    using container_type = C;
    using block_key_type = BlockKey;
    using Key = typename C::value_type;
    using BlockView = ReboundKeysView<C>;
    static constexpr bool kKeysVary = true;

    const VarAccessor* va;
    Lookup lookup;
    KeysT keys;
    const TriggerList* triggers;
    std::uint32_t channel;
    std::uint32_t channel_count;
    BlockSlotCodec codec;
    std::size_t count;
    bool full_propagation;

    auto Keys() const noexcept { return raden::util::KeyRange<BlockKey>(count); }
    std::size_t size() const noexcept { return count; }
    BlockView Block(const BlockKey k) const {
        decltype(auto) row = BlockRowOf(k);
        const C* cur = ContainerOfKey<C>(*va, row, keys.EvalCur(k), KeyTime::Current);
        if (full_propagation) return {cur, cur};
        return {cur, ContainerOfKey<C>(*va, row, keys.EvalPrev(k), KeyTime::Start)};
    }
    bool AnyScalarChanged() const { return keys.AnyScalarChanged() || lookup.AnyScalarChanged(*va); }
    std::vector<BlockKey> ChangedBlocks() const {
        std::vector<BlockKey> out;
        if (AnyScalarChanged()) [[unlikely]] {
            out.reserve(count);
            for (const BlockKey k : Keys()) out.push_back(k);
            return out;
        }
        for (const InputSlot slot : *triggers) {
            if (!InChannelBand(slot, channel, channel_count) || slot.Index() >= count) continue;
            out.push_back(BlockKey::FromIndex(slot.Index()));
        }
        std::sort(out.begin(), out.end());
        out.erase(std::unique(out.begin(), out.end()), out.end());
        return out;
    }

    template <class Fn>
    void ForEachCurrent(Fn& fn) const {
        for (const BlockKey k : Keys()) {
            for (const Key e : *Block(k).cur) fn(codec.Encode(k.ToIndex(), e.ToIndex()), e);
        }
    }
    template <class OnInsert, class OnErase>
    void ForEachChurned(OnInsert& on_insert, OnErase& on_erase) const {
        for (const BlockKey k : ChangedBlocks()) {
            const std::size_t block = k.ToIndex();
            Block(k).ForEachMembershipChange([&](const Key e) { on_insert(codec.Encode(block, e.ToIndex()), e); },
                                             [&](const Key e) { on_erase(codec.Encode(block, e.ToIndex()), e); });
        }
    }

   private:
    decltype(auto) BlockRowOf(const BlockKey k) const {
        if constexpr (Lookup::kBlockRowsVary) {
            return lookup.ForBlock(k);
        } else {
            return (lookup);
        }
    }
};

template <class InnerRef, KeyContainer C, SelectShape Shape, class BlockKey>
struct SelectedKeysRef {
    using Key = typename C::value_type;
    using block_key_type = BlockKey;
    static constexpr SelectShape kShape = Shape;
    static constexpr bool kIsVariable = true;

    InnerRef inner;
    std::uint32_t channel;
    std::uint32_t channel_count;
    BlockSlotCodec codec;
    std::size_t count;

    auto GetKeys() const noexcept { return raden::util::KeyRange<BlockKey>(count); }

    auto MakeView(VarAccessor& va, Subscriber& sub, const PropagationMode mode, const TriggerList& triggers) const {
        const bool full_propagation = mode == PropagationMode::Full;
        if constexpr (Shape == SelectShape::One) {
            BindInnerEntry(va, sub, mode, triggers);
            const auto key_view = inner.keys.MakeView(va);
            const auto lookup = inner.table.Lookup(va, &triggers);
            const C* cur = ContainerOfKey<C>(va, lookup, key_view.Current(), KeyTime::Current);
            if (full_propagation) return ReboundKeysView<C>{cur, cur};
            const auto start_key = key_view.Changed() ? key_view.Previous() : key_view.Current();
            return ReboundKeysView<C>{cur, ContainerOfKey<C>(va, lookup, start_key, KeyTime::Start)};
        } else {
            auto bound = inner.Bind(va, sub, mode, triggers);
            return ReboundBlocksView<BlockKey, C, decltype(bound.table), decltype(bound.keys)>{
                &va,   std::move(bound.table), std::move(bound.keys), &triggers, channel, channel_count, codec,
                count, full_propagation};
        }
    }
    template <class Fn>
    void ForEachRetainedSlot(Fn&) const noexcept {}

   private:
    void BindInnerEntry(VarAccessor& va, Subscriber& sub, const PropagationMode mode,
                        const TriggerList& triggers) const {
        if constexpr (requires { inner.Bind(va, sub, mode, triggers); }) {
            static_cast<void>(inner.Bind(va, sub, mode, triggers));
        } else {
            static_cast<void>(inner.Bind(va, sub, mode));
        }
    }
};

template <class Inner, SelectShape InnerShape = Inner::kShape>
struct SelectedKeysTypes {
    using block_key_type = void;
};
template <class Inner>
struct SelectedKeysTypes<Inner, SelectShape::Indexed> {
    using block_key_type = typename Inner::index_key_type;
};

template <class Inner>
struct SelectedKeys : SelectedKeysTypes<Inner> {
    using container_type = raden::util::UnwrapOptionalT<typename Inner::value_type>;
    using key_type = typename container_type::value_type;
    static constexpr SelectShape kShape = Inner::kShape == SelectShape::Entry ? SelectShape::One : SelectShape::Blocks;
    static constexpr bool kIsOptional = false;
    static constexpr bool kIsVariable = true;
    static constexpr bool kIsOrdered = OrderedContainer<container_type>;
    static constexpr bool kHasRewiringLeaf = true;
    static constexpr std::uint32_t kChannelCount = SelectionInputTraits<Inner>::kChannelCount;
    static constexpr std::array<bool, kChannelCount> RewiringKeyChannels() {
        return FilledChannels<kChannelCount>(true);
    }

    Inner inner;

    std::size_t Count() const noexcept
        requires(kShape == SelectShape::Blocks)
    {
        return inner.keys.Count();
    }
    auto StaticInputs() const { return SelectionInputTraits<Inner>::StaticInputs(inner); }
    void AppendIdentity(IdentityRecord& record) const {
        record.AddString("rebound_keys");
        SelectionInputTraits<Inner>::AppendIdentity(record, inner);
    }
    void Intern(Model& model) { inner = SelectionInputTraits<Inner>::Intern(model, std::move(inner)); }
    void CheckConstants(const ConstCheck& check) const {
        inner.table.CheckConstants(check);
        inner.keys.CheckConstants(check);
    }
    template <class MakeRef>
    auto ToRef(const MakeRef& make_ref, const std::uint32_t channel, const std::size_t table_size) const {
        auto inner_ref = SelectionInputTraits<Inner>::ToRef(inner, make_ref, channel);
        using Ref = SelectedKeysRef<decltype(inner_ref), container_type, kShape,
                                    typename SelectedKeysTypes<Inner>::block_key_type>;
        std::size_t count = 1;
        if constexpr (kShape == SelectShape::Blocks) count = inner.keys.Count();
        return Ref{std::move(inner_ref), channel, kChannelCount, MakeBlockSlotCodec(table_size), count};
    }
};
}  // namespace raden::cbls::detail

#endif  // RADEN_CBLS_DETAIL_REBOUND_KEYS_H
