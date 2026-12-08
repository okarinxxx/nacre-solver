#ifndef NACRE_UTIL_EXCEPTION_H
#define NACRE_UTIL_EXCEPTION_H

#include <concepts>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include "boost/stacktrace.hpp"
#include "nacre/util/strong_id.h"

namespace nacre::util {

/**
 * @brief ライブラリが送出する例外の基底。構築した時点のスタックトレースを保持する。
 * @invariant 構築後、メッセージとスタックトレースは変更されない。
 * @note スレッド安全性: 構築後の const 操作は並列可。
 */
class Exception : public std::exception {
   public:
    /**
     * @brief 構築した時点のスタックトレースを記録する。
     * @param message 日本語可。
     * @throws std::bad_alloc メッセージ文字列の複製に失敗した場合。
     * @note スタックトレースの記録に失敗しても送出せず、トレースは空になる。
     */
    explicit Exception(const std::string& message) : message_(message), stacktrace_(boost::stacktrace::stacktrace()) {}

    /** @brief 例外メッセージ (UTF-8) を返す。寿命はこの例外オブジェクトに一致する。 */
    const char* what() const noexcept override { return message_.c_str(); }

    /** @brief 構築した時点に記録したスタックトレースを返す。寿命はこの例外オブジェクトに一致する。 */
    const boost::stacktrace::stacktrace& GetStackTrace() const noexcept { return stacktrace_; }

   private:
    std::string message_;
    boost::stacktrace::stacktrace stacktrace_;
};

/**
 * @brief インデックスが範囲内にあることを検査する。
 * @throws Exception `index >= size` の場合。
 */
inline void CheckInvalid(std::size_t index, std::size_t size) {
    if (!(index < size)) [[unlikely]] {
        throw Exception("インデックスが範囲外です。index=" + std::to_string(index) + " size=" + std::to_string(size));
    }
}

/**
 * @brief `StrongId` が定義済みかつ範囲内にあることを検査する。
 * @throws Exception `key` が未定義の場合、または `key.ToIndex() >= size` の場合。
 */
template <class Tag>
inline void CheckInvalid(const StrongId<Tag> key, std::size_t size) {
    if (key.IsUndefined()) [[unlikely]] {
        throw Exception(std::string("IDが未定義です。型：") + typeid(StrongId<Tag>).name());
    }
    if (!(key.ToIndex() < size)) [[unlikely]] {
        throw Exception(std::string("IDが範囲外です。型：") + typeid(StrongId<Tag>).name() +
                        " index=" + key.ToString() + " size=" + std::to_string(size));
    }
}

/**
 * @brief コンテナが非空であることを検査する。
 * @throws Exception `container.empty()` が真の場合。
 */
template <class Container>
inline void CheckEmpty(const Container& container) {
    if (container.empty()) [[unlikely]] {
        throw Exception(std::string("コンテナが空です。型：") + typeid(Container).name());
    }
}

template <class T>
concept OverflowCheckable = std::integral<T> && !std::same_as<T, bool>;

/** @brief 整数の加算 `lhs + rhs` が T の表現範囲を超える (符号なしは wrap する) かを、未定義動作を踏まずに判定する。 */
template <OverflowCheckable T>
[[nodiscard]] constexpr bool AddOverflows(T lhs, T rhs) noexcept {
    if constexpr (sizeof(T) < sizeof(std::int64_t)) {
        using Wide = std::conditional_t<std::is_signed_v<T>, std::int64_t, std::uint64_t>;
        return !std::in_range<T>(static_cast<Wide>(lhs) + static_cast<Wide>(rhs));
    } else if constexpr (std::is_signed_v<T>) {
        constexpr T kMax = std::numeric_limits<T>::max();
        constexpr T kMin = std::numeric_limits<T>::min();
        return (rhs > 0 && lhs > kMax - rhs) || (rhs < 0 && lhs < kMin - rhs);
    } else {
        return lhs > std::numeric_limits<T>::max() - rhs;
    }
}

/** @brief 整数の減算 `lhs - rhs` が T の表現範囲を超える (符号なしは wrap する) かを、未定義動作を踏まずに判定する。 */
template <OverflowCheckable T>
[[nodiscard]] constexpr bool SubOverflows(T lhs, T rhs) noexcept {
    if constexpr (sizeof(T) < sizeof(std::int64_t)) {
        if constexpr (std::is_signed_v<T>) {
            return !std::in_range<T>(static_cast<std::int64_t>(lhs) - static_cast<std::int64_t>(rhs));
        } else {
            return lhs < rhs;
        }
    } else if constexpr (std::is_signed_v<T>) {
        constexpr T kMax = std::numeric_limits<T>::max();
        constexpr T kMin = std::numeric_limits<T>::min();
        return (rhs < 0 && lhs > kMax + rhs) || (rhs > 0 && lhs < kMin + rhs);
    } else {
        return lhs < rhs;
    }
}

/** @brief 整数の乗算 `lhs * rhs` が T の表現範囲を超える (符号なしは wrap する) かを、未定義動作を踏まずに判定する。 */
template <OverflowCheckable T>
[[nodiscard]] constexpr bool MulOverflows(T lhs, T rhs) noexcept {
    if constexpr (sizeof(T) < sizeof(std::int64_t)) {
        using Wide = std::conditional_t<std::is_signed_v<T>, std::int64_t, std::uint64_t>;
        return !std::in_range<T>(static_cast<Wide>(lhs) * static_cast<Wide>(rhs));
    } else {
        if (lhs == 0 || rhs == 0) {
            return false;
        }
        constexpr T kMax = std::numeric_limits<T>::max();
        constexpr T kMin = std::numeric_limits<T>::min();
        if constexpr (std::is_signed_v<T>) {
            if (lhs > 0) {
                return (rhs > 0) ? (lhs > kMax / rhs) : (rhs < kMin / lhs);
            }
            return (rhs > 0) ? (lhs < kMin / rhs) : (rhs < kMax / lhs);
        } else {
            return rhs > kMax / lhs;
        }
    }
}

/**
 * @brief 整数の除算・剰余が値を持たない理由。`kOverflow` は符号付きの最小値を -1 で割り、結果が型の表現範囲を超えるか
 *        未定義動作になる場合。
 */
enum class DivisionFault : std::uint8_t { kNone, kZeroDivisor, kOverflow };

/** @brief 整数の除算 `lhs / rhs` が値を持たない理由を、未定義動作を踏まずに返す。 */
template <OverflowCheckable T>
[[nodiscard]] constexpr DivisionFault DivFault(T lhs, T rhs) noexcept {
    if (rhs == 0) return DivisionFault::kZeroDivisor;
    if constexpr (std::is_signed_v<T>) {
        if (lhs == std::numeric_limits<T>::min() && rhs == -1) return DivisionFault::kOverflow;
    }
    return DivisionFault::kNone;
}

/**
 * @brief 整数の剰余 `lhs % rhs` が値を持たない理由を、未定義動作を踏まずに返す。int へ昇格して計算する型 (int8・int16)
 *        の最小値を -1 で割った剰余は 0 に定まる。
 */
template <OverflowCheckable T>
[[nodiscard]] constexpr DivisionFault ModFault(T lhs, T rhs) noexcept {
    if constexpr (std::is_same_v<decltype(lhs % rhs), T>) {
        return DivFault(lhs, rhs);
    } else {
        return rhs == 0 ? DivisionFault::kZeroDivisor : DivisionFault::kNone;
    }
}

/**
 * @brief 浮動小数の値を整数型 I へ `static_cast` できる (0 方向へ切り捨てた値が I の表現範囲にある) かを、変換の
 *        未定義動作を踏まずに判定する。NaN と ±Inf は `false`。
 */
template <std::integral I, std::floating_point F>
    requires(!std::same_as<I, bool>)
[[nodiscard]] constexpr bool TruncatesInto(const F value) noexcept {
    constexpr F kMin = static_cast<F>(std::numeric_limits<I>::min());
    constexpr F kEnd = F{2} * static_cast<F>(std::numeric_limits<I>::max() / 2 + 1);
    return (value >= kMin || value > kMin - F{1}) && value < kEnd;
}

/**
 * @brief 整数の値が浮動小数型 F で正確に表せる (F へ直して戻すと同じ値になる) かを、変換の未定義動作を踏まずに
 *        判定する。
 */
template <std::floating_point F, std::integral I>
    requires(!std::same_as<I, bool>)
[[nodiscard]] constexpr bool ExactlyRepresentableAs(const I value) noexcept {
    if constexpr (std::numeric_limits<F>::digits >= std::numeric_limits<I>::digits) {
        return true;
    } else {
        constexpr I kExactLimit = I{1} << std::numeric_limits<F>::digits;
        if (value <= kExactLimit && (std::is_unsigned_v<I> || value >= -kExactLimit)) {
            return true;
        }
        const F converted = static_cast<F>(value);
        return TruncatesInto<I>(converted) && static_cast<I>(converted) == value;
    }
}

/**
 * @brief 整数の加算 `lhs + rhs` がオーバーフロー (符号なしは wrap) しないことを検査する。
 * @throws Exception 和が T の表現範囲を超える場合。
 */
template <OverflowCheckable T>
inline void CheckAddOverflow(T lhs, T rhs) {
    if (AddOverflows(lhs, rhs)) [[unlikely]] {
        throw Exception("整数加算がオーバーフローします。lhs=" + std::to_string(lhs) + " rhs=" + std::to_string(rhs));
    }
}

/**
 * @brief 整数の減算 `lhs - rhs` がオーバーフロー (符号なしは wrap) しないことを検査する。
 * @throws Exception 差が T の表現範囲を超える場合。
 */
template <OverflowCheckable T>
inline void CheckSubOverflow(T lhs, T rhs) {
    if (SubOverflows(lhs, rhs)) [[unlikely]] {
        throw Exception("整数減算がオーバーフローします。lhs=" + std::to_string(lhs) + " rhs=" + std::to_string(rhs));
    }
}

/**
 * @brief 整数の乗算 `lhs * rhs` がオーバーフロー (符号なしは wrap) しないことを検査する。
 * @throws Exception 積が T の表現範囲を超える場合。
 */
template <OverflowCheckable T>
inline void CheckMulOverflow(T lhs, T rhs) {
    if (MulOverflows(lhs, rhs)) [[unlikely]] {
        throw Exception("整数乗算がオーバーフローします。lhs=" + std::to_string(lhs) + " rhs=" + std::to_string(rhs));
    }
}

namespace detail {

template <OverflowCheckable T>
void ThrowDivisionFault(DivisionFault fault, std::string_view operation, T lhs, T rhs) {
    if (fault == DivisionFault::kNone) [[likely]] {
        return;
    }
    const std::string reason = fault == DivisionFault::kZeroDivisor ? "の除数が 0 です。" : "がオーバーフローします。";
    throw Exception("整数の" + std::string(operation) + reason + "lhs=" + std::to_string(lhs) +
                    " rhs=" + std::to_string(rhs));
}

}  // namespace detail

/**
 * @brief 整数の除算 `lhs / rhs` が値を持つことを検査する。
 * @throws Exception `DivFault(lhs, rhs)` が `DivisionFault::kNone` でない場合。
 */
template <OverflowCheckable T>
inline void CheckDiv(T lhs, T rhs) {
    detail::ThrowDivisionFault(DivFault(lhs, rhs), "除算", lhs, rhs);
}

/**
 * @brief 整数の剰余 `lhs % rhs` が値を持つことを検査する。
 * @throws Exception `ModFault(lhs, rhs)` が `DivisionFault::kNone` でない場合。
 */
template <OverflowCheckable T>
inline void CheckMod(T lhs, T rhs) {
    detail::ThrowDivisionFault(ModFault(lhs, rhs), "剰余", lhs, rhs);
}

}  // namespace nacre::util

#endif  // NACRE_UTIL_EXCEPTION_H
