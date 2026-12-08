#ifndef NACRE_CBLS_DETAIL_PARTITION_ARRAY_H
#define NACRE_CBLS_DETAIL_PARTITION_ARRAY_H

#include <algorithm>
#include <atomic>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

#include "nacre/cbls/key_space.h"
#include "nacre/cbls/var_ref.h"
#include "nacre/util/exception.h"
#include "nacre/util/func.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/strong_id.h"

namespace nacre::cbls {
template <class C>
concept PartitionArrayMember = requires(const C c) {
    { c.GetArrayId() } -> std::same_as<const std::optional<std::uint64_t>&>;
};

namespace detail {
inline std::uint64_t NextPartitionArrayId() {
    static std::atomic<std::uint64_t> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T, class Members>
    requires std::ranges::input_range<Members> && std::same_as<std::ranges::range_value_t<Members>, T>
void CheckPartitionCoverage(const KeySpace<T>& elem_space,
                            const nacre::util::IdVector<Key, Members>& initial_members) {
    std::vector<bool> seen(elem_space.size(), false);
    std::size_t covered = 0;
    for (const auto key : initial_members.GetKeys()) {
        for (const T elem : initial_members[key]) {
            if (!elem_space.contains(elem)) [[unlikely]] {
                throw nacre::util::Exception(
                    "要素がキー空間の範囲外です。elem = " + nacre::util::ToString(elem) +
                    " キー空間=" + std::to_string(elem_space.size()));
            }
            if (seen[elem.ToIndex()]) [[unlikely]] {
                throw nacre::util::Exception("メンバー全体で要素が重複しています。elem = " +
                                                 nacre::util::ToString(elem));
            }
            seen[elem.ToIndex()] = true;
            ++covered;
        }
    }
    if (covered != elem_space.size()) [[unlikely]] {
        const auto missing = std::find(seen.begin(), seen.end(), false);
        throw nacre::util::Exception(
            "初期メンバー群がキー空間を被覆していません。要素はキー空間を過不足なく"
            "被覆する必要があります。missing_index = " +
            std::to_string(static_cast<std::size_t>(missing - seen.begin())));
    }
}

template <PartitionArrayMember C>
void CheckTransferPair(const VarWriteRef<C>& ref_a, const VarWriteRef<C>& ref_b, const C& a, const C& b) {
    if (ref_a.GetVarId() == ref_b.GetVarId()) [[unlikely]] {
        throw nacre::util::Exception("分割保存操作の対象 2 つが同一です。");
    }
    if (a.GetArrayId() != b.GetArrayId()) [[unlikely]] {
        throw nacre::util::Exception(
            "分割保存操作の対象 2 つの配列が一致しません。array_id = " + std::to_string(a.GetArrayId().value()) + ", " +
            std::to_string(b.GetArrayId().value()));
    }
}

struct PartitionVarEntry {
    template <class ModelT, PartitionArrayMember C>
    static auto AddDecisionVar(ModelT& model, const C& initial_value, const std::string_view name) {
        model.DiscardCompiledModel(__func__);
        return model.model_definition_.GetVarDefManager().template AddDecisionVar<C>(initial_value, name);
    }
};
}  // namespace detail
}  // namespace nacre::cbls

#endif  // NACRE_CBLS_DETAIL_PARTITION_ARRAY_H
