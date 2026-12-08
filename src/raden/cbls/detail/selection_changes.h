#ifndef RADEN_CBLS_DETAIL_SELECTION_CHANGES_H
#define RADEN_CBLS_DETAIL_SELECTION_CHANGES_H

#include "raden/cbls/model.h"
#include "raden/cbls/select.h"
#include "raden/cbls/var_accessor.h"

namespace raden::cbls::detail {
struct SelectionChanges {
    template <class Source>
    static bool NeedsFullScanOf(const VarAccessor& va, const Source& source) {
        return source.AnyScalarChanged(va);
    }

    template <class Source, class OnInsert, class OnErase>
    static void ForEachChurnedOf(const Source& source, OnInsert&& on_insert, OnErase&& on_erase) {
        using Key = typename Source::Key;
        source.ForEachChurned([&](const Key key, const auto&) { on_insert(key); },
                              [&](const Key key, const auto&) { on_erase(key); });
    }

    template <class Source, class Fn>
    static void ForEachChangedOf(const VarAccessor&, const Source& source, Fn&& fn) {
        for (const typename Source::Key key : source.TriggeredKeys(0, Source::kElemChannelCount)) {
            if (source.contains(key)) fn(key);
        }
    }

    template <class Source>
    static decltype(auto) PrevOf(const VarAccessor& va, const Source& source, const typename Source::Key key) {
        return source.lookup.Prev(va, key);
    }

    template <class Source>
    static decltype(auto) CurOf(const VarAccessor& va, const Source& source, const typename Source::Key key) {
        return source.lookup.Cur(va, key);
    }

    template <class Source, class Fn>
    static void ForEachTransitionOf(const VarAccessor& va, const Source& source, Fn&& fn) {
        if constexpr (Source::kElemChannelCount > 0) {
            const auto& lookup = source.lookup;
            for (const typename Source::Key key : source.TriggeredKeys(0, Source::kElemChannelCount)) {
                fn(key, lookup.WrittenPrev(va, key), lookup.WrittenCur(va, key));
            }
        }
    }
};
}  // namespace raden::cbls::detail

#endif  // RADEN_CBLS_DETAIL_SELECTION_CHANGES_H
