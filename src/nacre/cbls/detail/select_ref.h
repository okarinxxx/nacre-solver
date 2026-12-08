#ifndef NACRE_CBLS_DETAIL_SELECT_REF_H
#define NACRE_CBLS_DETAIL_SELECT_REF_H

#include <algorithm>
#include <array>
#include <boost/unordered/unordered_flat_set.hpp>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/cbls/definition.h"
#include "nacre/cbls/detail/select_shape.h"
#include "nacre/cbls/input_slot.h"
#include "nacre/cbls/membership_op.h"
#include "nacre/cbls/subscription_manager.h"
#include "nacre/cbls/trigger_list.h"
#include "nacre/cbls/var.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/func.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/traits.h"

namespace nacre::cbls::detail {
template <class S>
concept SelectionSource = requires(const S s) {
    s.begin();
    s.end();
    { s.size() } -> std::convertible_to<std::size_t>;
};

template <class S>
concept ChurnedSelectionSource = SelectionSource<S> && requires(const S s, std::vector<std::size_t>& churned) {
    s.ForEachChurned([](const auto&, const auto&) {}, [](const auto&, const auto&) {});
    s.ForEachNetChurned(churned, [](const auto&, const auto&) {}, [](const auto&, const auto&) {});
    s.ForEachWritten([](const auto&, const auto&) {});
    { s.SelectionChanged() } -> std::convertible_to<bool>;
};

template <class Source>
concept OrderedKeySource = requires(const Source& s) { s.keys; } &&
                           std::remove_cvref_t<decltype(std::declval<const Source&>().keys)>::kIsOrdered;

template <class L>
concept SelectionLookup = requires(const L l, const VarAccessor& va) {
    typename L::value_type;
    { L::kElemChannelCount } -> std::convertible_to<std::uint32_t>;
    { L::kPositional } -> std::convertible_to<bool>;
    { L::kSwitchesRows } -> std::convertible_to<bool>;
    { L::kBlockRowsVary } -> std::convertible_to<bool>;
    { l.AnyScalarChanged(va) } -> std::convertible_to<bool>;
};

template <class L, class Key>
concept KeyedLookup =
    SelectionLookup<L> && !L::kPositional && requires(const L l, const VarAccessor& va, const Key key) {
        l(key);
        l.Cur(va, key);
        l.Prev(va, key);
    } && (L::kElemChannelCount == 0 || requires(const L l, const VarAccessor& va, const Key key) {
        l.WrittenPrev(va, key);
        l.WrittenCur(va, key);
    }) && (!L::kSwitchesRows || requires(const L l, const Key key) {
        l.PrevRef(key);
        { l.RowsSwitched() } -> std::convertible_to<bool>;
    });

struct ElemSlots {};
struct BlockSlots {
    std::span<const std::uint32_t> written;
};

template <class Lookup, KeysView View, class Slots = ElemSlots>
    requires KeyedLookup<Lookup, typename View::Key>
struct KeyedSource {
    using Key = typename View::Key;
    using Ref = std::invoke_result_t<const Lookup&, Key>;
    using KeyIterator = decltype(std::declval<const View&>().begin());
    static constexpr std::uint32_t kElemChannelCount = Lookup::kElemChannelCount;
    static constexpr bool kSwitchesRows = Lookup::kSwitchesRows;

    Lookup lookup;
    View keys;
    const TriggerList* triggers = nullptr;
    std::uint32_t channel_base = 0;
    std::size_t table_size = 0;
    Slots slots{};

    struct Iterator {
        KeyIterator it;
        Lookup lookup;

        std::pair<Key, Ref> operator*() const { return {*it, lookup(*it)}; }
        Iterator& operator++() {
            ++it;
            return *this;
        }
        bool operator==(const Iterator& other) const { return it == other.it; }
    };

    Iterator begin() const { return {keys.begin(), lookup}; }
    Iterator end() const { return {keys.end(), lookup}; }
    std::size_t size() const { return keys.size(); }
    bool empty() const { return keys.empty(); }
    bool contains(const Key key) const { return keys.contains(key); }

    Ref operator[](const Key key) const {
        if constexpr (nacre::kIsDebug) {
            if (!keys.contains(key)) [[unlikely]] {
                throw nacre::util::Exception("選択に含まれないキーです。key = " + nacre::util::ToString(key));
            }
        }
        return lookup(key);
    }

    template <class OnInsert, class OnErase>
    void ForEachChurned(OnInsert&& on_insert, OnErase&& on_erase) const {
        keys.ForEachMembershipChange([&](const Key key) { on_insert(key, lookup(key)); },
                                     [&](const Key key) { on_erase(key, lookup(key)); });
    }
    template <class OnInsert, class OnErase>
    void ForEachReplaced(OnInsert&& on_insert, OnErase&& on_erase) const {
        keys.ForEachAtStart([&](const Key key) { on_erase(key, StartRef(key)); });
        for (const Key key : keys) on_insert(key, lookup(key));
    }
    bool RowsReplaced() const noexcept {
        if constexpr (kSwitchesRows) {
            return lookup.RowsSwitched();
        } else {
            return false;
        }
    }
    bool Replaced() const noexcept { return RowsReplaced() || keys.Replaced(); }
    bool SelectionChanged() const noexcept { return Replaced() || keys.Changed(); }
    template <class OnEnter, class OnLeave>
    void ForEachNetChurned(std::vector<std::size_t>& churned, OnEnter&& on_enter, OnLeave&& on_leave) const {
        if (Replaced()) {
            ForEachReplaced(on_enter, on_leave);
            return;
        }
        if (!keys.Changed()) return;
        churned.clear();
        const auto collect = [&churned](const Key key) { churned.push_back(key.ToIndex()); };
        keys.ForEachMembershipChange(collect, collect);
        std::sort(churned.begin(), churned.end());
        for (std::size_t i = 0; i < churned.size();) {
            const std::size_t index = churned[i];
            const std::size_t run_begin = i;
            while (i < churned.size() && churned[i] == index) ++i;
            const bool membership_unchanged_overall = (i - run_begin) % 2 == 0;
            if (membership_unchanged_overall) continue;
            const Key key = Key::FromIndex(index);
            if (keys.contains(key)) {
                on_enter(key, lookup(key));
            } else {
                on_leave(key, lookup(key));
            }
        }
    }
    template <class Fn>
    void ForEachWritten(Fn&& fn) const {
        if (Replaced()) return;
        for (const Key key : TriggeredKeys(0, kElemChannelCount)) {
            if (keys.contains(key)) fn(key, lookup(key));
        }
    }
    bool AnyScalarChanged(const VarAccessor& va) const { return lookup.AnyScalarChanged(va) || keys.Replaced(); }

    auto TriggeredKeys(const std::uint32_t offset, const std::uint32_t count) const {
        if constexpr (std::is_same_v<Slots, ElemSlots>) {
            if constexpr (kElemChannelCount == 0) {
                return DistinctIndices<Key, InputSlot>{};
            } else {
                return triggers->template DistinctIndicesIn<Key>(channel_base + offset, count, table_size);
            }
        } else {
            if constexpr (kElemChannelCount == 0) {
                return DistinctIndices<Key, std::uint32_t>{};
            } else {
                return triggers->template DistinctIndicesOf<Key>(slots.written, count, table_size);
            }
        }
    }

   private:
    Ref StartRef(const Key key) const {
        if constexpr (kSwitchesRows) {
            return lookup.PrevRef(key);
        } else {
            return lookup(key);
        }
    }
};

template <class BlocksT>
inline constexpr bool BlocksKeysVaryV = false;
template <class BlocksT>
    requires requires { BlocksT::kKeysVary; }
inline constexpr bool BlocksKeysVaryV<BlocksT> = BlocksT::kKeysVary;

template <SelectionLookup Lookup, class BlocksT>
struct KeyedArraySource {
    using Key = typename BlocksT::Key;
    using BlockKey = typename BlocksT::block_key_type;
    using BlockLookup = decltype(std::declval<const Lookup&>().ForBlock(std::declval<BlockKey>()));
    using Block = KeyedSource<BlockLookup, typename BlocksT::BlockView, BlockSlots>;
    using Ref = std::invoke_result_t<const BlockLookup&, Key>;
    static constexpr std::uint32_t kElemChannelCount = Lookup::kElemChannelCount;

    static constexpr bool kBlockRowsVary = Lookup::kBlockRowsVary;
    static constexpr bool kBlockKeysVary = BlocksKeysVaryV<BlocksT>;
    static constexpr bool kBlocksMayBeReplaced = kBlockRowsVary || kBlockKeysVary;

    Lookup lookup;
    BlocksT blocks;
    const TriggerList* triggers;
    std::uint32_t channel_base;

    auto Blocks() const noexcept { return blocks.Keys(); }
    std::size_t size() const noexcept { return blocks.size(); }

    Block ForBlock(const BlockKey k) const { return ForBlock(k, {}); }
    Block ForBlock(const BlockKey k, const std::span<const std::uint32_t> written) const {
        return {lookup.ForBlock(k), blocks.Block(k),         triggers,
                channel_base,       blocks.codec.table_size, BlockSlots{written}};
    }

    auto ChangedBlocks() const {
        if constexpr (kBlockRowsVary) {
            std::vector<BlockKey> out = lookup.ChangedPositions();
            for (const BlockKey k : blocks.ChangedBlocks()) out.push_back(k);
            std::sort(out.begin(), out.end());
            out.erase(std::unique(out.begin(), out.end()), out.end());
            return out;
        } else {
            return blocks.ChangedBlocks();
        }
    }

    template <class Fn>
    void ForEachTriggered(const std::uint32_t offset, Fn&& fn) const {
        ForEachTriggered(offset, 1, fn);
    }
    template <class Fn>
    void ForEachTriggered(const std::uint32_t offset, const std::uint32_t count, Fn&& fn) const {
        if constexpr (kElemChannelCount == 0) return;
        const std::uint32_t channel = channel_base + offset;
        if (count == 1) {
            for (const InputSlot slot : *triggers) {
                if (slot.Channel() == channel) Visit(slot.Index(), fn);
            }
            return;
        }
        for (const InputSlot slot : *triggers) {
            if (InChannelBand(slot, channel, count)) Visit(slot.Index(), fn);
        }
    }

    bool AnyScalarChanged(const VarAccessor& accessor) const {
        if constexpr (kBlockKeysVary) {
            if (blocks.AnyScalarChanged()) return true;
        }
        return lookup.AnyScalarChanged(accessor);
    }

   private:
    template <class Fn>
    void Visit(const std::uint32_t index, Fn& fn) const {
        const auto [k, e] = blocks.codec.Decode(index);
        fn(BlockKey::FromIndex(k), Key::FromIndex(e));
    }
};

template <class OuterRef, class NestedRef>
struct ComposedKeyRef {
    using Key = typename NestedRef::Key;

    const OuterRef& outer;
    const NestedRef& nested;

    template <class Fn>
    void ForEachDeclaredSlot(std::size_t, Fn& fn) const
        requires(!NestedRef::kIsVariable)
    {
        auto declare = [&](const std::uint32_t slot, const typename NestedRef::IndexKey e) {
            NestedRef::VisitKey(nested.ConstKeyAt(e), [&](const Key key) { fn(slot, key); });
        };
        outer.ForEachDeclaredSlot(nested.size, declare);
    }
    template <class Fn>
    void ForEachDeclaredPositionKey(Fn& fn) const
        requires(!NestedRef::kIsVariable)
    {
        auto declare = [&](const std::uint32_t slot, const typename NestedRef::IndexKey e) {
            NestedRef::VisitKey(nested.ConstKeyAt(e), [&](const Key key) { fn(slot, e, key); });
        };
        outer.ForEachDeclaredSlot(nested.size, declare);
    }
    template <class Fn>
    void ForEachDeclaredPosition(Fn& fn) const {
        outer.ForEachDeclaredSlot(nested.size, fn);
    }
};

template <SelectionLookup Lookup, class KeysView>
struct SelectedIndexedView {
    using key_type = typename KeysView::IndexKey;
    using Optional = std::optional<nacre::util::UnwrapOptionalT<typename Lookup::value_type>>;

    Lookup table;
    KeysView keys;
    const VarAccessor* va;
    const TriggerList* triggers;
    std::uint32_t channel_base;
    std::uint32_t keys_channel_base;

    nacre::util::KeyRange<key_type> GetKeys() const noexcept { return keys.GetKeys(); }
    std::size_t size() const noexcept { return keys.size; }
    decltype(auto) Cur(const key_type k) const {
        if constexpr (KeysView::kIsOptional) {
            const auto key = keys.EvalCur(k);
            return key ? Optional(TableCur(k, *key)) : Optional();
        } else {
            return TableCur(k, keys.EvalCur(k));
        }
    }
    decltype(auto) Prev(const key_type k) const {
        if constexpr (KeysView::kIsOptional) {
            const auto key = keys.EvalPrev(k);
            return key ? Optional(TablePrev(k, *key)) : Optional();
        } else {
            return TablePrev(k, keys.EvalPrev(k));
        }
    }
    const TriggerList& Triggers() const noexcept { return *triggers; }
    std::uint32_t FirstChannel() const noexcept { return channel_base; }
    bool AnyScalarChanged(const VarAccessor&) const { return keys.AnyScalarChanged() || table.AnyScalarChanged(*va); }
    template <bool kPrev, class Fn>
    void ForEachElemVar(const key_type e, Fn& fn) const {
        if constexpr (Lookup::kHasPositionVars) table.template ForEachPositionVar<kPrev>(e, fn);
        if constexpr (Lookup::kElemChannelCount > 0) {
            const auto key = kPrev ? keys.EvalPrev(e) : keys.EvalCur(e);
            if constexpr (KeysView::kIsOptional) {
                if (key) table.template ForEachElemVar<kPrev>(e, *key, fn);
            } else {
                table.template ForEachElemVar<kPrev>(e, key, fn);
            }
        }
        const std::uint32_t key_offset = keys_channel_base - channel_base;
        auto shifted = [&](const VarId id, const std::uint32_t offset) { fn(id, key_offset + offset); };
        keys.template ForEachElemVar<kPrev>(e, shifted);
    }

   private:
    template <class Key>
    decltype(auto) TableCur(const key_type k, const Key key) const {
        if constexpr (Lookup::kPositional) {
            return table.Cur(*va, k, key);
        } else {
            return table.Cur(*va, key);
        }
    }
    template <class Key>
    decltype(auto) TablePrev(const key_type k, const Key key) const {
        if constexpr (Lookup::kPositional) {
            return table.Prev(*va, k, key);
        } else {
            return table.Prev(*va, key);
        }
    }
};

template <class R>
concept SelectionTableRef =
    requires(const R r, const VarAccessor& va, const TriggerList* triggers, std::vector<VarId>& out) {
        { r.Size() } -> std::convertible_to<std::size_t>;
        { r.Lookup(va, triggers) } -> SelectionLookup;
        r.CollectScalarVars(out);
        { r.AnyScalarChanged(va) } -> std::convertible_to<bool>;
        { r.AnyRewiringScalarChanged(va) } -> std::convertible_to<bool>;
    };

template <class R>
concept SelectionKeyRef = requires {
    typename R::Key;
    { R::kShape } -> std::convertible_to<SelectShape>;
    { R::kIsVariable } -> std::convertible_to<bool>;
};

template <std::size_t N>
struct ElemVarList {
    std::array<std::uint64_t, N> packed;
    std::size_t count = 0;

    void Add(const VarId id, const std::uint32_t offset) {
        if constexpr (nacre::kIsDebug) {
            if (!(count < packed.size())) [[unlikely]] {
                throw nacre::util::Exception("要素の変数が表のチャネル数を超えています。");
            }
        }
        packed[count++] = (static_cast<std::uint64_t>(id.ToIndex()) << 32) | offset;
    }
    std::span<const std::uint64_t> Items() const noexcept { return {packed.data(), count}; }
    static VarId VarOf(const std::uint64_t item) noexcept {
        return VarId::FromIndex(static_cast<std::size_t>(item >> 32));
    }
    static std::uint32_t OffsetOf(const std::uint64_t item) noexcept { return static_cast<std::uint32_t>(item); }
};

template <std::size_t N, class SlotOf>
void ReconcileElemEdges(Subscriber& sub, const ElemVarList<N>& prev, const ElemVarList<N>& cur, const SlotOf& slot_of) {
    using List = ElemVarList<N>;
    constexpr std::uint64_t kNone = ~std::uint64_t{0};
    auto check_offset = [](const std::uint32_t offset) {
        if constexpr (nacre::kIsDebug) {
            if (!(offset < N)) [[unlikely]] {
                throw nacre::util::Exception("要素の変数のずれが表のチャネル数を超えています。");
            }
        }
    };
    std::array<std::uint64_t, N> cur_at;
    cur_at.fill(kNone);
    for (const std::uint64_t item : cur.Items()) {
        const std::uint32_t offset = List::OffsetOf(item);
        check_offset(offset);
        if constexpr (nacre::kIsDebug) {
            if (cur_at[offset] != kNone) [[unlikely]] {
                throw nacre::util::Exception("要素の変数が同じチャネルに 2 本あります。");
            }
        }
        cur_at[offset] = item;
    }
    std::array<bool, N> matched{};
    const auto prev_items = prev.Items();
    for (auto it = prev_items.rbegin(); it != prev_items.rend(); ++it) {
        const std::uint32_t offset = List::OffsetOf(*it);
        check_offset(offset);
        const std::uint64_t now = cur_at[offset];
        if (now == kNone) {
            sub.Unsubscribe(List::VarOf(*it), slot_of(offset));
            continue;
        }
        matched[offset] = true;
        if (now != *it) sub.Rebind(List::VarOf(*it), List::VarOf(now), slot_of(offset));
    }
    for (const std::uint64_t item : cur.Items()) {
        const std::uint32_t offset = List::OffsetOf(item);
        if (!matched[offset]) sub.Subscribe(List::VarOf(item), slot_of(offset));
    }
}

template <class S, SelectionTableRef TableRef, SelectionKeyRef KeyRef>
struct SelectionRef {
    using TableP = typename S::table_type;
    using KeyP = typename S::keys_type;
    using Key = typename KeyRef::Key;
    static constexpr SelectShape kShape = S::kShape;
    static constexpr bool kRewiresOwn = S::kRewiresOwn;
    static constexpr bool kRewires = S::kRewires;
    static constexpr bool kReadsTriggers = kShape == SelectShape::Blocks || kShape == SelectShape::Indexed ||
                                           (TableP::kHasTriggers && kShape == SelectShape::One);

    using ElemVars = ElemVarList<TableP::kChannelCount>;

    TableRef table;
    KeyRef keys;
    std::uint32_t channel_base;

    auto Bind(VarAccessor& va, Subscriber& sub, const PropagationMode mode, const TriggerList& triggers) const
        requires(kRewires && kShape != SelectShape::Entry)
    {
        const auto view = MakeView(va, sub, mode, triggers);
        auto lookup = table.Lookup(va, &triggers);
        UpdateSubscriptions(va, sub, mode, view, lookup, triggers);
        return MakeSource(va, std::move(lookup), view, &triggers);
    }
    auto Bind(VarAccessor& va, Subscriber& sub, const PropagationMode mode) const
        requires(kRewiresOwn && !TableP::kHasRewiringLeaf && kShape == SelectShape::Entry)
    {
        const auto view = keys.MakeView(va);
        UpdateSubscriptions(va, sub, mode, view, table.Lookup(va, nullptr), NoTriggers());
        return MakeEntry(va, view);
    }
    auto Bind(VarAccessor& va, Subscriber& sub, const PropagationMode mode, const TriggerList& triggers) const
        requires(TableP::kHasRewiringLeaf && kShape == SelectShape::Entry)
    {
        const auto view = keys.MakeView(va);
        UpdateSubscriptions(va, sub, mode, view, table.Lookup(va, &triggers), triggers);
        return MakeEntry(va, view);
    }
    auto Bind(const VarAccessor& va, const TriggerList& triggers) const
        requires(!kRewires && kReadsTriggers)
    {
        return BindView(va, triggers);
    }
    auto BindView(const VarAccessor& va, const TriggerList& triggers) const
        requires(kReadsTriggers)
    {
        return MakeSource(va, table.Lookup(va, &triggers), MakeView(va, triggers), &triggers);
    }
    auto Bind(const VarAccessor& va, const PropagationMode mode) const
        requires(!kRewires && !kReadsTriggers && kShape == SelectShape::Entry)
    {
        const auto view = keys.MakeView(va);
        if (mode == PropagationMode::Full) [[unlikely]] {
            CheckEntryKey(view.Current());
        }
        return MakeEntry(va, view);
    }
    auto Bind(const VarAccessor& va) const
        requires(!kRewires && !kReadsTriggers && kShape != SelectShape::Entry)
    {
        return MakeSource(va, table.Lookup(va, nullptr), keys.MakeView(va), nullptr);
    }

    template <class Fn>
    void ForEachStaticSlot(Fn&& fn) const
        requires(!kRewires)
    {
        table.ForEachDeclaredSlot(keys, channel_base, fn);
        keys.ForEachOwnSlot(fn);
    }

    auto GetKeys() const noexcept
        requires(kShape == SelectShape::Indexed)
    {
        return keys.GetKeys();
    }
    bool AnyScalarChanged(const VarAccessor& va) const
        requires(kShape == SelectShape::Indexed)
    {
        return keys.AnyScalarChanged(va) || table.AnyScalarChanged(va);
    }
    bool AnyRewiringScalarChanged(const VarAccessor& va) const
        requires(kShape == SelectShape::Indexed)
    {
        if constexpr (TableP::kHasTriggers) {
            if (keys.AnyScalarChanged(va)) return true;
        } else {
            if (keys.AnyRewiringScalarChanged(va)) return true;
        }
        return table.AnyRewiringScalarChanged(va);
    }
    template <class OuterKeyRef, class Fn>
    void ForEachDeclaredSlot(const OuterKeyRef& outer_keys, std::uint32_t, Fn& fn) const
        requires(kShape == SelectShape::Indexed && !kRewires)
    {
        table.ForEachDeclaredSlot(ComposedKeyRef<OuterKeyRef, KeyRef>{outer_keys, keys}, channel_base, fn);
        keys.ForEachDeclaredSlot(outer_keys, keys.channel_base, fn);
    }
    void CollectScalarVars(std::vector<VarId>& out) const
        requires(kShape == SelectShape::Indexed)
    {
        table.CollectScalarVars(out);
        keys.CollectScalarVars(out);
    }

   private:
    static constexpr bool kOwnsNestedRewiring = TableP::kHasRewiringLeaf;

    template <class View, class Lookup>
    void UpdateSubscriptions(const VarAccessor& va, Subscriber& sub, const PropagationMode mode, const View& view,
                             const Lookup& lookup, const TriggerList& triggers) const {
        if (mode == PropagationMode::Full) [[unlikely]] {
            SubscribeAll(sub, view, lookup);
            return;
        }
        if constexpr (kRewiresOwn) {
            boost::unordered_flat_set<std::uint32_t> churned;
            ChurnSubscriptions(sub, view, lookup, churned);
            if constexpr (kOwnsNestedRewiring) RewireNested(va, sub, view, lookup, triggers, &churned);
        } else if constexpr (kOwnsNestedRewiring) {
            RewireNested(va, sub, view, lookup, triggers, nullptr);
        }
    }
    template <class View, class Lookup>
    void ChurnSubscriptions(Subscriber& sub, const View& view, const Lookup& lookup,
                            boost::unordered_flat_set<std::uint32_t>& churned) const {
        auto collect_held = [&](const std::uint32_t slot, const Key e, ElemVars& held) {
            auto collect = [&](const VarId id, const std::uint32_t offset) { held.Add(id, offset); };
            if constexpr (kOwnsNestedRewiring) {
                if (churned.insert(slot).second) {
                    lookup.template ForEachElemVar<kAtTrialStart>(PositionOf(slot), e, collect);
                    return;
                }
            }
            lookup.template ForEachElemVar<kAtCurrent>(PositionOf(slot), e, collect);
        };
        auto subscribe = [&](const std::uint32_t slot, const Key e) {
            SubscribeElem(sub, lookup, slot, e);
            if constexpr (kOwnsNestedRewiring) churned.insert(slot);
        };
        auto unsubscribe = [&](const std::uint32_t slot, const Key e) {
            ElemVars held;
            collect_held(slot, e, held);
            const auto items = held.Items();
            for (auto it = items.rbegin(); it != items.rend(); ++it) {
                sub.Unsubscribe(ElemVars::VarOf(*it), InputSlot(channel_base + ElemVars::OffsetOf(*it), slot));
            }
        };
        if constexpr (kShape == SelectShape::Indexed) {
            auto rekey = [&](const std::uint32_t slot, const Key prev_key, const Key cur_key) {
                ElemVars held;
                collect_held(slot, prev_key, held);
                ElemVars now;
                auto collect_now = [&](const VarId id, const std::uint32_t offset) { now.Add(id, offset); };
                lookup.template ForEachElemVar<kAtCurrent>(PositionOf(slot), cur_key, collect_now);
                ReconcileElemEdges(sub, held, now,
                                   [&](const std::uint32_t offset) { return InputSlot(channel_base + offset, slot); });
            };
            view.ForEachRekeyed(subscribe, unsubscribe, rekey);
        } else {
            view.ForEachChurned(subscribe, unsubscribe);
        }
    }
    template <class View, class Lookup>
    void RewireNested(const VarAccessor& va, Subscriber& sub, const View& view, const Lookup& lookup,
                      const TriggerList& triggers, const boost::unordered_flat_set<std::uint32_t>* churned) const {
        auto retained = [&](const std::uint32_t slot) { return churned == nullptr || !churned->contains(slot); };
        if (table.AnyRewiringScalarChanged(va)) [[unlikely]] {
            if constexpr (kShape == SelectShape::Blocks) {
                for (const auto block : view.Keys()) RewireBlock(sub, view, lookup, block, retained);
            } else {
                if constexpr (TableP::kHasPositionVars) {
                    for (const auto k : keys.GetKeys()) RewirePosition(sub, lookup, k);
                }
                auto rewire = [&](const std::uint32_t slot, const Key e) {
                    if (retained(slot)) RewireElem(sub, lookup, PositionOf(slot), slot, e);
                };
                view.ForEachCurrent(rewire);
            }
            return;
        }
        static constexpr auto kMask = TableP::RewiringKeyChannels();
        std::vector<std::uint32_t> slots;
        for (const InputSlot trigger : triggers) {
            const std::uint32_t channel = trigger.Channel();
            if (channel < channel_base || channel >= channel_base + kMask.size()) continue;
            if (!kMask[channel - channel_base]) continue;
            slots.push_back(trigger.Index());
        }
        std::sort(slots.begin(), slots.end());
        slots.erase(std::unique(slots.begin(), slots.end()), slots.end());
        for (const std::uint32_t slot : slots) {
            if constexpr (kShape == SelectShape::Blocks && TableP::kRewiringSlotsArePositions) {
                RewireBlock(sub, view, lookup, KeyRef::block_key_type::FromIndex(slot), retained);
            } else {
                if constexpr (TableP::kHasPositionVars) RewirePosition(sub, lookup, PositionOf(slot));
                if (!retained(slot)) continue;
                VisitKeyAt(view, slot, [&](const Key e) { RewireElem(sub, lookup, PositionOf(slot), slot, e); });
            }
        }
    }
    template <class View, class Lookup, class BlockKey, class Retained>
    void RewireBlock(Subscriber& sub, const View& view, const Lookup& lookup, const BlockKey block,
                     const Retained& retained) const {
        if constexpr (TableP::kHasPositionVars) RewirePosition(sub, lookup, block);
        decltype(auto) row = BlockRowOf(lookup, block);
        const std::uint32_t slot = static_cast<std::uint32_t>(block.ToIndex());
        for (const Key e : view.Block(block)) {
            const std::uint32_t elem_slot = keys.codec.Encode(slot, e.ToIndex());
            if (retained(elem_slot)) RewireElem(sub, row, block, elem_slot, e);
        }
    }
    template <class Lookup, class BlockKey>
    static decltype(auto) BlockRowOf(const Lookup& lookup, const BlockKey block) {
        if constexpr (Lookup::kBlockRowsVary) {
            return lookup.ForBlock(block);
        } else {
            return (lookup);
        }
    }
    template <class View, class Fn>
    void VisitKeyAt(const View& view, const std::uint32_t slot, Fn&& fn) const {
        if constexpr (kShape == SelectShape::Indexed) {
            KeyRef::VisitKey(view.EvalCur(KeyRef::IndexKey::FromIndex(slot)), fn);
        } else if constexpr (kShape == SelectShape::Blocks) {
            fn(Key::FromIndex(keys.codec.Decode(slot).second));
        } else {
            fn(Key::FromIndex(slot));
        }
    }
    template <class Row, class Position>
    void RewireElem(Subscriber& sub, const Row& row, const Position position, const std::uint32_t slot,
                    const Key e) const {
        RewireDiff(
            sub, slot, [&](auto& fn) { row.template ForEachElemVar<kAtTrialStart>(position, e, fn); },
            [&](auto& fn) { row.template ForEachElemVar<kAtCurrent>(position, e, fn); });
    }
    template <class Lookup, class Position>
    void RewirePosition(Subscriber& sub, const Lookup& lookup, const Position k) const {
        RewireDiff(
            sub, static_cast<std::uint32_t>(k.ToIndex()),
            [&](auto& fn) { lookup.template ForEachPositionVar<kAtTrialStart>(k, fn); },
            [&](auto& fn) { lookup.template ForEachPositionVar<kAtCurrent>(k, fn); });
    }
    template <class ForPrev, class ForCur>
    void RewireDiff(Subscriber& sub, const std::uint32_t slot, ForPrev&& for_prev, ForCur&& for_cur) const {
        ElemVars prev_vars;
        ElemVars cur_vars;
        auto collect_prev = [&](const VarId id, const std::uint32_t offset) { prev_vars.Add(id, offset); };
        auto collect_cur = [&](const VarId id, const std::uint32_t offset) { cur_vars.Add(id, offset); };
        for_prev(collect_prev);
        for_cur(collect_cur);
        ReconcileElemEdges(sub, prev_vars, cur_vars,
                           [&](const std::uint32_t offset) { return InputSlot(channel_base + offset, slot); });
    }
    template <class View, class Lookup>
    void SubscribeAll(Subscriber& sub, const View& view, const Lookup& lookup) const {
        auto subscribe_own = [&](const VarId id, const InputSlot slot) { sub.Subscribe(id, slot); };
        if constexpr (KeyP::kHasRewiringLeaf) {
            keys.ForEachRetainedSlot(subscribe_own);
        } else {
            keys.ForEachOwnSlot(subscribe_own);
        }
        if constexpr (TableP::kHasTriggers) {
            auto subscribe_static = [&](const VarId id) { sub.Subscribe(id); };
            table.ForEachStaticVar(subscribe_static);
            if constexpr (TableP::kHasPositionVars) {
                for (const auto k : keys.GetKeys()) {
                    const auto slot = static_cast<std::uint32_t>(k.ToIndex());
                    auto subscribe_position = [&](const VarId id, const std::uint32_t offset) {
                        sub.Subscribe(id, InputSlot(channel_base + offset, slot));
                    };
                    lookup.template ForEachPositionVar<kAtCurrent>(k, subscribe_position);
                }
            }
            auto subscribe = [&, table_size = table.Size()](const std::uint32_t slot, const Key e) {
                nacre::util::CheckInvalid(e, table_size);
                SubscribeElem(sub, lookup, slot, e);
            };
            view.ForEachCurrent(subscribe);
        } else {
            table.ForEachDeclaredSlot(keys, channel_base, subscribe_own);
        }
    }
    template <class Lookup>
    void SubscribeElem(Subscriber& sub, const Lookup& lookup, const std::uint32_t slot, const Key e) const {
        auto fn = [&](const VarId id, const std::uint32_t offset) {
            sub.Subscribe(id, InputSlot(channel_base + offset, slot));
        };
        lookup.template ForEachElemVar<kAtCurrent>(PositionOf(slot), e, fn);
    }
    auto PositionOf(const std::uint32_t slot) const noexcept {
        if constexpr (kShape == SelectShape::Indexed) {
            return KeyRef::IndexKey::FromIndex(slot);
        } else if constexpr (kShape == SelectShape::Blocks) {
            return KeyRef::block_key_type::FromIndex(keys.codec.Decode(slot).first);
        } else {
            return slot;
        }
    }

    auto MakeView(const VarAccessor& va, const TriggerList& triggers) const {
        if constexpr (kShape == SelectShape::Blocks || kShape == SelectShape::Indexed) {
            return keys.MakeView(va, triggers);
        } else {
            return keys.MakeView(va);
        }
    }
    auto MakeView(VarAccessor& va, Subscriber& sub, const PropagationMode mode, const TriggerList& triggers) const {
        if constexpr (KeyP::kHasRewiringLeaf) {
            return keys.MakeView(va, sub, mode, triggers);
        } else {
            return MakeView(std::as_const(va), triggers);
        }
    }
    template <class Lookup, class View>
    auto MakeSource(const VarAccessor& va, Lookup lookup, const View& view, const TriggerList* triggers) const {
        if constexpr (kShape == SelectShape::Indexed) {
            return SelectedIndexedView<Lookup, View>{std::move(lookup), view,         &va,
                                                     triggers,          channel_base, keys.channel_base};
        } else {
            if constexpr (kShape == SelectShape::One) {
                return KeyedSource<decltype(lookup), View>{std::move(lookup), view, triggers, channel_base,
                                                           table.Size()};
            } else {
                return KeyedArraySource<decltype(lookup), View>{std::move(lookup), view, triggers, channel_base};
            }
        }
    }
    template <class KeyT>
    void CheckEntryKey(const KeyT& key) const {
        if constexpr (nacre::util::IsOptionalV<KeyT>) {
            if (key.has_value()) nacre::util::CheckInvalid(*key, table.Size());
        } else {
            nacre::util::CheckInvalid(key, table.Size());
        }
    }
    template <class View>
    auto MakeEntry(const VarAccessor& va, const View& view) const {
        if constexpr (View::kIsOptional) {
            return table.OptionalEntry(va, view.Current());
        } else {
            return table.Entry(va, view.Current());
        }
    }
};
}  // namespace nacre::cbls::detail

#endif  // NACRE_CBLS_DETAIL_SELECT_REF_H
