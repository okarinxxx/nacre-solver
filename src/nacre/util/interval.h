#ifndef NACRE_UTIL_INTERVAL_H
#define NACRE_UTIL_INTERVAL_H

#include <cstdint>
#include <ostream>
#include <tuple>

#include "nacre/util/hash.h"
#include "nacre/util/near_equal.h"

namespace nacre::util {

/**
 * @brief 半開区間 `[start, end)` を表す値ペア。
 *
 * 端点の順序 (`start <= end`) は型として強制しない。区間の妥当性が要件となる文脈では、利用側が検査する。
 */
template <class T>
struct Interval {
    T start{};
    T end{};
    bool operator==(const Interval&) const = default;
    friend bool CustomNearEqual(std::type_identity<Interval>, const Interval& a, const Interval& b)
        requires NearComparable<T>
    {
        return NearEqual(std::tie(a.start, a.end), std::tie(b.start, b.end));
    }
};

/**
 * @brief Interval を `[start, end)` 形式で出力する。
 */
template <class T>
std::ostream& operator<<(std::ostream& os, const Interval<T>& itv) {
    return os << "[" << itv.start << ", " << itv.end << ")";
}

template <class T>
    requires ContentHashable<T>
struct ContentHashTrait<Interval<T>> {
    static std::uint64_t Hash(const Interval<T>& itv) noexcept { return ContentHash(std::tie(itv.start, itv.end)); }
};

}  // namespace nacre::util

#endif  // NACRE_UTIL_INTERVAL_H
