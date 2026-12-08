#ifndef NACRE_CBLS_DETAIL_SET_NET_WRITE_H
#define NACRE_CBLS_DETAIL_SET_NET_WRITE_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "nacre/cbls/set.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/cbls/var_ref.h"
#include "nacre/util/strong_id.h"

namespace nacre::cbls::detail {

template <nacre::util::StrongIdType T>
struct NetTouches {
    std::vector<std::pair<T, std::int8_t>> touches;
    std::vector<T> batch;

    void Enter(const T key) { touches.emplace_back(key, std::int8_t{1}); }
    void Leave(const T key) { touches.emplace_back(key, std::int8_t{-1}); }
    void Touch(const T key) { touches.emplace_back(key, std::int8_t{0}); }
};

enum class NetWrite : std::uint8_t {
    kNone,
    kInsert,
    kErase,
};

template <nacre::util::StrongIdType T, class S, class Resolve>
void WriteNetTouches(VarAccessor& va, const VarWriteRef<Set<T, S>>& out_ref, NetTouches<T>& net,
                     const Resolve& resolve) {
    auto& touches = net.touches;
    if (touches.size() == 2) {
        if (touches[1] < touches[0]) std::swap(touches[0], touches[1]);
    } else if (touches.size() > 2) {
        std::sort(touches.begin(), touches.end());
    }
    std::size_t decided = 0;
    std::size_t erase_count = 0;
    {
        const Set<T, S>& out = va.GetValue(out_ref);
        for (std::size_t i = 0; i < touches.size();) {
            const T key = touches[i].first;
            int sum = 0;
            bool touched = false;
            for (; i < touches.size() && touches[i].first == key; ++i) {
                sum += touches[i].second;
                touched |= touches[i].second == 0;
            }
            const NetWrite write = resolve(key, sum, touched, out);
            if (write == NetWrite::kNone) continue;
            if (write == NetWrite::kErase) ++erase_count;
            touches[decided++] = {key, static_cast<std::int8_t>(write)};
        }
    }
    touches.resize(decided);
    if (erase_count <= 1 && decided - erase_count <= 1) {
        for (const auto& [key, write] : touches) {
            if (write == static_cast<std::int8_t>(NetWrite::kErase)) {
                va.MutateValue(out_ref).Erase(key);
            } else {
                va.MutateValue(out_ref).Insert(key);
            }
        }
        return;
    }
    auto& batch = net.batch;
    batch.clear();
    for (const auto& [key, write] : touches) {
        if (write == static_cast<std::int8_t>(NetWrite::kErase)) batch.push_back(key);
    }
    for (const auto& [key, write] : touches) {
        if (write == static_cast<std::int8_t>(NetWrite::kInsert)) batch.push_back(key);
    }
    const std::span<const T> batches(batch);
    if (erase_count > 0) va.MutateValue(out_ref).EraseRange(batches.first(erase_count));
    if (batch.size() > erase_count) va.MutateValue(out_ref).InsertRange(batches.subspan(erase_count));
}

template <nacre::util::StrongIdType T, class S>
void WriteNetOutputTouches(VarAccessor& va, const VarWriteRef<Set<T, S>>& out_ref, NetTouches<T>& net) {
    WriteNetTouches(va, out_ref, net, [](T, const int sum, bool, const Set<T, S>&) {
        return sum > 0 ? NetWrite::kInsert : sum < 0 ? NetWrite::kErase : NetWrite::kNone;
    });
}

}  // namespace nacre::cbls::detail

#endif  // NACRE_CBLS_DETAIL_SET_NET_WRITE_H
