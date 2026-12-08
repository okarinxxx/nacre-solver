#ifndef RADEN_CBLS_VAR_ADAPTER_H
#define RADEN_CBLS_VAR_ADAPTER_H

#include <tuple>
#include <type_traits>
#include <utility>

namespace raden::cbls {

enum class SpecKind { In, Out, Track, Peek, Work };

/** @brief 変数の列を役割タグ付きでまとめる Spec。 */
template <SpecKind K, class... H>
struct Spec {
    std::tuple<H...> tuple_;
};

template <class... H>
using InSpec = Spec<SpecKind::In, H...>;
template <class... H>
using OutSpec = Spec<SpecKind::Out, H...>;
template <class... H>
using TrackSpec = Spec<SpecKind::Track, H...>;
template <class... H>
using PeekSpec = Spec<SpecKind::Peek, H...>;
template <class... H>
using WorkSpec = Spec<SpecKind::Work, H...>;

namespace detail {

template <SpecKind K, class... H>
Spec<K, std::decay_t<H>...> MakeSpec(H&&... h) {
    return {std::tuple<std::decay_t<H>...>(std::forward<H>(h)...)};
}

}  // namespace detail

/**
 * @brief ノードの入力を並べる。置けるのは変数 `Var<T>`・変数配列 `VarArray`・それらの列、入力記述子
 *        (`Select(table, keys)` 等) と容器の葉 (`xs[t]` / `xs[a[t]]` / `If(c, A, B)` 等)。
 * @pre 入力記述子と容器の葉を置けるのは Invariant の `In` だけ。Repair / Choice の `In` と Move の Track / Peek には
 *      変数と変数配列だけを置く (破ると static_assert で止まる)。
 * @note ノード関数は `In` に並べた順の tuple を受ける。変数の位置には変数参照、定数の位置には定数参照、式の位置には
 *       式参照 (読むたびに葉の現在値から評価する)、入力記述子と容器の葉の位置には入力ソースが入る。変数参照・定数参照・
 *       式参照の値は `VarAccessor::GetValue` で読む。
 */
template <class... H>
InSpec<std::decay_t<H>...> In(H&&... h) {
    return detail::MakeSpec<SpecKind::In>(std::forward<H>(h)...);
}

/** @brief ノードの出力を並べる。置けるのは変数・変数配列・それらの列。 */
template <class... H>
OutSpec<std::decay_t<H>...> Out(H&&... h) {
    return detail::MakeSpec<SpecKind::Out>(std::forward<H>(h)...);
}

/**
 * @brief Move の追跡入力を並べる。置けるのは変数・変数配列・それらの列。
 * @note 追跡入力の変化は Move を起動しない。
 */
template <class... H>
TrackSpec<std::decay_t<H>...> Track(H&&... h) {
    return detail::MakeSpec<SpecKind::Track>(std::forward<H>(h)...);
}

/**
 * @brief Move の覗き見入力を並べる。置けるのは変数・変数配列・それらの列。
 * @note Move を駆動した時点の値を読むだけで、値の変化に Move の出力は追随しない。覗き見入力の変化は Move を
 *       起動しない。
 */
template <class... H>
PeekSpec<std::decay_t<H>...> Peek(H&&... h) {
    return detail::MakeSpec<SpecKind::Peek>(std::forward<H>(h)...);
}

/** @brief ノードの作業用変数のハンドル (WorkHandle) を並べる。 */
template <class... H>
WorkSpec<std::decay_t<H>...> Work(H&&... h) {
    return detail::MakeSpec<SpecKind::Work>(std::forward<H>(h)...);
}

}  // namespace raden::cbls

#endif  // RADEN_CBLS_VAR_ADAPTER_H
