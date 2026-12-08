#ifndef NACRE_CBLS_ROUTE_H
#define NACRE_CBLS_ROUTE_H

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

#include "nacre/cbls/detail/aggregate_guards.h"
#include "nacre/cbls/detail/aux_table_role.h"
#include "nacre/cbls/detail/container_lift.h"
#include "nacre/cbls/detail/output_array.h"
#include "nacre/cbls/detail/select_keys.h"
#include "nacre/cbls/membership_op.h"
#include "nacre/cbls/model.h"
#include "nacre/cbls/ordered_container.h"
#include "nacre/cbls/permutation.h"
#include "nacre/cbls/sequence.h"
#include "nacre/definition.h"
#include "nacre/util/exception.h"

namespace nacre::cbls {

namespace detail {

enum class RouteTopology { kTour, kPath };

template <RouteTopology Topology>
constexpr std::string_view RouteTopologyTag() {
    return Topology == RouteTopology::kTour ? "tour" : "path";
}

template <class C>
struct RouteContainerTraits {
    static constexpr bool kValid = false;
    using key_type = void;
};
template <OrderedContainer C>
struct RouteContainerTraits<C> {
    static constexpr bool kValid = true;
    using key_type = typename C::value_type;
};

template <class C>
concept RouteContainer = RouteContainerTraits<C>::kValid;

template <class C>
using RouteKeyT = typename RouteContainerTraits<C>::key_type;

template <class Container, class Key>
concept RouteContainerOf = RouteContainer<Container> && std::same_as<RouteKeyT<Container>, Key>;

template <bool kFull, class T, class Ref>
void WriteEdgeCost(VarAccessor& va, const Ref& edge_ref, const T& cost, WrappingSum<T>& total) {
    if constexpr (kFull) {
        total.Add(cost);
    } else {
        total.Apply(va.GetValue(edge_ref), cost);
    }
    va.SetValue(edge_ref, cost);
}

template <RouteTopology Topology, bool kFull, class Step, class View, class Refs>
void WriteEdgeCosts(VarAccessor& va, const Step& step, const View& tour, const std::size_t start,
                    const std::size_t count, Refs& edge_refs, WrappingSum<typename Step::value_type>& total) {
    using Key = typename Step::key_type;
    using T = typename Step::value_type;
    const std::size_t tour_len = tour.size();
    const std::size_t last = tour_len - 1;
    const std::size_t straight_end = std::min(start + count, last);
    Key from = tour.At(start);
    for (std::size_t i = start; i < straight_end; ++i) {
        const Key to = tour.At(i + 1);
        WriteEdgeCost<kFull>(va, edge_refs[from], step.Next(from, to), total);
        from = to;
    }
    if (start + count > last) {
        if constexpr (Topology == RouteTopology::kPath) {
            WriteEdgeCost<kFull>(va, edge_refs[from], T{}, total);
        } else {
            Key to = tour.At(0);
            WriteEdgeCost<kFull>(va, edge_refs[from], step.Next(from, to), total);
            const std::size_t wrapped = start + count - tour_len;
            from = to;
            for (std::size_t i = 0; i < wrapped; ++i) {
                to = tour.At(i + 1);
                WriteEdgeCost<kFull>(va, edge_refs[from], step.Next(from, to), total);
                from = to;
            }
        }
    }
}

template <nacre::util::StrongIdType Key, class T>
struct EdgeCostStep {
    using key_type = Key;
    using value_type = T;

    const nacre::util::IdVector<Key, nacre::util::IdVector<Key, T>>& matrix;

    T First(Key) const { return T{}; }
    T Next(const Key prev, const Key cur) const { return matrix[prev][cur]; }
};

template <nacre::util::StrongIdType Key, nacre::util::StrongIdType Loc, class T>
struct MappedEdgeCostStep {
    using key_type = Key;
    using value_type = T;

    const nacre::util::IdVector<Key, Loc>& loc_of;
    const nacre::util::IdVector<Loc, nacre::util::IdVector<Loc, T>>& matrix;

    T First(Key) const { return T{}; }
    T Next(const Key prev, const Key cur) const { return matrix[loc_of[prev]][loc_of[cur]]; }
};

template <class Route>
auto RouteElemAt(const Route& route, const std::size_t i) {
    if constexpr (requires { route.At(i); }) {
        return route.At(i);
    } else {
        return route[i];
    }
}

template <class Route>
auto RouteOrderView(const Route& route) {
    if constexpr (requires { route.At(std::size_t{}); }) {
        return route;
    } else {
        return ContainerKeysView<Route>{&route};
    }
}

template <nacre::util::StrongIdType Key, class T>
struct RoutePrefix {
    template <class Route>
    static std::size_t AffectedStart(const Route& route, const std::size_t route_len) {
        return std::min(RouteOrderView(route).OrderAffectedRange().min_index, route_len - 1);
    }

    template <class Step, class Route, class Refs>
    static void Rewrite(VarAccessor& va, const Route& route, Refs& cumulative_refs, std::size_t start,
                        const Step& step) {
        const std::size_t route_len = route.size();
        WrappingSum<T> running;
        T value{};
        if (start == 0) {
            running = WrappingSum<T>(step.First(RouteElemAt(route, 0)));
            value = running.Get();
            va.SetValue(cumulative_refs[RouteElemAt(route, 0)], value);
            start = 1;
        } else {
            value = va.GetValue(cumulative_refs[RouteElemAt(route, start - 1)]);
            running = WrappingSum<T>(value);
        }
        Key prev = RouteElemAt(route, start - 1);
        for (std::size_t i = start; i < route_len; ++i) {
            const Key cur = RouteElemAt(route, i);
            running.Add(step.Next(prev, cur));
            value = running.Get();
            va.SetValue(cumulative_refs[cur], value);
            prev = cur;
        }
        CheckFiniteResult(value, "経路順の前置累積の結果");
    }
};

template <RouteTopology Topology>
std::pair<std::size_t, std::size_t> EdgeRewriteSpan(const AffectedIndexRange range, const std::size_t len) {
    const std::size_t min_idx = std::min(range.min_index, len - 1);
    const std::size_t max_idx = std::min(range.max_index, len - 1);
    if constexpr (Topology == RouteTopology::kPath) {
        const std::size_t start = (min_idx == 0) ? 0 : min_idx - 1;
        return {start, max_idx - start + 1};
    } else {
        return {(min_idx + len - 1) % len, std::min(max_idx - min_idx + 2, len)};
    }
}

template <RouteTopology Topology, class Step, class... Tables>
struct DistanceCore {
    using Key = typename Step::key_type;
    using T = typename Step::value_type;
    static constexpr std::size_t kCellOutputs = 1;
    static constexpr bool kReadsOrder = true;

    std::tuple<std::shared_ptr<const Tables>...> tables;

    template <class View>
    T Value(const View& route) const {
        WrappingSum<T> acc;
        const std::size_t len = route.size();
        if (len != 0) {
            const Step step = MakeStep();
            for (std::size_t i = 0; i + 1 < len; ++i) acc.Add(step.Next(route.At(i), route.At(i + 1)));
            if constexpr (Topology == RouteTopology::kTour) acc.Add(step.Next(route.At(len - 1), route.At(0)));
        }
        const T total = acc.Get();
        CheckFiniteResult(total, "経路の総距離");
        return total;
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& edges = std::get<1>(outs)[k];
        for (const Key v : edges.GetKeys()) va.SetValue(edges[v], T{});
        WriteAll(va, k, outs, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        const auto& route = block.keys;
        if (!route.OrderTouched()) return;
        auto& edges = std::get<1>(outs)[k];
        WrappingSum<T> acc(va.GetValue(std::get<0>(outs)[k]));
        route.ForEachMembershipChange([](Key) {},
                                      [&](const Key elem) { WriteEdgeCost<false>(va, edges[elem], T{}, acc); });
        const std::size_t len = route.size();
        if (len != 0) {
            const auto [start, count] = EdgeRewriteSpan<Topology>(route.OrderAffectedRange(), len);
            WriteEdgeCosts<Topology, false>(va, MakeStep(block), route, start, count, edges, acc);
        }
        const T total = acc.Get();
        CheckFiniteResult(total, "経路の総距離");
        va.SetValue(std::get<0>(outs)[k], total);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Replace(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        if (AuxTablesSwitched(block)) {
            Clear(va, k, outs, works, block);
            Build(va, k, outs, works, block);
            return;
        }
        Update(va, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Build(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        WriteAll(va, k, outs, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Clear(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& edges = std::get<1>(outs)[k];
        block.keys.ForEachAtStart([&](const Key v) { va.SetValue(edges[v], T{}); });
        va.SetValue(std::get<0>(outs)[k], T{});
    }
    template <class BlockKey, class Outs, class Works>
    void Reset(VarAccessor& va, const BlockKey k, Outs& outs, const Works&) const {
        auto& edges = std::get<1>(outs)[k];
        for (const Key v : edges.GetKeys()) va.SetValue(edges[v], T{});
        va.SetValue(std::get<0>(outs)[k], T{});
    }

   private:
    Step MakeStep() const {
        return std::apply([](const auto&... ptrs) { return Step{*ptrs...}; }, tables);
    }
    template <class Block>
    Step MakeStep(const Block& block) const {
        return std::apply([](const auto&... table) { return Step{table...}; }, AuxTablesOf(block, tables));
    }
    template <class BlockKey, class Outs, class Block>
    void WriteAll(VarAccessor& va, const BlockKey k, Outs& outs, const Block& block) const {
        const auto& route = block.keys;
        WrappingSum<T> acc;
        if (route.size() != 0) {
            WriteEdgeCosts<Topology, true>(va, MakeStep(block), route, 0, route.size(), std::get<1>(outs)[k], acc);
        }
        const T total = acc.Get();
        CheckFiniteResult(total, "経路の総距離");
        va.SetValue(std::get<0>(outs)[k], total);
    }
};

template <class X>
using RouteInputKeyT = typename ContainerKeyPolicyT<X>::key_type;

template <class X, class Matrices>
using RouteMatrixArg = AuxTableArg<Matrices, SquareConstMatrixOf, RouteInputKeyT<X>>;

template <class X, class LocOf>
using RouteLocationArg = AuxTableArg<LocOf, ConstTableOf, RouteInputKeyT<X>>;

template <class X, class LocOf>
using RouteLocT = typename RouteLocationArg<X, LocOf>::elem_type;

template <class X, class Matrices>
concept RouteDistanceArgs =
    OrderedContainerArgument<X> && AuxTableFor<Matrices, SquareConstMatrixOf, RouteInputKeyT<X>>;

template <class X, class LocOf, class Matrices>
concept RouteMappedDistanceArgs = OrderedContainerArgument<X> && AuxTableFor<LocOf, ConstTableOf, RouteInputKeyT<X>> &&
                                  nacre::util::StrongIdType<RouteLocT<X, LocOf>> &&
                                  AuxTableFor<Matrices, SquareConstMatrixOf, RouteLocT<X, LocOf>>;

template <RouteTopology Topology>
constexpr std::string_view DistanceLabel() {
    return Topology == RouteTopology::kTour ? "tour_distance" : "path_distance";
}

template <RouteTopology Topology, ContainerArgument X, class Matrices>
auto LiftDistance(Model& model, const X& routes, const Matrices& dist_matrices) {
    using Key = RouteInputKeyT<X>;
    using Arg = RouteMatrixArg<X, Matrices>;
    RequireIndexedAuxTable<Arg>();
    using T = typename Arg::elem_type;
    using Matrix = typename Arg::raw_table;
    using Step = EdgeCostStep<Key, T>;
    using Core = DistanceCore<Topology, Step, Matrix>;
    auto matrices = DecomposeAuxTable(model, dist_matrices);
    const std::size_t max_elem = model.GetKeySpace<Key>().size();
    const auto states = std::tuple{LiftedStateArray<Key, T>{"edge", max_elem}};
    return LiftContainerWithTables(
        routes,
        [&](auto cell_refs, const InternedConstant<Matrix>& matrix) {
            return LiftContainer<T, decltype(cell_refs)::value>(model, DistanceLabel<Topology>(), routes,
                                                                Core{{matrix.value}}, states, matrix.id);
        },
        [&](auto selection) {
            return LiftContainerAs(model, DistanceLabel<Topology>(), routes, std::move(selection), ScalarOutput<T>{},
                                   Core{}, states);
        },
        std::move(matrices));
}

template <RouteTopology Topology, ContainerArgument X, class LocOf, class Matrices>
auto LiftMappedDistance(Model& model, const X& routes, const LocOf& loc_of, const Matrices& dist_matrices) {
    using Key = RouteInputKeyT<X>;
    using LocArg = RouteLocationArg<X, LocOf>;
    using Loc = typename LocArg::elem_type;
    using MatrixArg = AuxTableArg<Matrices, SquareConstMatrixOf, Loc>;
    RequireIndexedAuxTable<LocArg>();
    RequireIndexedAuxTable<MatrixArg>();
    using T = typename MatrixArg::elem_type;
    using Locations = typename LocArg::raw_table;
    using Matrix = typename MatrixArg::raw_table;
    using Step = MappedEdgeCostStep<Key, Loc, T>;
    using Core = DistanceCore<Topology, Step, Locations, Matrix>;
    auto locations = DecomposeAuxTable(model, loc_of);
    auto matrices = DecomposeAuxTable(model, dist_matrices);
    const std::size_t max_elem = model.GetKeySpace<Key>().size();
    const auto states = std::tuple{LiftedStateArray<Key, T>{"edge", max_elem}};
    return LiftContainerWithTables(
        routes,
        [&](auto cell_refs, const InternedConstant<Locations>& location, const InternedConstant<Matrix>& matrix) {
            return LiftContainer<T, decltype(cell_refs)::value>(model, DistanceLabel<Topology>(), routes,
                                                                Core{{location.value, matrix.value}}, states,
                                                                location.id, matrix.id);
        },
        [&](auto selection) {
            return LiftContainerAs(model, DistanceLabel<Topology>(), routes, std::move(selection), ScalarOutput<T>{},
                                   Core{}, states);
        },
        std::move(locations), std::move(matrices));
}

struct OffsetSpan {
    std::size_t first = 0;
    std::size_t count = 0;
    std::size_t shift = 0;
    std::size_t lo = 0;
    std::size_t hi = 0;
    std::size_t end = 0;
};

template <RouteTopology Topology, class Route>
OffsetSpan OffsetWriteSpan(const Route& route, const std::ptrdiff_t offset, const bool full) {
    constexpr bool kIsTour = (Topology == RouteTopology::kTour);
    const std::size_t route_len = route.size();
    OffsetSpan span;

    std::size_t min_idx = 0;
    std::size_t max_idx = 0;
    if (full) [[unlikely]] {
        if (route_len == 0) return span;
        max_idx = route_len - 1;
    } else {
        if (route_len == 0 || !RouteOrderView(route).OrderTouched()) return span;
        const AffectedIndexRange range = RouteOrderView(route).OrderAffectedRange();
        min_idx = std::min(range.min_index, route_len - 1);
        max_idx = std::min(range.max_index, route_len - 1);
    }

    if constexpr (kIsTour) {
        const auto signed_len = static_cast<std::ptrdiff_t>(route_len);
        span.shift = static_cast<std::size_t>(((offset % signed_len) + signed_len) % signed_len);
        span.count = route_len;
        if (!full) {
            const std::size_t prev_len = RouteOrderView(route).SizeAtStart();
            const std::size_t reach =
                offset < 0 ? std::size_t{0} - static_cast<std::size_t>(offset) : static_cast<std::size_t>(offset);
            bool forward = true;
            std::size_t widen = route_len;
            if (prev_len == route_len) {
                forward = (span.shift <= route_len - span.shift);
                widen = std::min(span.shift, route_len - span.shift);
            } else if (reach < std::min(prev_len, route_len)) {
                forward = (offset >= 0);
                widen = reach;
            }
            span.first = forward ? (min_idx + route_len - widen % route_len) % route_len : min_idx;
            span.count = std::min(max_idx - min_idx + 1 + widen, route_len);
        }
    } else {
        const auto signed_len = static_cast<std::ptrdiff_t>(route_len);
        auto first = static_cast<std::ptrdiff_t>(min_idx);
        auto last = static_cast<std::ptrdiff_t>(max_idx);
        if (!full) {
            first = std::max<std::ptrdiff_t>(first - std::max<std::ptrdiff_t>(offset, 0), 0);
            last = std::min(last + std::max<std::ptrdiff_t>(-offset, 0), signed_len - 1);
        }
        const std::ptrdiff_t end = last + 1;
        const std::ptrdiff_t lo = std::clamp(-offset, first, end);
        const std::ptrdiff_t hi = std::clamp(signed_len - offset, lo, end);
        span.first = static_cast<std::size_t>(first);
        span.lo = static_cast<std::size_t>(lo);
        span.hi = static_cast<std::size_t>(hi);
        span.end = static_cast<std::size_t>(end);
    }
    return span;
}

template <RouteTopology Topology, class Route, class Write>
void ForEachOffsetWrite(const Route& route, const std::ptrdiff_t offset, const bool full, Write&& write) {
    using T = std::optional<std::remove_cvref_t<decltype(RouteElemAt(route, 0))>>;
    const OffsetSpan span = OffsetWriteSpan<Topology>(route, offset, full);
    if constexpr (Topology == RouteTopology::kTour) {
        const std::size_t route_len = route.size();
        std::size_t i = span.first;
        std::size_t j = span.first + span.shift;
        if (j >= route_len) j -= route_len;
        for (std::size_t n = 0; n < span.count; ++n) {
            write(RouteElemAt(route, i), T{RouteElemAt(route, j)});
            if (++i == route_len) i = 0;
            if (++j == route_len) j = 0;
        }
    } else {
        for (std::size_t i = span.first; i < span.lo; ++i) write(RouteElemAt(route, i), T{});
        std::size_t j = static_cast<std::size_t>(static_cast<std::ptrdiff_t>(span.lo) + offset);
        for (std::size_t i = span.lo; i < span.hi; ++i, ++j) write(RouteElemAt(route, i), T{RouteElemAt(route, j)});
        for (std::size_t i = span.hi; i < span.end; ++i) write(RouteElemAt(route, i), T{});
    }
}

template <class Step, class... Tables>
struct CumulativeCore {
    using Key = typename Step::key_type;
    using T = typename Step::value_type;
    using Prefix = RoutePrefix<Key, T>;
    static constexpr std::size_t kCellOutputs = 1;
    static constexpr bool kReadsOrder = true;

    std::tuple<std::shared_ptr<const Tables>...> tables;
    std::size_t max_elem;

    template <class View>
    nacre::util::IdVector<Key, T> Value(const View& route) const {
        nacre::util::IdVector<Key, T> values(max_elem, T{});
        const std::size_t len = route.size();
        if (len == 0) return values;
        const Step step = MakeStep();
        WrappingSum<T> running(step.First(route.At(0)));
        T value = running.Get();
        values[route.At(0)] = value;
        for (std::size_t i = 1; i < len; ++i) {
            running.Add(step.Next(route.At(i - 1), route.At(i)));
            value = running.Get();
            values[route.At(i)] = value;
        }
        CheckFiniteResult(value, "経路順の前置累積の結果");
        return values;
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Reset(va, k, outs, works);
        Build(va, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        const auto& route = block.keys;
        auto& cumulative = std::get<0>(outs)[k];
        route.ForEachMembershipChange([](Key) {}, [&](const Key elem) { va.SetValue(cumulative[elem], T{}); });
        const std::size_t len = route.size();
        if (len != 0) Prefix::Rewrite(va, route, cumulative, Prefix::AffectedStart(route, len), MakeStep(block));
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Replace(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        if (AuxTablesSwitched(block)) {
            Clear(va, k, outs, works, block);
            Build(va, k, outs, works, block);
            return;
        }
        Update(va, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Build(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        if (block.keys.size() != 0) Prefix::Rewrite(va, block.keys, std::get<0>(outs)[k], 0, MakeStep(block));
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Clear(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& cumulative = std::get<0>(outs)[k];
        block.keys.ForEachAtStart([&](const Key elem) { va.SetValue(cumulative[elem], T{}); });
    }
    template <class BlockKey, class Outs, class Works>
    void Reset(VarAccessor& va, const BlockKey k, Outs& outs, const Works&) const {
        auto& cumulative = std::get<0>(outs)[k];
        for (const Key elem : cumulative.GetKeys()) va.SetValue(cumulative[elem], T{});
    }

   private:
    Step MakeStep() const {
        return std::apply([](const auto&... ptrs) { return Step{*ptrs...}; }, tables);
    }
    template <class Block>
    Step MakeStep(const Block& block) const {
        return std::apply([](const auto&... table) { return Step{table...}; }, AuxTablesOf(block, tables));
    }
};

template <RouteTopology Topology, nacre::util::StrongIdType Key>
struct OffsetCore {
    using T = std::optional<Key>;
    static constexpr std::size_t kCellOutputs = 1;
    static constexpr bool kReadsOrder = true;

    std::ptrdiff_t offset;
    std::size_t max_elem;

    template <class View>
    nacre::util::IdVector<Key, T> Value(const View& route) const {
        nacre::util::IdVector<Key, T> values(max_elem);
        ForEachOffsetWrite<Topology>(route, offset, true, [&](const Key elem, const T value) { values[elem] = value; });
        return values;
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Reset(va, k, outs, works);
        Build(va, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& targets = std::get<0>(outs)[k];
        block.keys.ForEachMembershipChange([](Key) {}, [&](const Key elem) { va.SetValue(targets[elem], T{}); });
        ForEachOffsetWrite<Topology>(block.keys, offset, false,
                                     [&](const Key elem, const T value) { va.SetValue(targets[elem], value); });
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Replace(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Update(va, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Build(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& targets = std::get<0>(outs)[k];
        ForEachOffsetWrite<Topology>(block.keys, offset, true,
                                     [&](const Key elem, const T value) { va.SetValue(targets[elem], value); });
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Clear(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& targets = std::get<0>(outs)[k];
        block.keys.ForEachAtStart([&](const Key elem) { va.SetValue(targets[elem], T{}); });
    }
    template <class BlockKey, class Outs, class Works>
    void Reset(VarAccessor& va, const BlockKey k, Outs& outs, const Works&) const {
        auto& targets = std::get<0>(outs)[k];
        for (const Key elem : targets.GetKeys()) va.SetValue(targets[elem], T{});
    }
};

template <ContainerArgument X, class Matrices>
auto LiftCumulative(Model& model, const X& routes, const Matrices& dist_matrices) {
    using Key = RouteInputKeyT<X>;
    using Arg = RouteMatrixArg<X, Matrices>;
    RequireIndexedAuxTable<Arg>();
    using T = typename Arg::elem_type;
    using Matrix = typename Arg::raw_table;
    using Step = EdgeCostStep<Key, T>;
    using Core = CumulativeCore<Step, Matrix>;
    auto matrices = DecomposeAuxTable(model, dist_matrices);
    const std::size_t max_elem = model.GetKeySpace<Key>().size();
    return LiftContainerWithTables(
        routes,
        [&](auto cell_refs, const InternedConstant<Matrix>& matrix) {
            return LiftContainerArray<Key, T, decltype(cell_refs)::value>(model, "cumulative_distance", routes,
                                                                          max_elem, Core{{matrix.value}, max_elem},
                                                                          std::tuple{}, matrix.id);
        },
        [&](auto selection) {
            return LiftContainerAs(model, "cumulative_distance", routes, std::move(selection),
                                   ArrayOutput<Key, T>{max_elem}, Core{{}, max_elem}, std::tuple{});
        },
        std::move(matrices));
}

template <ContainerArgument X, class LocOf, class Matrices>
auto LiftMappedCumulative(Model& model, const X& routes, const LocOf& loc_of, const Matrices& dist_matrices) {
    using Key = RouteInputKeyT<X>;
    using LocArg = RouteLocationArg<X, LocOf>;
    using Loc = typename LocArg::elem_type;
    using MatrixArg = AuxTableArg<Matrices, SquareConstMatrixOf, Loc>;
    RequireIndexedAuxTable<LocArg>();
    RequireIndexedAuxTable<MatrixArg>();
    using T = typename MatrixArg::elem_type;
    using Locations = typename LocArg::raw_table;
    using Matrix = typename MatrixArg::raw_table;
    using Step = MappedEdgeCostStep<Key, Loc, T>;
    using Core = CumulativeCore<Step, Locations, Matrix>;
    auto locations = DecomposeAuxTable(model, loc_of);
    auto matrices = DecomposeAuxTable(model, dist_matrices);
    const std::size_t max_elem = model.GetKeySpace<Key>().size();
    return LiftContainerWithTables(
        routes,
        [&](auto cell_refs, const InternedConstant<Locations>& location, const InternedConstant<Matrix>& matrix) {
            return LiftContainerArray<Key, T, decltype(cell_refs)::value>(
                model, "cumulative_distance", routes, max_elem, Core{{location.value, matrix.value}, max_elem},
                std::tuple{}, location.id, matrix.id);
        },
        [&](auto selection) {
            return LiftContainerAs(model, "cumulative_distance", routes, std::move(selection),
                                   ArrayOutput<Key, T>{max_elem}, Core{{}, max_elem}, std::tuple{});
        },
        std::move(locations), std::move(matrices));
}

template <RouteTopology Topology>
constexpr std::string_view OffsetLabel() {
    return Topology == RouteTopology::kTour ? "tour_offset" : "path_offset";
}

template <RouteTopology Topology, ContainerArgument X>
auto LiftOffset(Model& model, const X& routes, std::ptrdiff_t offset) {
    static_assert(
        !IsVarArrayV<X> && !IsConstArrayV<X>,
        "容器の配列は添字で引いて渡してください (TourOffset(model, routes[t], 1) など。t = model.Each<Key>())。");
    using Key = typename ContainerKeyPolicyT<X>::key_type;
    using T = std::optional<Key>;
    const std::size_t max_elem = model.GetKeySpace<Key>().size();
    CheckContainerKeySpace(model, routes, max_elem);
    const auto key_count = static_cast<std::ptrdiff_t>(max_elem);
    if constexpr (Topology == RouteTopology::kTour && PermutationContainer<ContainerOfArgT<X>>) {
        if (key_count > 0) offset = ((offset % key_count) + key_count) % key_count;
    } else if constexpr (Topology == RouteTopology::kPath) {
        if (offset <= -key_count || offset >= key_count) offset = key_count;
    }
    const std::string_view label = offset == 0 ? OffsetLabel<RouteTopology::kTour>() : OffsetLabel<Topology>();
    return LiftContainerArray<Key, T>(model, label, routes, max_elem, OffsetCore<Topology, Key>{offset, max_elem},
                                      std::tuple{}, offset);
}
}  // namespace detail

/**
 * @brief 巡回路 (閉路) の総距離を差分更新する不変量ノードを登録する。
 * @note 末尾頂点から先頭頂点へ戻る辺を含む。定数の経路はノードを作らず定数で返す。
 * @note 同一の主入力かつ同一 `dist_matrices` 内容で複数回呼んでもノード登録をスキップし既存の変数を返す。
 * @note 値は `Sum(model, dist[t][next[t]])` (next = `TourOffset(model, tour_var, 1)`) と同じ。
 * @tparam X Sequence 系の容器は疎キー (要素が [0, max_elem) の任意部分集合) で、登録後の Insert/Erase による
 *         可変長変化も許容する。
 * @tparam Matrices 共有 1 枚の `ConstArray<Key, ConstArray<Key, T>>` (T は距離値型) か、入れ子の定数配列を前の軸から
 *         引いた形 (`mats[t]` など)。単一の主入力に位置の添字で引いた行列を添えると、位置ごとの総距離の配列を返す。
 * @param dist_matrices dist_matrix[i][j] は頂点 i から j への距離。
 * @return 単一の主入力なら巡回路総距離を保持する変数 (定数の経路なら定数)、配列なら位置ごとの総距離の
 *         `VarArray<位置, T>` (束縛が動く配列 (`xs[a[t]]` など) はセルの出力への参照 `CellRefArray`)。
 * @pre `T{}` が距離の加法単位元 (ゼロ寄与) であること。
 * @post 返した変数は現ツアー (コンテナに実在する頂点の巡回順) の各後続辺コストの総和を保持する。
 *       辺は末尾→先頭を含む tour_len 本。tour_len == 0 のとき T{}。
 * @throws nacre::util::Exception 距離行列が未発行か別モデルの定数配列の場合。行列を引く添字の位置の数が経路の配列
 *         の大きさと一致しない場合。要素のキー空間が未宣言の場合。主入力の変数が未登録の場合。
 * @throws nacre::util::Exception (Debug 限定) 伝播で書く総距離が整数の値型に収まらない場合、または浮動小数の
 *         総距離が非有限 (NaN / ±Inf) の場合。
 * @complexity 登録 O(max_elem) (束縛で替わる形と配列はセルまたは位置ごとに O(max_elem))、初回 O(tour_len)
 *             (Sequence は O(max_elem))、差分更新 O(max_idx - min_idx) (Sequence は erase 件数が加わる)。
 *             束縛で経路が替わる形は、組の作り直し (組の数が位置の数を超えるとき) で O(新旧の経路長)。
 *             想定規模は地点数 max_elem = 10²〜3 × 10⁴ (典型 10³〜10⁴)、
 *             経路長 tour_len = 1〜max_elem (典型 max_elem、複数経路では 1〜10³ で典型 10〜10²)、
 *             影響区間の幅 max_idx - min_idx = 1〜tour_len (典型 数件、一様な手では tour_len/3)。
 * @note メモリは位置ごとに O(max_elem) 変数 (位置の数 10³、max_elem = 3 × 10⁴ で 10 GB 前後)。位置ごとの行列
 *   `mats[t]` は位置の数 × max_elem² を持つ。
 */
template <detail::OrderedContainerArgument X, class Matrices>
    requires detail::RouteDistanceArgs<X, Matrices>
auto TourDistance(Model& model, const X& tours, const Matrices& dist_matrices) {
    return detail::LiftDistance<detail::RouteTopology::kTour>(model, tours, dist_matrices);
}

/**
 * @brief 要素 → 地点の写像を経て地点の距離行列を引く形で、巡回路の総距離を差分更新する不変量ノードを登録する。
 * @note 辺 (from → to) のコストは `dist_matrix[loc_of[from]][loc_of[to]]`。同じ写像と同じ行列での再呼び出しは既存の
 *   変数を返す。主入力の形の受け方は直接添字する版と同じ。
 * @tparam LocOf 共有 1 枚の `ConstArray<Key, Loc>` (Loc は地点のキー型) か、入れ子の定数配列を引いた形
 *         (`locs[t]` など)。
 * @tparam Matrices 共有 1 枚の `ConstArray<Loc, ConstArray<Loc, T>>` か、入れ子の定数配列を引いた形。写像と別のキーで
 *         引いてよい。
 * @param dist_matrices dist_matrix[a][b] は地点 a から b への距離。
 * @return 直接添字する版と同じ。
 * @pre `T{}` が距離の加法単位元 (ゼロ寄与) であること (直接添字する版と同じ)。
 * @post 返した変数は現ツアーの各後続辺の `dist_matrix[loc_of[from]][loc_of[to]]` の総和を保持する。
 * @throws nacre::util::Exception 写像か行列が未発行か別モデルの定数配列の場合 (登録時)。写像か行列を引く添字の
 *         位置の数が経路の配列の大きさと一致しない場合。要素のキー空間が未宣言の場合。主入力の変数が未登録の場合。
 * @throws nacre::util::Exception (Debug 限定) 直接添字する版と同じ伝播時の送出。
 * @complexity 登録・評価は直接添字する版と同じ。
 */
template <detail::OrderedContainerArgument X, class LocOf, class Matrices>
    requires detail::RouteMappedDistanceArgs<X, LocOf, Matrices>
auto TourDistance(Model& model, const X& tours, const LocOf& loc_of, const Matrices& dist_matrices) {
    return detail::LiftMappedDistance<detail::RouteTopology::kTour>(model, tours, loc_of, dist_matrices);
}

/**
 * @brief 開経路の総距離を差分更新する不変量ノードを登録する。
 * @note 末尾頂点は後続辺を持たない。主入力の形の受け方・距離行列の渡し方・冪等性は `TourDistance` と同じ。
 * @note 値は `Sum(model, dist[t][next[t]])` (next = `PathOffset(model, route_var, 1)`) と同じ。
 * @param dist_matrices dist_matrix[i][j] は頂点 i から j への距離。
 * @return 単一の主入力なら開経路総距離を保持する変数 (定数の経路なら定数)、配列なら位置ごとの総距離の
 *         `VarArray<位置, T>` (束縛が動く配列 (`xs[a[t]]` など) はセルの出力への参照 `CellRefArray`)。
 * @pre `T{}` が距離の加法単位元 (ゼロ寄与) であること。
 * @post 返した変数は現経路 (コンテナに実在する頂点の並び順) の先頭から末尾までの距離を保持する。
 *       辺は tour_len - 1 本。tour_len <= 1 のとき T{}。
 * @throws nacre::util::Exception `TourDistance` に準ずる。
 * @complexity `TourDistance` に準ずる。
 */
template <detail::OrderedContainerArgument X, class Matrices>
    requires detail::RouteDistanceArgs<X, Matrices>
auto PathDistance(Model& model, const X& routes, const Matrices& dist_matrices) {
    return detail::LiftDistance<detail::RouteTopology::kPath>(model, routes, dist_matrices);
}

/**
 * @brief 要素 → 地点の写像を経て地点の距離行列を引く形で、開経路の総距離を差分更新する不変量ノードを登録する。
 * @note 辺のコスト・冪等性・主入力の形の受け方は `TourDistance` の写像版と同じ。末尾頂点は後続辺を持たない。
 * @return `PathDistance` (直接添字する版) と同じ。
 * @post 返した変数は現経路の先頭から末尾までの `dist_matrix[loc_of[from]][loc_of[to]]` の総和を保持する。
 * @throws nacre::util::Exception `TourDistance` の写像版に準ずる。
 * @complexity `TourDistance` の写像版に準ずる。
 */
template <detail::OrderedContainerArgument X, class LocOf, class Matrices>
    requires detail::RouteMappedDistanceArgs<X, LocOf, Matrices>
auto PathDistance(Model& model, const X& routes, const LocOf& loc_of, const Matrices& dist_matrices) {
    return detail::LiftMappedDistance<detail::RouteTopology::kPath>(model, routes, loc_of, dist_matrices);
}

/**
 * @brief 巡回路 (閉路) の各要素について、位置が offset だけ離れた要素を差分維持する不変量ノードを登録する。
 * @note 同じ写像になる呼び出しはノード登録をスキップし、既存の変数を返す。変数の Permutation では、経路長を法として
 *   合同な offset がこれに当たる。
 * @note 定数の経路はノードを作らず定数配列で返す。キーが「無」の経路は空の経路として扱う。
 * @param offset 負は前 (より早い位置) の要素。
 * @return 単一の主入力なら要素ごとの offset 先の要素の変数配列 `VarArray<Key, std::optional<Key>>` (キー空間全体。
 *   定数の経路なら `ConstArray`)、経路の配列なら `VarArray<位置, VarArray<Key, std::optional<Key>>>`
 *   (束縛が動く配列 (`xs[a[t]]` など) はセルの出力への参照 `CellRefArray`)。
 * @pre 主入力が派生変数の順列 (配列のメンバー・キーで差し替わる候補を含む) なら、どれも長さが要素のキー空間の大きさと
 *   等しいこと。登録時に照合しない。
 * @post 経路に居る要素 e (位置 i) の出力は route[(i + offset) mod route.size()]。経路に居ない要素の出力は nullopt。
 * @throws nacre::util::Exception 主入力の変数が未登録の場合。要素のキー空間が未宣言の場合 (変数の経路を含む)。
 *   主入力の順列 (派生変数の順列は除く) の長さが要素のキー空間の大きさと違う場合。
 * @complexity 初回は Permutation で O(経路長)、Sequence で O(max_elem)。
 *   差分更新は O(min(max_idx - min_idx + |offset|, 経路長))。Sequence では O(操作件数) が加わり、
 *   経路長が変わる伝播で |offset| が経路長以上なら O(経路長)。
 *   想定規模は要素数 max_elem = 10〜10⁵ (典型 10³〜10⁴)、
 *   経路長 1〜max_elem (典型 max_elem、複数経路では 1〜10³ で典型 10〜10²)、
 *   影響区間の幅 max_idx - min_idx = 1〜経路長 (典型 数件、一様な手では経路長/3)、|offset| は典型 1。
 *   束縛で経路が替わる形は、組の作り直しで O(新旧の経路長) が加わる。
 */
template <detail::OrderedContainerArgument X>
auto TourOffset(Model& model, const X& routes, const std::ptrdiff_t offset) {
    return detail::LiftOffset<detail::RouteTopology::kTour>(model, routes, offset);
}

/**
 * @brief 開経路の各要素について、位置が offset だけ離れた要素を差分維持する不変量ノードを登録する。
 * @note 同じ写像になる呼び出しはノード登録をスキップし、既存の変数を返す。|offset| がキー空間サイズ以上の
 *   呼び出しは、すべてこれに当たる。主入力の形ごとの受け方は `TourOffset` と同じ。
 * @param offset 負は前 (より早い位置) の要素。
 * @return `TourOffset` と同じ形。
 * @pre `TourOffset` に準ずる。
 * @post 経路に居る要素 e (位置 i) の出力は、0 <= i + offset < route.size() なら route[i + offset]、それ以外は
 *   nullopt。経路に居ない要素の出力は nullopt。
 * @throws nacre::util::Exception `TourOffset` に準ずる。
 * @complexity `TourOffset` に準ずる。
 */
template <detail::OrderedContainerArgument X>
auto PathOffset(Model& model, const X& routes, const std::ptrdiff_t offset) {
    return detail::LiftOffset<detail::RouteTopology::kPath>(model, routes, offset);
}

/**
 * @brief 経路の並び順に沿った辺コストの前置累積 (到着時刻) を差分更新する不変量ノードを登録する。
 * @note 値は `Cumulative(model, Select(dist[prev[t]][t], route_var))` (prev = `PathOffset(model, route_var, -1)`)
 *   と同じ。
 * @note 同一の主入力かつ同一の距離行列の内容で複数回呼んでもノード登録をスキップし既存の変数を返す。
 * @note 主入力の形の受け方は `TourOffset` と、距離行列の渡し方は `TourDistance` と同じ。定数の経路はノードを作らず
 *   定数配列で返す。キーが「無」の経路は空の経路として扱う。
 * @param dist_matrices dist[i][j] は頂点 i から j への距離。
 * @return 単一の主入力なら要素ごとの累積値の変数配列 `VarArray<Key, T>` (キー空間全体。定数の経路なら `ConstArray`)、
 *   経路の配列なら `VarArray<位置, VarArray<Key, T>>` (束縛が動く配列 (`xs[a[t]]` など) はセルの出力への参照
 * `CellRefArray`)。経路非在の要素は `T{}`。
 * @pre `T{}` が加法単位元 (ゼロ寄与) であること。
 * @post 登録後、伝播ごとに経路上の位置 i の要素について cumulative == Σ_{k=1..i} dist[route[k-1]][route[k]]
 *       が成立する (位置 0 は `T{}`)。
 * @throws nacre::util::Exception 距離行列が未発行か別モデルの定数配列の場合。行列を引く添字の位置の数が経路の配列
 *         の大きさと一致しない場合。要素のキー空間が未宣言の場合。主入力の変数が未登録の場合。
 * @throws nacre::util::Exception (Debug 限定) 伝播で書く累積が整数の値型に収まらない場合、または浮動小数の
 *         累積が非有限 (NaN / ±Inf) の場合。
 * @complexity 登録 O(max_elem) (経路の配列は位置またはセルごとに O(max_elem))、初回 O(max_elem)、
 *             差分更新 O(route_len - min_idx) (Sequence は erase 件数が加わる)。束縛で経路が替わる形は、組の
 *             作り直しで O(新旧の経路長) が加わる。
 *             想定規模は地点数 max_elem = 10²〜3 × 10⁴ (典型 10³〜10⁴)、
 *             経路長 route_len = 1〜max_elem (典型 max_elem、複数経路では 1〜10³ で典型 10〜10²)。
 */
template <detail::OrderedContainerArgument X, class Matrices>
    requires detail::RouteDistanceArgs<X, Matrices>
auto CumulativeDistance(Model& model, const X& routes, const Matrices& dist_matrices) {
    return detail::LiftCumulative(model, routes, dist_matrices);
}

/**
 * @brief 要素 → 地点の写像を経て地点の距離行列を引く形で、経路の並び順に沿った辺コストの前置累積を差分更新する
 *        不変量ノードを登録する。
 * @note 冪等性は `TourDistance` の写像版と、主入力の形ごとの受け方は直接添字する版と同じ。
 * @return 直接添字する版と同じ形。経路非在の要素は `T{}`。
 * @pre `T{}` が加法単位元 (ゼロ寄与) であること。
 * @post 位置 i の要素の累積値は Σ_{k=1..i} dist_matrix[loc_of[route[k-1]]][loc_of[route[k]]] (位置 0 は `T{}`)。
 * @throws nacre::util::Exception 登録時は `TourDistance` の写像版に準ずる。
 * @throws nacre::util::Exception (Debug 限定) 直接添字する版と同じ伝播時の送出。
 * @complexity 登録・評価は直接添字する版と同じ。
 */
template <detail::OrderedContainerArgument X, class LocOf, class Matrices>
    requires detail::RouteMappedDistanceArgs<X, LocOf, Matrices>
auto CumulativeDistance(Model& model, const X& routes, const LocOf& loc_of, const Matrices& dist_matrices) {
    return detail::LiftMappedCumulative(model, routes, loc_of, dist_matrices);
}

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_ROUTE_H
