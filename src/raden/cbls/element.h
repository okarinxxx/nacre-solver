#ifndef RADEN_CBLS_ELEMENT_H
#define RADEN_CBLS_ELEMENT_H

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

#include "raden/cbls/detail/constant_pool.h"
#include "raden/cbls/detail/container_lift.h"
#include "raden/cbls/detail/derived_key_access.h"
#include "raden/cbls/detail/indexed_expr_binding.h"
#include "raden/cbls/detail/zip_array.h"
#include "raden/cbls/diff.h"
#include "raden/cbls/key_space.h"
#include "raden/cbls/membership_op.h"
#include "raden/cbls/model.h"
#include "raden/cbls/select.h"
#include "raden/cbls/set_op.h"
#include "raden/util/exception.h"
#include "raden/util/hash.h"
#include "raden/util/id_vector.h"
#include "raden/util/traits.h"

namespace raden::cbls {

namespace detail {

struct FirstOfKeys {
    static constexpr bool kReadsOrder = true;

    template <class V>
    std::optional<typename V::Key> operator()(const V& keys) const {
        return keys.Front();
    }
};

struct LastOfKeys {
    static constexpr bool kReadsOrder = true;

    template <class V>
    std::optional<typename V::Key> operator()(const V& keys) const {
        return keys.Back();
    }
};

struct SizeOfKeys {
    template <class V>
    std::int64_t operator()(const V& keys) const {
        return static_cast<std::int64_t>(keys.size());
    }
};

template <raden::util::StrongIdType Key, KeyContainer Container>
VarArray<Key, std::int64_t> ContainerSizes(Model& model, raden::util::IdVector<Key, Var<Container>> containers) {
    using Elem = typename Container::value_type;
    return LiftSelectionAs(
        model, "size", MakeSelection(KeyTable<Elem>{}, BlockKeys<Key, Container>{std::move(containers)}),
        ScalarOutput<std::int64_t>{}, ContainerScalarCore<SizeOfKeys, std::int64_t>{SizeOfKeys{}, 0}, std::tuple{});
}

template <class Target>
struct ContainsOfKeys {
    Target target;

    template <class V>
    LiftIfT<bool, raden::util::IsOptionalV<Target>> operator()(const V& keys) const {
        if constexpr (raden::util::IsOptionalV<Target>) {
            return target ? std::optional<bool>{keys.contains(*target)} : std::nullopt;
        } else {
            return keys.contains(target);
        }
    }
};

template <class X>
using ContainerInputElemT = typename ContainerKeyPolicyT<X>::key_type;

}  // namespace detail

/**
 * @brief 容器の先頭要素を追跡する。
 *
 * 容器は単一の容器 (`Var<C>` / `Const<C>`)、容器を単一のキーで引いた葉 (`xs[k]` / `xs[ok]`)、容器の配列を添字や
 * キーの添字付きの式で引いた葉 (`xs[t]` / `cs[t]` / `xs[a[t]]` / `xs[a[b[t]]]` / `m[x][a[t]]` / `m[t][a[t]]`) で渡す。
 * 集合の先頭は最小の要素、順序容器は走査上の先頭。同一入力に対して複数回呼んでもノード登録をスキップし既存の変数を
 * 返す。
 * @param model 不変量ノードを登録するモデル。
 * @param container 対象の容器。
 * @return 先頭要素 (空なら nullopt)。定数の容器は `Const`、単一の容器は `Var`、容器の配列は位置ごとの `VarArray`
 * (束縛が動く配列 (`xs[a[t]]` など) はセルの出力への参照 `CellRefArray`)。
 * @pre 容器の配列は添字で引いて渡すこと (添字なしの配列は書き方を案内してコンパイル時に拒否する)。
 * @complexity 初回 O(位置の数)、差分更新は先頭が変わりえた位置 (容器の中身が変わったか、参照先が替わった位置) ごとに
 * O(1)。 想定規模は位置の数 1〜10⁵ (典型 10³)、1 伝播で変わる位置の数 1〜位置の数 (典型は数件)。
 */
template <detail::ContainerArgument X>
auto First(Model& model, const X& container) {
    using R = std::optional<detail::ContainerInputElemT<X>>;
    return detail::LiftContainerScalar<R>(model, "first", container, detail::FirstOfKeys{}, R{});
}

/**
 * @brief 容器の末尾要素を追跡する。
 *
 * 容器の渡し方は `First` に同じ。集合の末尾は最大の要素、順序容器は走査上の末尾。同一入力に対して複数回呼んでも
 * ノード登録をスキップし既存の変数を返す。
 * @param model 不変量ノードを登録するモデル。
 * @param container 対象の容器。
 * @return 末尾要素 (空なら nullopt)。定数の容器は `Const`、単一の容器は `Var`、容器の配列は位置ごとの `VarArray`
 * (束縛が動く配列 (`xs[a[t]]` など) はセルの出力への参照 `CellRefArray`)。
 * @pre 容器の配列は添字で引いて渡すこと。
 * @complexity `First` に同じ。
 */
template <detail::ContainerArgument X>
auto Last(Model& model, const X& container) {
    using R = std::optional<detail::ContainerInputElemT<X>>;
    return detail::LiftContainerScalar<R>(model, "last", container, detail::LastOfKeys{}, R{});
}

/**
 * @brief 容器の要素数を追跡する。
 *
 * 容器の渡し方は `First` に同じ。式に載せるときは、`const auto sizes = Size(model, sets[t]);` と受けてから
 * `sizes[t]` と書く。同一入力に対して複数回呼んでもノード登録をスキップし既存の変数を返す。
 * @param model 不変量ノードを登録するモデル。
 * @param container 対象の容器。
 * @return 要素数。定数の容器は `Const`、単一の容器は `Var`、容器の配列は位置ごとの `VarArray` (束縛が動く配列
 * (`xs[a[t]]` など) はセルの出力への参照 `CellRefArray`)。
 * @pre 容器の配列は添字で引いて渡すこと。
 * @complexity `First` に同じ (容器の size() を O(1) と仮定)。
 */
template <detail::ContainerArgument X>
auto Size(Model& model, const X& container) {
    return detail::LiftContainerScalar<std::int64_t>(model, "size", container, detail::SizeOfKeys{}, std::int64_t{0});
}

namespace detail {

template <class Y>
struct ContainsTargetValue {
    using type = Y;
};
template <class Y>
    requires requires { typename Y::value_type; }
struct ContainsTargetValue<Y> {
    using type = typename Y::value_type;
};
template <class U>
struct ContainsTargetValue<Var<U>> {
    using type = U;
};
template <class Y>
using ContainsTargetValueT = typename ContainsTargetValue<std::remove_cvref_t<Y>>::type;

template <class Y, class T>
concept ContainsConstTarget = std::same_as<Y, T> || std::same_as<Y, std::optional<T>> ||
                              (IsConstV<Y> && SameUnwrappedValueType<typename Y::value_type, T>);

template <class Y, class T>
concept ContainsValueTarget = (kIsVarV<Y> || IsVarExprV<Y>) && SameUnwrappedValueType<ContainsTargetValueT<Y>, T>;

template <class X, class Y>
concept ContainsArguments =
    ContainerArgument<X> &&
    (ContainsConstTarget<Y, ContainerInputElemT<X>> || ContainsValueTarget<Y, ContainerInputElemT<X>>) &&
    (!IndexedExpr<Y> || std::is_void_v<ContainerBlockKeyT<X>> || std::same_as<IndexKeyOfT<Y>, ContainerBlockKeyT<X>>);

template <class Container, class Target>
Var<LiftIfT<bool, raden::util::IsOptionalV<Target>>> ContainsVarTargetNode(Model& model,
                                                                               const Var<Container>& container_var,
                                                                               const Var<Target>& target_var) {
    using Result = LiftIfT<bool, raden::util::IsOptionalV<Target>>;
    Var<Result> contains_var = detail::DerivedKeyAccess::GetOrAddDerivedVar<Result>(
        model, detail::DerivedKeyAccess::MakeKey(model, LibraryLabel("contains"), In(container_var, target_var)));
    model.GetOrAddInvariant(
        LibraryLabel("contains"), In(container_var, target_var), Out(contains_var), Work(),
        [](VarAccessor& var_accessor, PropagationMode, const auto& input_refs, auto& output_refs, const auto&) {
            const auto& [container_ref, target_ref] = input_refs;
            auto& [contains_ref] = output_refs;
            const Container& container = var_accessor.GetValue(container_ref);
            const auto& target = var_accessor.GetValue(target_ref);
            var_accessor.SetValue(contains_ref,
                                  IsEngaged(target) ? Result{container.contains(Payload(target))} : Result{});
        });
    return contains_var;
}

template <raden::util::StrongIdType T>
std::size_t MembershipWidthOf(Model& model) {
    const KeySpace<T> elem_space = model.GetKeySpace<T>();
    if (elem_space.empty()) [[unlikely]] {
        throw raden::util::Exception("Contains の要素キー空間が空です。");
    }
    return elem_space.size();
}

template <raden::util::StrongIdType T>
raden::util::IdVector<T, bool> ConstMembershipOf(const std::vector<T>& keys, const std::size_t width) {
    raden::util::IdVector<T, bool> members(width, false);
    for (const T key : keys) members[key] = true;
    return members;
}

template <raden::util::StrongIdType T>
struct ContainsAllCore {
    static constexpr std::size_t kCellOutputs = 1;

    std::size_t width;

    template <class View>
    raden::util::IdVector<T, bool> Value(const View& view) const {
        raden::util::IdVector<T, bool> members(width, false);
        for (const T elem : view) members[elem] = true;
        return members;
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Full(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Reset(va, k, outs, works);
        Build(va, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Update(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& members = std::get<0>(outs)[k];
        const auto write = [&](const T elem) { va.SetValue(members[elem], block.keys.contains(elem)); };
        block.keys.ForEachMembershipChange(write, write);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Replace(VarAccessor& va, const BlockKey k, Outs& outs, const Works& works, const Block& block) const {
        Update(va, k, outs, works, block);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Build(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& members = std::get<0>(outs)[k];
        for (const T elem : block.keys) va.SetValue(members[elem], true);
    }
    template <class BlockKey, class Outs, class Works, class Block>
    void Clear(VarAccessor& va, const BlockKey k, Outs& outs, const Works&, const Block& block) const {
        auto& members = std::get<0>(outs)[k];
        block.keys.ForEachAtStart([&](const T elem) { va.SetValue(members[elem], false); });
    }
    template <class BlockKey, class Outs, class Works>
    void Reset(VarAccessor& va, const BlockKey k, Outs& outs, const Works&) const {
        auto& members = std::get<0>(outs)[k];
        for (const T elem : members.GetKeys()) va.SetValue(members[elem], false);
    }
};

}  // namespace detail

/**
 * @brief キーの容器について、要素キー空間の全要素の所属判定 (k ∈ c) の配列を追跡する不変量ノードを登録する。主入力は
 *        容器の全形
 * (`Var<C>`・`Const<C>`・`xs[t]`・`cs[t]`・`xs[k]`・`xs[ok]`・`xs[a[t]]`・`xs[a[b[t]]]`・入れ子の引き) を受ける。
 *
 * `result[k] = container.contains(k)` を要素キー空間の全 k について保持する。「要素 k が選ばれているか」を
 * 添字付きの式や `Select` の条件へ流すための形で、定数を対象にする版をキー空間のサイズだけ並べたものと同じ値を返す。
 * キーが「無」の容器は全要素が偽。
 *
 * 同一の主入力に対して複数回呼んでもノード登録をスキップし既存の変数群を返す。
 * @tparam X 主入力の型 (容器の役割)。
 * @param model 不変量ノードを登録するモデル。
 * @param containers 対象の容器。
 * @return 単一の主入力なら所属判定の変数配列 `VarArray<T, bool>` (定数の容器なら `ConstArray<T, bool>`)、容器の配列
 *   なら `VarArray<位置, VarArray<T, bool>>`。要素数は T のキー空間のサイズ。
 * @pre 要素 ID 型 T のキー空間が model に宣言済みであること。容器の要素はキー空間の範囲内であること。
 * @post 伝播ごとに全 k で `result[k] == container.contains(k)` が成立する。
 * @throws raden::util::Exception T のキー空間が未宣言または空の場合。
 * @complexity 初回 O(N × contains) (N はキー空間サイズ)、差分更新 O(|所属を変えた要素| × contains)。参照先が替わった
 *   伝播は O(|旧| + |新|)。容器の配列は位置ごとに、出力を写す O(所属を変えた要素) が加わる。
 *   想定規模はキー空間のサイズ N = 10〜10⁵ (典型 10³)、所属を変えた要素数 1〜N (典型は数件、伝播の下流では多数)。
 */
template <detail::ContainerArgument X>
auto Contains(Model& model, const X& containers) {
    using T = typename detail::ContainerKeyPolicyT<X>::key_type;
    const std::size_t width = detail::MembershipWidthOf<T>(model);
    return detail::LiftContainerArray<T, bool>(model, "contains_selection", containers, width,
                                               detail::ContainsAllCore<T>{width}, std::tuple{});
}

namespace detail {

template <raden::util::StrongIdType Index, KeyContainer C>
VarArray<Index, VarArray<typename C::value_type, bool>> MembershipRows(
    Model& model, const raden::util::IdVector<Index, Var<C>>& containers) {
    return Contains(model, MakeVarArrayLeaf(containers));
}

template <class Inner, raden::util::StrongIdType CKey, class Cell, class... BoundPs, class Y>
auto SelectedMembershipLookup(Model& model, const Inner& inner, const StridedTable<CKey, Cell, BoundPs...>& table,
                              const Y& target) {
    using C = raden::util::UnwrapOptionalT<CellValueT<Cell>>;
    using T = typename C::value_type;
    using ContainerKeyP = typename Inner::keys_type;
    using TargetP = decltype(AxisPolicyOf<T>(target));
    using MemberCell = std::conditional_t<kIsVarCellV<Cell>, Var<bool>, bool>;
    constexpr std::size_t kBound = sizeof...(BoundPs);
    const std::size_t width = MembershipWidthOf<T>(model);
    const auto& layout = table.layout;
    const std::size_t container_extent = layout.free.extent;
    const std::size_t count = table.values->size();

    using RowIndex = typename std::remove_cvref_t<decltype(*table.values)>::key_type;
    const auto members = [&] {
        if constexpr (kIsVarCellV<Cell> && kBound > 0) {
            raden::util::IdVector<RowIndex, Cell> containers;
            containers.reserve(count);
            table.values->ForEach([&](const Cell& container) { containers.push_back(container); });
            return MembershipRows(model, containers);
        } else if constexpr (kIsVarCellV<Cell>) {
            return MembershipRows(model, *table.values);
        } else {
            raden::util::IdVector<RowIndex, raden::util::IdVector<T, bool>> rows;
            rows.reserve(count);
            const auto add = [&](const auto& container) {
                rows.push_back(ConstMembershipOf<T>(std::vector<T>(container.begin(), container.end()), width));
            };
            if constexpr (kBound > 0) {
                table.values->ForEach(add);
            } else {
                for (const auto& container : *table.values) add(container);
            }
            return rows;
        }
    }();
    const auto member_at = [&members](const std::size_t i, const std::size_t e) {
        return members[RowIndex::FromIndex(i)][T::FromIndex(e)];
    };

    if constexpr (TargetP::kShape == SelectShape::Indexed || ContainerKeyP::kShape != SelectShape::Indexed) {
        FlatValues<MemberCell> flat;
        flat.reserve(count * width);
        for (std::size_t i = 0; i < count; ++i) {
            for (std::size_t e = 0; e < width; ++e) flat.push_back(member_at(i, e));
        }
        StrideLayout<kBound + 1> member_layout{};
        for (std::size_t b = 0; b < kBound; ++b) {
            member_layout.bound_extents[b] = layout.bound_extents[b];
        }
        member_layout.bound_extents[kBound] = container_extent;
        member_layout.free = FreeAxis{width};
        using TableP = StridedTable<T, MemberCell, BoundPs..., ContainerKeyP>;
        TableP member_table = PackedStridedTable<TableP>(std::move(flat), member_layout, table.issuer,
                                                         std::tuple_cat(table.bound_keys, std::tuple{inner.keys}));
        TableSelection<TableP, TargetP> selection{{}, std::move(member_table), AxisPolicyOf<T>(target)};
        if constexpr (TargetP::kShape == SelectShape::Entry && ContainerKeyP::kShape == SelectShape::Entry) {
            return detail::MakeEntryLeaf(std::move(selection));
        } else {
            return selection;
        }
    } else {
        FlatValues<MemberCell> flat(count * width);
        for (std::size_t i = 0; i < count; ++i) {
            const std::size_t block = i / container_extent;
            const std::size_t f = i % container_extent;
            for (std::size_t e = 0; e < width; ++e) {
                flat[FlatIndex(block * width * container_extent + e * container_extent + f)] = member_at(i, e);
            }
        }
        StrideLayout<kBound + 1> member_layout{};
        for (std::size_t b = 0; b < kBound; ++b) {
            member_layout.bound_extents[b] = layout.bound_extents[b];
        }
        member_layout.bound_extents[kBound] = width;
        member_layout.free = FreeAxis{container_extent};
        using TableP = StridedTable<CKey, MemberCell, BoundPs..., TargetP>;
        TableP member_table =
            PackedStridedTable<TableP>(std::move(flat), member_layout, table.issuer,
                                       std::tuple_cat(table.bound_keys, std::tuple{AxisPolicyOf<T>(target)}));
        return TableSelection<TableP, ContainerKeyP>{{}, std::move(member_table), inner.keys};
    }
}

template <class KeyP, class Y>
auto MembershipLookup(Model& model, const KeyP& keys, const Y& target) {
    using T = typename KeyP::key_type;
    if constexpr (requires { keys.var; }) {
        return Contains(model, keys.var)[target];
    } else if constexpr (requires { keys.vars; }) {
        using BlockKey = typename KeyP::block_key_type;
        return MembershipRows(model, keys.vars)[model.Each<BlockKey>()][target];
    } else if constexpr (KeyP::kShape == SelectShape::One && !KeyP::kIsVariable) {
        keys.CheckConstants(detail::ConstCheck{model.GetModelId()});
        const auto members = model.AddConstArray(ConstMembershipOf<T>(keys.keys, MembershipWidthOf<T>(model)));
        return members[target];
    } else if constexpr (KeyP::kShape == SelectShape::Blocks && !KeyP::kIsVariable) {
        keys.CheckConstants(detail::ConstCheck{model.GetModelId()});
        using BlockKey = typename KeyP::block_key_type;
        const std::size_t width = MembershipWidthOf<T>(model);
        raden::util::IdVector<BlockKey, raden::util::IdVector<T, bool>> members;
        for (const auto& block : keys.blocks) members.push_back(ConstMembershipOf<T>(block, width));
        return model.AddConstArray(std::move(members))[model.Each<BlockKey>()][target];
    } else {
        static_assert(IsStridedTable<typename decltype(keys.inner)::table_type>::value,
                      "Contains の対象を変数・式で与えるとき、容器は変数・定数の容器か、容器の配列を添字・キーで引いた"
                      "形で渡してください。");
        return SelectedMembershipLookup(model, keys.inner, keys.inner.table, target);
    }
}

template <class KeyP>
struct ContainerKeyMayBeNone : std::false_type {};
template <class Inner>
struct ContainerKeyMayBeNone<SelectedKeys<Inner>>
    : std::bool_constant<raden::util::IsOptionalV<typename Inner::value_type>> {};

template <bool kContainerMayBeNone, class Lookup, class Y>
auto MaterializeContains(Model& model, const Lookup& lookup, const Y& target) {
    const auto materialize = [&model](const auto& expr) {
        if constexpr (IndexedExpr<std::remove_cvref_t<decltype(expr)>>) {
            return IndexedToVar(model, expr);
        } else {
            return ToVar(model, expr);
        }
    };
    if constexpr (!kContainerMayBeNone) {
        return materialize(lookup);
    } else if constexpr (raden::util::IsOptionalV<ContainsTargetValueT<Y>>) {
        return materialize(If(HasValue(target), ValueOr(lookup, false), std::nullopt));
    } else {
        return materialize(ValueOr(lookup, false));
    }
}

template <class T>
Var<T> ConstantVar(Model& model, const T value) {
    Var<T> var = detail::DerivedKeyAccess::GetOrAddDerivedVar<T>(
        model, detail::DerivedKeyAccess::MakeKey(model, detail::LibraryLabel("constant"), In(), value));
    model.GetOrAddInvariant(detail::LibraryLabel("constant"), In(), Out(var), Work(),
                            [value](VarAccessor& va, PropagationMode, const auto&, auto& output_refs, const auto&) {
                                auto& [out_ref] = output_refs;
                                va.SetValue(out_ref, value);
                            });
    return var;
}

template <Selection S>
Var<std::int64_t> SelectionCount(Model& model, const S& selection) {
    if constexpr (S::keys_type::kIsVariable) {
        return Size(model, selection.keys.CountSource());
    } else {
        return ConstantVar(model, selection.keys.CountSource());
    }
}

template <SelectionArray S>
VarArray<typename S::block_key_type, std::int64_t> SelectionCount(Model& model, const S& selection) {
    if constexpr (S::keys_type::kIsVariable) {
        return ContainerSizes(model, selection.keys.CountSource());
    } else {
        raden::util::IdVector<typename S::block_key_type, Var<std::int64_t>> sizes;
        for (const std::int64_t count : selection.keys.CountSource()) sizes.push_back(ConstantVar(model, count));
        return IssueArrayWithoutGroup(model, std::move(sizes), ArrayKeySpace::Declare);
    }
}

}  // namespace detail

/**
 * @brief 要素の存在判定を追跡する。
 *
 * 容器の渡し方は `First` に同じ。対象は定数 (要素・型付きの optional・`Const<T>`)、単一の値 (`Var<T>`・スカラーの式
 * `x[k]` / `If(b, y, z)`)、位置ごとの値 (添字付きの式 `x[t]` / `c[t]` / `x[a[t]]`) を受ける。
 *
 * 対象が「無」なら「無」 (SQL の `NULL IN (...)` と同じく不明)。消費点が「無」の読みを決める: `AddConstr` は真
 * (制約しない)、`CountIf` / `If` は偽。容器のキーが「無」なら空の容器として偽。型なしの `std::nullopt` は対象の型が
 * 決まらないので受けない。同一の (容器, 対象) に対して複数回呼んでもノード登録をスキップし既存の変数を返す。
 * @param model 不変量ノードを登録するモデル。
 * @param container 対象の容器。
 * @param target 判定対象。
 * @return 存在判定 (対象が optional なら `std::optional<bool>`)。定数の容器と定数の対象は `Const`、単一の容器と単一の
 *   対象は `Var`、容器の配列か位置ごとの対象は位置ごとの `VarArray`。
 * @pre 容器の配列は添字で引いて渡すこと。位置ごとの対象は容器の配列と同じ位置のキーで引くこと。対象が変数・式で、
 *   変数の容器 1 つと変数の対象の組み合わせ以外のときは、要素のキー空間が宣言済みであること。
 * @throws raden::util::Exception 対象が変数・式で、変数の容器 1 つと変数の対象の組み合わせ以外のとき、要素の
 *   キー空間が未宣言または空の場合。容器・対象の定数が未発行か、model 以外のモデルで発行された場合。
 * @complexity 定数の対象は、初回に位置ごとの contains() 1 回、差分更新は判定が変わりえた位置ごとに 1
 * 回。対象が変数・式で、 変数の容器 1 つと変数の対象の組み合わせ以外のときは、登録 O(容器の数 ×
 * 要素数)、差分更新は所属を変えた要素ごとに O(1) とその要素を読む位置の書き直し、対象・容器のキーの変化は位置ごとに
 * O(1)。想定規模は容器の数 1〜10³、 要素数 10〜10⁴ (容器の数 × 要素数 ≤ 10⁶ 程度。変数がその数だけ要る)。
 */
template <detail::ContainerArgument X, class Y>
    requires detail::ContainsArguments<X, Y>
auto Contains(Model& model, const X& container, const Y& target) {
    static_assert(!detail::IsVarArrayV<X> && !detail::IsConstArrayV<X>,
                  "容器の配列は添字で引いて渡してください (Contains(model, sets[t], e) など。t = model.Each<Key>())。");
    using T = detail::ContainerInputElemT<X>;
    if constexpr (detail::ContainsConstTarget<Y, T>) {
        if constexpr (detail::IsConstV<Y>) {
            detail::CheckIssuer(detail::Issuer::Of(target.GetModelId()), model.GetModelId(), "Contains の対象の定数",
                                detail::IssuedKind::Const);
            return Contains(model, container, target.Value());
        } else if constexpr (raden::util::IsOptionalV<Y>) {
            return detail::LiftContainerScalar<std::optional<bool>>(
                model, "contains", container, detail::ContainsOfKeys<Y>{target},
                target ? std::optional<bool>{false} : std::nullopt, target);
        } else {
            return detail::LiftContainerScalar<bool>(model, "contains", container, detail::ContainsOfKeys<T>{target},
                                                     false, target);
        }
    } else {
        const auto lowered = [&] {
            if constexpr (detail::kIsVarV<Y> || IndexedExpr<Y>) {
                return target;
            } else {
                return ToVar(model, target);
            }
        }();
        const auto keys = detail::KeyPolicyOf(container);
        using KeyP = decltype(keys);
        if constexpr (detail::kIsVarV<std::remove_cvref_t<decltype(lowered)>> && requires { keys.var; }) {
            return detail::ContainsVarTargetNode(model, keys.var, lowered);
        } else {
            return detail::MaterializeContains<detail::ContainerKeyMayBeNone<std::remove_cvref_t<KeyP>>::value>(
                model, detail::MembershipLookup(model, keys, lowered), lowered);
        }
    }
}

}  // namespace raden::cbls

#endif  // RADEN_CBLS_ELEMENT_H
