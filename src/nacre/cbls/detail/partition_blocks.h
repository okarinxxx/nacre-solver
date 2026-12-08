#ifndef NACRE_CBLS_DETAIL_PARTITION_BLOCKS_H
#define NACRE_CBLS_DETAIL_PARTITION_BLOCKS_H

#include <algorithm>
#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/cbls/decision_spec.h"
#include "nacre/cbls/detail/initial_value_violation.h"
#include "nacre/cbls/detail/partition_array.h"
#include "nacre/cbls/key_space.h"
#include "nacre/cbls/model.h"
#include "nacre/cbls/set.h"
#include "nacre/cbls/var.h"
#include "nacre/cbls/var_accessor.h"
#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/random.h"
#include "nacre/util/strong_id.h"

namespace nacre::cbls::detail {
template <nacre::util::StrongIdType T, nacre::util::StrongIdType Key>
using ElemCandidateBlocks = nacre::util::IdVector<T, std::shared_ptr<const Set<Key>>>;

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T>
struct ResolvedPartitionRules {
    std::shared_ptr<const Set<Key>> movable_keys;
    std::size_t movable_key_count = 0;
    std::shared_ptr<const ElemCandidateBlocks<T, Key>> candidate_blocks_of;
    std::size_t max_candidate_count = 0;
};

template <class Key>
Key DrawKeyExcept(nacre::util::RandomEngine& rng, const Set<Key>* const keys, const std::size_t key_count,
                  const Key excluded) {
    if (!keys) {
        return Key::FromIndex(rng.DrawIndexExcluding(key_count, excluded.ToIndex()));
    }
    const auto it = std::lower_bound(keys->begin(), keys->end(), excluded);
    const std::size_t excluded_rank = static_cast<std::size_t>(it - keys->begin());
    return (*keys)[rng.DrawIndexExcluding(key_count, excluded_rank)];
}

template <nacre::util::StrongIdType T, nacre::util::StrongIdType Key>
const Set<Key>* CandidateBlocksOf(const ElemCandidateBlocks<T, Key>& candidate_blocks_of, const T elem) {
    return candidate_blocks_of[elem].get();
}

template <class Key>
std::optional<Key> DrawCandidateBlockExcept(nacre::util::RandomEngine& rng, const Set<Key>* const candidates,
                                            const Set<Key>* const movable_keys, const std::size_t movable_key_count,
                                            const Key current) {
    const std::size_t count = candidates != nullptr ? candidates->size() : movable_key_count;
    if (count < 2) return std::nullopt;
    return DrawKeyExcept(rng, candidates != nullptr ? candidates : movable_keys, count, current);
}

template <class Key>
std::optional<Key> DrawCandidateBlockAmong(nacre::util::RandomEngine& rng, const Set<Key>& keys,
                                           const Set<Key>* const candidates,
                                           const std::type_identity_t<std::optional<Key>> excluded) {
    if (candidates == nullptr) {
        if (!excluded.has_value()) {
            if (keys.empty()) return std::nullopt;
            return keys[rng.DrawInt<std::size_t>(0, keys.size() - 1)];
        }
        if (keys.size() < 2) return std::nullopt;
        return DrawKeyExcept(rng, &keys, keys.size(), *excluded);
    }
    const bool scan_candidates = candidates->size() <= keys.size();
    const Set<Key>& scanned = scan_candidates ? *candidates : keys;
    const Set<Key>& probed = scan_candidates ? keys : *candidates;
    const auto eligible = [&](const Key key) { return key != excluded && probed.contains(key); };
    const std::size_t count = static_cast<std::size_t>(std::count_if(scanned.begin(), scanned.end(), eligible));
    if (count == 0) return std::nullopt;
    std::size_t rank = rng.DrawInt<std::size_t>(0, count - 1);
    for (const Key key : scanned) {
        if (!eligible(key)) continue;
        if (rank == 0) return key;
        --rank;
    }
    return std::nullopt;
}

template <class Key>
std::optional<Key> DrawNonEmptyFirstBlockExcept(nacre::util::RandomEngine& rng, const Set<Key>& non_empty_keys,
                                                const Set<Key>* const candidates,
                                                const std::type_identity_t<const Set<Key>*> movable_keys,
                                                const std::size_t movable_key_count, const Key current) {
    if (candidates != nullptr && candidates->size() >= 2) {
        const std::size_t draw_limit =
            std::max<std::size_t>(1, std::min(candidates->size(), non_empty_keys.size()) / 2);
        for (std::size_t attempt = 0; attempt < draw_limit; ++attempt) {
            const Key drawn = DrawKeyExcept(rng, candidates, candidates->size(), current);
            if (non_empty_keys.contains(drawn)) return drawn;
        }
    }
    const std::optional<Key> non_empty = DrawCandidateBlockAmong(rng, non_empty_keys, candidates, current);
    if (non_empty.has_value()) return non_empty;
    return DrawCandidateBlockExcept(rng, candidates, movable_keys, movable_key_count, current);
}

template <class Key>
std::optional<Key> DrawRekeyTarget(nacre::util::RandomEngine& rng, const Set<Key>& non_empty_keys,
                                   const Set<Key>& empty_keys, const Set<Key>* const candidates,
                                   const std::type_identity_t<Key> from, const double empty_target_draw_prob) {
    const bool empty_first = empty_target_draw_prob >= 1.0 ||
                             (empty_target_draw_prob > 0.0 && rng.DrawReal(0.0, 1.0) < empty_target_draw_prob);
    const std::optional<Key> first = empty_first ? DrawCandidateBlockAmong(rng, empty_keys, candidates, std::nullopt)
                                                 : DrawCandidateBlockAmong(rng, non_empty_keys, candidates, from);
    if (first.has_value()) return first;
    return empty_first ? DrawCandidateBlockAmong(rng, non_empty_keys, candidates, from)
                       : DrawCandidateBlockAmong(rng, empty_keys, candidates, std::nullopt);
}

template <nacre::util::StrongIdType T, nacre::util::StrongIdType Key>
struct PartitionTransferScratch {
    std::vector<std::pair<T, Key>> moves;
    std::vector<T> elems;
};

template <nacre::util::StrongIdType T, nacre::util::StrongIdType Key, std::ranges::input_range Elems>
const Set<Key>* SmallestCandidateBlocks(const Elems& elems, const ElemCandidateBlocks<T, Key>& candidate_blocks_of) {
    const Set<Key>* smallest = nullptr;
    for (const T elem : elems) {
        const Set<Key>* const candidates = CandidateBlocksOf(candidate_blocks_of, elem);
        if (candidates != nullptr && candidates->size() >= 2 &&
            (smallest == nullptr || candidates->size() < smallest->size())) {
            smallest = candidates;
        }
    }
    return smallest;
}

template <nacre::util::StrongIdType T, nacre::util::StrongIdType Key, std::ranges::input_range Elems>
void PlanBlockDestinations(nacre::util::RandomEngine& rng, const Elems& elems,
                           const ElemCandidateBlocks<T, Key>* const candidate_blocks_of, const Set<Key>& non_empty_keys,
                           const std::type_identity_t<const Set<Key>*> movable_keys,
                           const std::size_t movable_key_count, const Key from,
                           const std::type_identity_t<std::optional<Key>> to, std::vector<std::pair<T, Key>>& moves) {
    for (const T elem : elems) {
        const Set<Key>* const candidates =
            candidate_blocks_of != nullptr ? CandidateBlocksOf(*candidate_blocks_of, elem) : nullptr;
        if (to.has_value() && (candidates == nullptr || candidates->contains(*to))) {
            moves.emplace_back(elem, *to);
            continue;
        }
        const std::optional<Key> escape =
            DrawNonEmptyFirstBlockExcept(rng, non_empty_keys, candidates, movable_keys, movable_key_count, from);
        if (escape.has_value()) moves.emplace_back(elem, *escape);
    }
}

template <nacre::util::StrongIdType Key, PartitionArrayMember C>
nacre::util::IdVector<typename C::value_type, Key> MakeBlockOf(const Model& model,
                                                                   const nacre::util::IdVector<Key, Var<C>>& vars) {
    nacre::util::IdVector<typename C::value_type, Key> block_of(model.GetKeySpace<typename C::value_type>().size());
    for (const auto key : vars.GetKeys()) {
        for (const auto elem : detail::MoveOutputAccess::InitialValue(model, vars[key])) block_of[elem] = key;
    }
    return block_of;
}

template <nacre::util::StrongIdType Key, PartitionArrayMember C, class IsMoving>
void ResolveCandidateBlocks(Model& model, const nacre::util::IdVector<Key, Var<C>>& vars,
                            const ConstArray<typename C::value_type, std::optional<Set<Key>>>& candidate_blocks,
                            const nacre::util::IdVector<Key, bool>& is_movable, const IsMoving& is_moving,
                            ResolvedPartitionRules<Key, typename C::value_type>& resolved) {
    using T = typename C::value_type;
    CheckIssuer(Issuer::Of(candidate_blocks.GetModelId()), model.GetModelId(), "候補ブロックの表",
                detail::IssuedKind::Array);
    const std::size_t block_count = vars.size();
    const KeySpace<T> elem_space = model.GetKeySpace<T>();
    if (candidate_blocks.size() != elem_space.size()) [[unlikely]] {
        throw nacre::util::Exception(
            "候補ブロックの表の大きさが要素のキー空間と一致しません。表=" + std::to_string(candidate_blocks.size()) +
            " キー空間=" + std::to_string(elem_space.size()));
    }
    ElemCandidateBlocks<T, Key> candidate_blocks_of(elem_space.size(), nullptr);
    bool restricted = false;

    for (const T elem : candidate_blocks.GetKeys()) {
        const std::optional<Set<Key>>& keys = candidate_blocks[elem];
        if (!keys.has_value()) continue;
        std::vector<Key> movable;
        movable.reserve(keys->size());
        for (const Key key : *keys) {
            if (!(key.ToIndex() < block_count)) [[unlikely]] {
                throw nacre::util::Exception("候補ブロックに指定されたキーが範囲外です。elem = " + elem.ToString() +
                                                 " key = " + key.ToString() +
                                                 " ブロック数=" + std::to_string(block_count));
            }
            if (is_movable[key]) movable.push_back(key);
        }
        if (!is_moving(elem)) continue;
        if (movable.empty()) [[unlikely]] {
            throw nacre::util::Exception(
                "可動ブロックに居る要素の候補ブロックに可動なブロックがありません (置き場がありません)。elem = " +
                elem.ToString());
        }
        if (movable.size() == resolved.movable_key_count) continue;
        candidate_blocks_of[elem] = model.InternConstant(Set<Key>(movable)).value;
        restricted = true;
    }
    if (!restricted) return;
    resolved.candidate_blocks_of = std::make_shared<const ElemCandidateBlocks<T, Key>>(std::move(candidate_blocks_of));
}

template <nacre::util::StrongIdType Key, PartitionArrayMember C, class IsPinned>
ResolvedPartitionRules<Key, typename C::value_type> ResolvePartitionRules(
    Model& model, const nacre::util::IdVector<Key, Var<C>>& vars, const std::optional<Const<Set<Key>>>& fixed_keys,
    const std::optional<ConstArray<typename C::value_type, std::optional<Set<Key>>>>& candidate_blocks,
    const IsPinned& is_pinned) {
    const std::size_t block_count = vars.size();
    if (block_count == 0) [[unlikely]] {
        throw nacre::util::Exception("分割の配列の要素が 1 つも指定されていません。");
    }

    const nacre::util::IdVector<Key, bool> is_movable =
        MakeMovableFlags(model.GetModelId(), fixed_keys, block_count, model.GetName(vars[Key::FromIndex(0)]));

    ResolvedPartitionRules<Key, typename C::value_type> resolved;
    resolved.movable_key_count = block_count;
    if (FixesAnyKey(fixed_keys)) {
        std::vector<Key> movable;
        movable.reserve(block_count);
        for (const auto key : is_movable.GetKeys()) {
            if (is_movable[key]) movable.push_back(key);
        }
        resolved.movable_key_count = movable.size();
        resolved.movable_keys = model.InternConstant(Set<Key>(movable)).value;
    }
    using T = typename C::value_type;
    const nacre::util::IdVector<T, Key> block_of = MakeBlockOf(model, vars);
    const auto is_moving = [&](const T elem) { return is_movable[block_of[elem]] && !is_pinned(elem, block_of[elem]); };
    if (candidate_blocks.has_value()) {
        ResolveCandidateBlocks(model, vars, *candidate_blocks, is_movable, is_moving, resolved);
    }

    resolved.max_candidate_count = 0;
    for (const auto key : vars.GetKeys()) {
        for (const auto elem : detail::MoveOutputAccess::InitialValue(model, vars[key])) {
            if (!is_moving(elem)) continue;
            const Set<Key>* const candidates = resolved.candidate_blocks_of != nullptr
                                                   ? CandidateBlocksOf(*resolved.candidate_blocks_of, elem)
                                                   : nullptr;
            resolved.max_candidate_count = std::max(
                resolved.max_candidate_count, candidates != nullptr ? candidates->size() : resolved.movable_key_count);
        }
    }
    return resolved;
}

template <nacre::util::StrongIdType Key, PartitionArrayMember C>
void ThrowIfOutsideCandidateBlocks(const Model& model, const nacre::util::IdVector<Key, Var<C>>& vars,
                                   const ResolvedPartitionRules<Key, typename C::value_type>& resolved) {
    using T = typename C::value_type;
    if (resolved.candidate_blocks_of == nullptr) return;
    const ElemCandidateBlocks<T, Key>& candidate_blocks_of = *resolved.candidate_blocks_of;
    const nacre::util::IdVector<T, Key> block_of = MakeBlockOf(model, vars);

    std::string detail_message;
    for (const auto elem : candidate_blocks_of.GetKeys()) {
        const Set<Key>* const candidates = CandidateBlocksOf(candidate_blocks_of, elem);
        const Key source = block_of[elem];
        if (candidates == nullptr || candidates->contains(source)) continue;
        detail_message +=
            "要素 " + elem.ToString() + " が候補ブロックの外のブロック " + source.ToString() + " に居ます。";
    }
    constexpr bool kMovable = true;
    ThrowIfInitialValueViolatesRules(kMovable, model.GetName(vars[Key::FromIndex(0)]), detail_message);
}

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T>
struct FixedBlock {
    Key key{};
    std::string var_name;
    std::vector<T> elems;
};

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType T>
struct PartitionContract {
    std::shared_ptr<const ElemCandidateBlocks<T, Key>> candidate_blocks_of;
    std::vector<FixedBlock<Key, T>> fixed_blocks;
};

template <nacre::util::StrongIdType Key, PartitionArrayMember C>
PartitionContract<Key, typename C::value_type> MakePartitionContract(
    const Model& model, const nacre::util::IdVector<Key, Var<C>>& vars,
    const ResolvedPartitionRules<Key, typename C::value_type>& resolved,
    const std::optional<Const<Set<Key>>>& fixed_keys) {
    PartitionContract<Key, typename C::value_type> contract;
    contract.candidate_blocks_of = resolved.candidate_blocks_of;
    if (!fixed_keys.has_value()) return contract;
    for (const Key key : fixed_keys->Value()) {
        const C& initial = detail::MoveOutputAccess::InitialValue(model, vars[key]);
        contract.fixed_blocks.emplace_back(key, model.GetName(vars[key]),
                                           std::vector<typename C::value_type>(initial.begin(), initial.end()));
    }
    return contract;
}

template <class Refs, nacre::util::StrongIdType Key, nacre::util::StrongIdType T>
std::string DescribePartitionViolation(const VarAccessor& var_accessor, const Refs& member_refs,
                                       const PartitionContract<Key, T>& contract) {
    for (const FixedBlock<Key, T>& fixed : contract.fixed_blocks) {
        const auto& member = var_accessor.GetValue(member_refs[fixed.key]);
        if (std::equal(member.begin(), member.end(), fixed.elems.begin(), fixed.elems.end())) continue;
        return "固定ブロック " + fixed.var_name + " が初期値から書き換えられました。";
    }
    if (contract.candidate_blocks_of == nullptr) return {};
    for (const auto key : member_refs.GetKeys()) {
        for (const T elem : var_accessor.GetValue(member_refs[key])) {
            const Set<Key>* const candidates = CandidateBlocksOf(*contract.candidate_blocks_of, elem);
            if (candidates == nullptr || candidates->contains(key)) continue;
            return "要素 " + elem.ToString() + " が候補ブロックの外のブロック " + key.ToString() + " に居ます。";
        }
    }
    return {};
}
}  // namespace nacre::cbls::detail

#endif  // NACRE_CBLS_DETAIL_PARTITION_BLOCKS_H
