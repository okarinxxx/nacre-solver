#ifndef RADEN_CBLS_SYMMETRIC_H
#define RADEN_CBLS_SYMMETRIC_H

#include <cstddef>
#include <string>
#include <type_traits>
#include <utility>

#include "raden/cbls/var_array.h"
#include "raden/util/exception.h"

namespace raden::cbls {

template <class A>
class Symmetric;

namespace detail {

template <class A>
constexpr std::size_t RemainingRankOf() {
    if constexpr (IsConstArrayV<A>) {
        return kArrayRankV<A>;
    } else if constexpr (IsArrayLookupV<A>) {
        return A::kRemaining;
    } else {
        return 0;
    }
}

template <class A>
constexpr bool SquareInnermost() {
    if constexpr (IsConstArrayV<A> && kArrayRankV<A> >= 2) {
        return std::is_same_v<AxisKeyT<A, kArrayRankV<A> - 2>, AxisKeyT<A, kArrayRankV<A> - 1>>;
    } else {
        return false;
    }
}
template <class A>
inline constexpr bool kSquareInnermostV = SquareInnermost<A>();

struct SymmetricIssuer {
    template <class A>
        requires kSquareInnermostV<A>
    static Symmetric<A> Issue(A array) {
        CheckSymmetric(array, std::string{});
        return Symmetric<A>(std::move(array));
    }

   private:
    template <class A>
    static void CheckSymmetric(const A& array, const std::string& outer) {
        if constexpr (kArrayRankV<A> > 2) {
            for (const auto k : array.GetKeys()) {
                CheckSymmetric(array[k], outer.empty() ? k.ToString() : outer + ", " + k.ToString());
            }
        } else {
            for (const auto i : array.GetKeys()) {
                for (const auto j : array.GetKeys()) {
                    if (j <= i) continue;
                    if (array[i][j] != array[j][i]) [[unlikely]] {
                        throw raden::util::Exception(
                            "対称な定数配列の行列が対称ではありません。" +
                            (outer.empty() ? std::string{} : "外側のキー = (" + outer + "), ") + "i = " + i.ToString() +
                            ", j = " + j.ToString());
                    }
                }
            }
        }
    }
};

template <class X>
struct IsSymmetric : std::false_type {};
template <class A>
struct IsSymmetric<Symmetric<A>> : std::true_type {};
template <class X>
inline constexpr bool IsSymmetricV = IsSymmetric<std::remove_cvref_t<X>>::value;

template <class X>
struct UnwrapSymmetric {
    using type = X;
};
template <class A>
struct UnwrapSymmetric<Symmetric<A>> {
    using type = A;
};
template <class X>
using UnwrapSymmetricT = typename UnwrapSymmetric<std::remove_cvref_t<X>>::type;

}  // namespace detail

/**
 * @brief 最後の 2 軸が対称な正方行列をなす定数配列。対称性は Model::AddSymmetricConstArray が発行のときに 1 度だけ
 *        確かめ、その外では作れない。対の評価 (PairwiseSum) のコスト行列はこの型で受ける。
 * @tparam A 定数配列 (最後の 2 軸のキー型が同じ) か、それを前の軸から引いた記述子 (`costs[t]`・`costs[kind[t]]`・
 *         `costs[k]` など)。
 * @note 対称の印はノードの同一性に入らない。同じ内容を AddConstArray で発行した定数配列と識別子を共有し、同じ引数で
 *       作るノードも同じになる。距離行列を付随表として受けるヘルパー (TourDistance・PathDistance・
 *       CumulativeDistance) にはそのまま渡せる。定数配列の型そのものを受ける API (MakeNearestNeighborTable など) には
 *       Inner() で渡す。
 */
template <class A>
class Symmetric {
   public:
    /**
     * @brief 対称の印を外した定数配列 (または記述子) を返す。
     * @complexity O(1)。
     */
    [[nodiscard]] const A& Inner() const noexcept { return inner_; }

    /**
     * @brief 先頭の軸のキーの範囲を返す (A が定数配列のとき)。
     * @complexity O(1)。
     */
    [[nodiscard]] auto GetKeys() const noexcept
        requires detail::IsConstArrayV<A>
    {
        return inner_.GetKeys();
    }

    /**
     * @brief 前の軸を引く。行列の 2 軸が残る間は対称の印を保ち、行列の行を引くと印の無い値を返す。
     * @return 引いた後に 2 軸以上残れば、A を引いた値を包んだ `Symmetric`。それ以外は A を引いた値。
     * @throws raden::util::Exception A を同じキーで引いたときと同じ場合。
     * @complexity A を同じキーで引くのと同じ。
     */
    template <class X>
        requires requires(const A& array, const X& key) { array[key]; }
    [[nodiscard]] auto operator[](const X& key) const {
        using R = std::remove_cvref_t<decltype(inner_[key])>;
        if constexpr (detail::RemainingRankOf<R>() >= 2) {
            return Symmetric<R>(inner_[key]);
        } else {
            return R(inner_[key]);
        }
    }

   private:
    template <class>
    friend class Symmetric;
    friend struct detail::SymmetricIssuer;

    explicit Symmetric(A inner) : inner_(std::move(inner)) {}

    A inner_;
};

}  // namespace raden::cbls

#endif  // RADEN_CBLS_SYMMETRIC_H
