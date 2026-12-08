#ifndef RADEN_UTIL_RANDOM_H
#define RADEN_UTIL_RANDOM_H

#if defined(_MSC_VER)
#include <intrin.h>
#endif

#include <boost/random/uniform_real_distribution.hpp>
#include <boost/random/xoshiro.hpp>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <type_traits>
#include <utility>

#include "raden/definition.h"
#include "raden/util/exception.h"

namespace raden::util {

/**
 * @brief 乱数エンジンを所有し、探索が必要とする抽選を提供する。
 * @invariant 同じシードから始めた同じ抽選列は、同じ値の列を返す。
 */
class RandomEngine {
   public:
    explicit RandomEngine(const std::uint64_t seed = 0) : engine_(seed) {}

    /** @brief シードを与え直し、抽選列を先頭へ戻す。 */
    void Seed(const std::uint64_t seed) { engine_.seed(seed); }

    /**
     * @brief 整数を一様に 1 つ引く。
     * @pre `lo_inclusive <= hi_inclusive` であること。
     * @post 値域が 1 要素ならエンジンを進めない。
     * @throws raden::util::Exception 下限が上限を超える場合 (Debug のみ)。
     * @complexity O(1) (期待値。棄却抽選が引き直す)。
     */
    template <std::integral Int>
    Int DrawInt(const Int lo_inclusive, const Int hi_inclusive) noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            CheckOrderedRange(lo_inclusive, hi_inclusive, __func__);
        }

        using Unsigned = std::make_unsigned_t<Int>;
        const auto span =
            static_cast<Unsigned>(static_cast<Unsigned>(hi_inclusive) - static_cast<Unsigned>(lo_inclusive));
        return static_cast<Int>(static_cast<Unsigned>(lo_inclusive) + static_cast<Unsigned>(DrawOffset(span)));
    }

    /**
     * @brief 互いに異なる 2 つの整数を一様に引く。
     * @pre `hi_inclusive - lo_inclusive >= 1` (値域に 2 つ以上の要素がある)。
     * @throws raden::util::Exception 値域の要素が 2 つ未満の場合 (Debug のみ)。
     * @complexity `DrawInt` に準ずる。
     */
    template <std::integral Int>
    std::pair<Int, Int> DrawTwoDistinctInts(const Int lo_inclusive,
                                            const Int hi_inclusive) noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            CheckOrderedRange(lo_inclusive, hi_inclusive, __func__);
            if (lo_inclusive == hi_inclusive) {
                throw raden::util::Exception(
                    "値範囲は 2 以上である必要があります。lo_inclusive = " + std::to_string(lo_inclusive) +
                    " hi_inclusive = " + std::to_string(hi_inclusive));
            }
        }

        const Int first = DrawInt<Int>(lo_inclusive, hi_inclusive);
        const Int second_raw = DrawInt<Int>(lo_inclusive, static_cast<Int>(hi_inclusive - Int{1}));
        const Int second = (second_raw >= first) ? static_cast<Int>(second_raw + Int{1}) : second_raw;
        return {first, second};
    }

    /**
     * @brief 実数を一様に 1 つ引く。
     * @pre `lo_inclusive < hi_exclusive` かつ双方が有限であること。
     * @throws raden::util::Exception 下限が上限以上、または非有限値の場合 (Debug のみ)。
     * @complexity O(1) (期待値。上限に丸まった値を引き直す)。
     */
    double DrawReal(const double lo_inclusive, const double hi_exclusive) noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            if (!std::isfinite(lo_inclusive) || !std::isfinite(hi_exclusive) || !(lo_inclusive < hi_exclusive)) {
                throw raden::util::Exception(
                    "実数の範囲は有限かつ下限 < 上限である必要があります。lo_inclusive = " +
                    std::to_string(lo_inclusive) + " hi_exclusive = " + std::to_string(hi_exclusive));
            }
        }

        boost::random::uniform_real_distribution<double> dist(lo_inclusive, hi_exclusive);
        return dist(engine_);
    }

    /**
     * @brief `[0, count)` の添字から、指定した 1 つを除いて一様に引く。
     * @pre `count >= 2` かつ `excluded_index < count` であること。
     * @throws raden::util::Exception 事前条件を満たさない場合 (Debug のみ)。
     * @complexity `DrawInt` に準ずる。
     */
    std::size_t DrawIndexExcluding(const std::size_t count,
                                   const std::size_t excluded_index) noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            if (!(2 <= count)) {
                throw raden::util::Exception("添字の個数は 2 以上である必要があります。count = " +
                                                 std::to_string(count));
            }
            if (!(excluded_index < count)) {
                throw raden::util::Exception("除外する添字が範囲外です。excluded_index = " +
                                                 std::to_string(excluded_index) + " count = " + std::to_string(count));
            }
        }

        const std::size_t rank = DrawInt<std::size_t>(0, count - 2);
        return (rank >= excluded_index) ? rank + 1 : rank;
    }

    /**
     * @brief エンジンの生の出力を 1 つ引く。
     * @complexity O(1)
     */
    std::uint64_t DrawBits() noexcept { return engine_(); }

   private:
    std::uint64_t DrawOffset(const std::uint64_t span) noexcept {
        if (span == 0) {
            return 0;
        }
        if (span == std::numeric_limits<std::uint64_t>::max()) {
            return engine_();
        }
        const std::uint64_t count = span + 1;
        std::uint64_t high = 0;
        std::uint64_t low = MultiplyFull(engine_(), count, high);
        if (low < count) {
            const std::uint64_t threshold = (0 - count) % count;
            while (low < threshold) {
                low = MultiplyFull(engine_(), count, high);
            }
        }
        return high;
    }

    static std::uint64_t MultiplyFull(const std::uint64_t lhs, const std::uint64_t rhs, std::uint64_t& high) noexcept {
#if defined(_MSC_VER)
        return _umul128(lhs, rhs, &high);
#else
        const unsigned __int128 product = static_cast<unsigned __int128>(lhs) * rhs;
        high = static_cast<std::uint64_t>(product >> 64);
        return static_cast<std::uint64_t>(product);
#endif
    }

    template <std::integral Int>
    static void CheckOrderedRange(const Int lo_inclusive, const Int hi_inclusive, const char* const func_name) {
        if (!(lo_inclusive <= hi_inclusive)) {
            throw raden::util::Exception(
                std::string(func_name) + ": 下限が上限を超えています。lo_inclusive = " + std::to_string(lo_inclusive) +
                " hi_inclusive = " + std::to_string(hi_inclusive));
        }
    }

    boost::random::xoshiro256pp engine_;
};

}  // namespace raden::util

#endif  // RADEN_UTIL_RANDOM_H
