#ifndef RADEN_CBLS_ORDER_RELATIONS_H
#define RADEN_CBLS_ORDER_RELATIONS_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <queue>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "raden/cbls/definition.h"
#include "raden/cbls/key_space.h"
#include "raden/cbls/ordered_container.h"
#include "raden/cbls/var_array.h"
#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/id_vector.h"
#include "raden/util/strong_id.h"

namespace raden::cbls {

template <raden::util::StrongIdType T>
class OrderRelations;

namespace detail {

template <class T>
struct OrderRelationsState {
    static constexpr std::uint32_t kNoRow = std::numeric_limits<std::uint32_t>::max();
    static constexpr std::size_t kWordBits = 64;

    ModelId model_id;
    std::size_t size = 0;
    bool is_dependency = false;
    std::vector<std::pair<T, T>> edges;
    raden::util::IdVector<T, std::vector<T>> preds;
    raden::util::IdVector<T, std::vector<T>> posts;
    raden::util::IdVector<T, std::uint32_t> closure_rows;
    std::size_t closure_words = 0;
    std::vector<std::uint64_t> closure;

    bool Reaches(const T& from, const T& to) const noexcept(!raden::kIsDebug) {
        if (!is_dependency) return false;
        const std::uint32_t row = closure_rows[from];
        const std::uint32_t col = closure_rows[to];
        if (row == kNoRow || col == kNoRow) return false;
        return ((closure[row * closure_words + col / kWordBits] >> (col % kWordBits)) & 1U) != 0;
    }
};

struct OrderRelationsAccess {
    template <class T>
    static const std::shared_ptr<const OrderRelationsState<T>>& Share(const OrderRelations<T>& relations) {
        return relations.state_;
    }
};

template <class T>
void ThrowIfRelationsFromAnotherModel(const OrderRelationsState<T>& state, const ModelId model_id) {
    CheckIssuer(Issuer::Of(state.model_id), model_id, "前後関係のキー空間", detail::IssuedKind::KeySpace);
}

template <class T>
void BuildReachable(OrderRelationsState<T>& state, const std::vector<T>& topological_order) {
    using State = OrderRelationsState<T>;
    state.closure_rows = raden::util::IdVector<T, std::uint32_t>(state.size, State::kNoRow);
    std::uint32_t row_count = 0;
    for (const T elem : state.closure_rows.GetKeys()) {
        if (!state.preds[elem].empty() || !state.posts[elem].empty()) state.closure_rows[elem] = row_count++;
    }
    state.closure_words = (std::size_t{row_count} + State::kWordBits - 1) / State::kWordBits;
    state.closure.assign(std::size_t{row_count} * state.closure_words, 0);

    const std::size_t words = state.closure_words;
    std::uint64_t* const closure = state.closure.data();
    for (auto it = topological_order.rbegin(); it != topological_order.rend(); ++it) {
        if (state.posts[*it].empty()) continue;
        std::uint64_t* const row = closure + std::size_t{state.closure_rows[*it]} * words;
        for (const T& next : state.posts[*it]) {
            const std::uint32_t next_row = state.closure_rows[next];
            row[next_row / State::kWordBits] |= std::uint64_t{1} << (next_row % State::kWordBits);
            const std::uint64_t* const reach = closure + std::size_t{next_row} * words;
            for (std::size_t w = 0; w < words; ++w) row[w] |= reach[w];
        }
    }
}

template <class T>
std::vector<std::pair<T, T>> NormalizePrecedenceEdges(const std::set<std::pair<T, T>>& precedences,
                                                      const std::size_t size) {
    std::vector<std::pair<T, T>> edges;
    edges.reserve(precedences.size());
    for (const auto& [before, after] : precedences) {
        if (!(before.ToIndex() < size && after.ToIndex() < size)) [[unlikely]] {
            throw raden::util::Exception("precedenceに指定された要素が範囲外です。before=" + before.ToString() +
                                             " after=" + after.ToString());
        }
        if (before == after) [[unlikely]] {
            throw raden::util::Exception("前後関係が自己ループです。elem=" + before.ToString());
        }
        edges.emplace_back(before, after);
    }
    for (const auto& [before, after] : edges) {
        if (std::binary_search(edges.begin(), edges.end(), std::pair<T, T>(after, before))) [[unlikely]] {
            throw raden::util::Exception("前後関係が矛盾しています(どちらの順序も許可されません)。before=" +
                                             before.ToString() + " after=" + after.ToString());
        }
    }
    return edges;
}

template <class T>
struct TopologicalOrder {
    std::vector<T> order;
    bool unique = true;
};

template <class T>
TopologicalOrder<T> BuildTopologicalOrder(const std::vector<T>& elems, const std::vector<std::pair<T, T>>& edges,
                                          const std::size_t size, const std::size_t fixed_prefix_len) {
    constexpr std::size_t kAbsentPriority = 0;
    raden::util::IdVector<T, std::size_t> priority(size, kAbsentPriority);
    raden::util::IdVector<T, bool> is_fixed(size, false);
    for (std::size_t i = 0; i < elems.size(); ++i) priority[elems[i]] = i + 1;
    for (std::size_t i = 0; i < fixed_prefix_len; ++i) is_fixed[elems[i]] = true;

    raden::util::IdVector<T, std::vector<T>> posts(size);
    raden::util::IdVector<T, std::size_t> indegree(size, 0);
    for (const auto& [before, after] : edges) {
        posts[before].push_back(after);
        ++indegree[after];
    }

    struct TopoNode {
        std::size_t pos;
        T key;
    };
    struct TopoCmp {
        bool operator()(const TopoNode& a, const TopoNode& b) const {
            if (a.pos != b.pos) return a.pos > b.pos;
            return a.key.ToIndex() > b.key.ToIndex();
        }
    };

    TopologicalOrder<T> result;
    result.order.reserve(elems.size());

    for (std::size_t i = 0; i < fixed_prefix_len; ++i) {
        const T key = elems[i];
        result.order.push_back(key);
        for (const T& post : posts[key]) --indegree[post];
    }

    std::priority_queue<TopoNode, std::vector<TopoNode>, TopoCmp> pq;
    for (const T key : priority.GetKeys()) {
        if (indegree[key] == 0 && !is_fixed[key]) pq.push({priority[key], key});
    }

    while (!pq.empty()) {
        const TopoNode node = pq.top();
        const bool present = node.pos != kAbsentPriority;
        if (present && pq.size() > 1) result.unique = false;
        pq.pop();
        if (present) result.order.push_back(node.key);
        for (const T& post : posts[node.key]) {
            if (--indegree[post] == 0 && !is_fixed[post]) pq.push({priority[post], post});
        }
    }

    if (result.order.size() != elems.size()) [[unlikely]] {
        throw raden::util::Exception("前後関係の定義に循環があります。");
    }
    return result;
}

template <class T, OrderedContainer Container>
void ThrowIfPrecedenceViolated(const Container& order, const OrderRelationsState<T>& state,
                               const std::string& context) {
    const auto throw_violation = [&context](const T before, const T after) {
        throw raden::util::Exception("並びの値が関係の前後関係を満たしていません。before=" + before.ToString() +
                                         " after=" + after.ToString() + " " + context);
    };
    if constexpr (SequenceContainer<Container>) {
        raden::util::IdVector<T, std::size_t> visited_at(state.size, 0);
        std::vector<T> stack;
        for (std::size_t p = 0; p < order.size(); ++p) {
            const T after = order[p];
            const std::size_t stamp = p + 1;
            stack.assign(state.preds[after].begin(), state.preds[after].end());
            while (!stack.empty()) {
                const T before = stack.back();
                stack.pop_back();
                if (visited_at[before] == stamp) continue;
                visited_at[before] = stamp;
                if (order.contains(before)) {
                    if (order.GetPosition(before) > p) [[unlikely]]
                        throw_violation(before, after);
                    continue;
                }
                stack.insert(stack.end(), state.preds[before].begin(), state.preds[before].end());
            }
        }
    } else {
        for (const auto before : state.posts.GetKeys()) {
            if (state.posts[before].empty()) continue;
            const std::size_t before_pos = order.GetPosition(before);
            for (const T& after : state.posts[before]) {
                if (order.GetPosition(after) < before_pos) [[unlikely]]
                    throw_violation(before, after);
            }
        }
    }
}

}  // namespace detail

/**
 * @brief 要素の並びが守る関係 (前後関係)。PermutationMoveRules / SequenceMoveRules の relations に渡す。
 * @note コピーは状態を共有する。渡した先が共有所有権を保持するため、呼び出し側の値が
 *   スコープを抜けても状態は生存する。
 * @note スレッド安全性: 構築後は const 操作の並列呼び出しが安全。
 */
template <raden::util::StrongIdType T>
class OrderRelations {
   public:
    /**
     * @brief 要素のキー空間と前後関係から関係を構築する。
     * @param key_space 渡した先のモデルとの照合に用いる。
     * @param precedences 辺 (before, after) は before が after より前に並ぶことを表す。
     * @throws raden::util::Exception キー空間が空の場合、前後関係の範囲外指定・自己ループ・双方向指定が
     *   ある場合、または前後関係に循環がある場合。
     * @complexity 前後関係が無い場合 O(N)。ある場合は時間 O(N log N + E + m × (m + E) / 64)、空間 m² ビット
     *   (N はキー空間のサイズ、m は前後関係に現れる要素数、E は前後関係の辺数)。全要素が前後関係に現れる上端
     *   N = 10⁵ で約 1.2 GiB。
     *   想定規模は要素数 N = 10〜10⁵ (典型 10³)、辺数 E = 0〜10 × N (典型 N)。
     */
    explicit OrderRelations(const KeySpace<T>& key_space, const std::set<std::pair<T, T>>& precedences = {}) {
        if (key_space.empty()) [[unlikely]] {
            throw raden::util::Exception("要素のキー空間が空です。");
        }
        const std::size_t size = key_space.size();

        detail::OrderRelationsState<T> state;
        state.model_id = key_space.GetModelId();
        state.size = size;
        state.preds = raden::util::IdVector<T, std::vector<T>>(size);
        state.posts = raden::util::IdVector<T, std::vector<T>>(size);

        if (!precedences.empty()) {
            state.edges = detail::NormalizePrecedenceEdges(precedences, size);
            state.is_dependency = true;
            for (const auto& [before, after] : state.edges) {
                state.posts[before].push_back(after);
                state.preds[after].push_back(before);
            }

            std::vector<T> identity;
            identity.reserve(size);
            for (std::size_t i = 0; i < size; ++i) identity.push_back(T::FromIndex(i));
            const detail::TopologicalOrder<T> topological =
                detail::BuildTopologicalOrder(identity, state.edges, size, 0);

            detail::BuildReachable(state, topological.order);
        }

        state_ = std::make_shared<const detail::OrderRelationsState<T>>(std::move(state));
    }

    /**
     * @brief before が after より必ず前に来ることが前後関係から導かれるかを返す。
     * @return before == after の場合は false。
     * @pre 前後関係がある場合、before と after が要素のキー空間内にあること。Release では検査しない。
     * @throws raden::util::Exception (Debug 限定) 前後関係があり、before か after が要素のキー空間外の場合。
     * @complexity O(1)。
     */
    bool Precedes(const T& before, const T& after) const { return state_->Reaches(before, after); }

   private:
    friend struct detail::OrderRelationsAccess;

    std::shared_ptr<const detail::OrderRelationsState<T>> state_;
};

}  // namespace raden::cbls

#endif  // RADEN_CBLS_ORDER_RELATIONS_H
