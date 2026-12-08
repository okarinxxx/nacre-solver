#ifndef NACRE_CBLS_DETAIL_AGGREGATE_GUARDS_H
#define NACRE_CBLS_DETAIL_AGGREGATE_GUARDS_H

#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/func.h"
#include "nacre/util/hash.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/strong_id.h"

namespace nacre::cbls::detail {

template <class V>
V OrZero(const std::optional<V>& v) {
    return v.has_value() ? *v : V{};
}

template <class T>
class WrappingSum {
    static_assert(nacre::util::OverflowCheckable<T>,
                  "WrappingSum の主テンプレートの値型は bool を除く整数型です。");
    using Bits = std::make_unsigned_t<T>;
    static constexpr bool kExactFitsInInt64 = sizeof(T) < sizeof(std::int64_t);
    static constexpr int kSignBitShift = 63;

   public:
    WrappingSum() = default;

    explicit WrappingSum(const T& start) noexcept { Add(start); }

    void Add(const T& value) noexcept {
        const Bits before = state_.bits;
        state_.bits = static_cast<Bits>(before + static_cast<Bits>(value));
        if constexpr (nacre::kIsDebug) {
            if constexpr (kExactFitsInInt64) {
                state_.wide += value;
            } else {
                const bool carried_out = state_.bits < before;
                state_.wide += SignExtension(value) + (carried_out ? 1 : 0);
            }
        }
    }

    void Sub(const T& value) noexcept {
        const Bits before = state_.bits;
        state_.bits = static_cast<Bits>(before - static_cast<Bits>(value));
        if constexpr (nacre::kIsDebug) {
            if constexpr (kExactFitsInInt64) {
                state_.wide -= value;
            } else {
                const bool borrowed = before < static_cast<Bits>(value);
                state_.wide -= SignExtension(value) + (borrowed ? 1 : 0);
            }
        }
    }

    void Apply(const T& prev, const T& cur) noexcept {
        Add(cur);
        Sub(prev);
    }

    static WrappingSum Transition(const T& prev, const T& cur) noexcept {
        WrappingSum change;
        change.Apply(prev, cur);
        return change;
    }

    static WrappingSum Transition(const std::optional<T>& prev, const std::optional<T>& cur) noexcept {
        WrappingSum change;
        change.Apply(prev, cur);
        return change;
    }

    void Add(const WrappingSum& other) noexcept {
        const Bits before = state_.bits;
        state_.bits = static_cast<Bits>(before + other.state_.bits);
        if constexpr (nacre::kIsDebug) {
            if constexpr (kExactFitsInInt64) {
                state_.wide += other.state_.wide;
            } else {
                const bool carried_out = state_.bits < before;
                state_.wide += other.state_.wide + (carried_out ? 1 : 0);
            }
        }
    }

    void Add(const std::optional<T>& value) noexcept {
        if (value.has_value()) Add(*value);
    }

    void Sub(const std::optional<T>& value) noexcept {
        if (value.has_value()) Sub(*value);
    }

    void Apply(const std::optional<T>& prev, const std::optional<T>& cur) noexcept {
        Add(cur);
        Sub(prev);
    }

    T Get() const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            if (!Fits()) [[unlikely]] {
                throw nacre::util::Exception("整数の和がオーバーフローします。");
            }
        }
        return Wrapped();
    }

    T Wrapped() const noexcept { return static_cast<T>(state_.bits); }

   private:
    static constexpr std::int64_t SignExtension([[maybe_unused]] const T value) noexcept {
        if constexpr (std::is_signed_v<T>) {
            return value < 0 ? -1 : 0;
        } else {
            return 0;
        }
    }

    bool Fits() const noexcept {
        if constexpr (kExactFitsInInt64) {
            return std::in_range<T>(state_.wide);
        } else if constexpr (std::is_signed_v<T>) {
            const bool wrapped_is_negative = (state_.bits >> kSignBitShift) != 0;
            return state_.wide == (wrapped_is_negative ? -1 : 0);
        } else {
            return state_.wide == 0;
        }
    }

    struct ReleaseState {
        Bits bits{};
    };

    struct DebugState {
        Bits bits{};
        std::int64_t wide = 0;
    };

    std::conditional_t<nacre::kIsDebug, DebugState, ReleaseState> state_{};
};

template <class T>
    requires(!nacre::util::OverflowCheckable<T> && !std::same_as<T, bool>)
class WrappingSum<T> {
    static constexpr bool kNothrow = std::is_arithmetic_v<T>;

   public:
    WrappingSum() = default;

    explicit WrappingSum(const T& start) noexcept(kNothrow) : sum_(start) {}

    void Add(const T& value) noexcept(kNothrow) { sum_ += value; }

    void Sub(const T& value) noexcept(kNothrow) { sum_ -= value; }

    void Apply(const T& prev, const T& cur) noexcept(kNothrow) { sum_ += static_cast<T>(cur - prev); }

    static WrappingSum Transition(const T& prev, const T& cur) noexcept(kNothrow) {
        return WrappingSum(static_cast<T>(cur - prev));
    }

    static WrappingSum Transition(const std::optional<T>& prev, const std::optional<T>& cur) noexcept(kNothrow) {
        return Transition(OrZero(prev), OrZero(cur));
    }

    void Add(const WrappingSum& other) noexcept(kNothrow) { sum_ += other.sum_; }

    void Add(const std::optional<T>& value) noexcept(kNothrow) {
        if (value.has_value()) Add(*value);
    }

    void Sub(const std::optional<T>& value) noexcept(kNothrow) {
        if (value.has_value()) Sub(*value);
    }

    void Apply(const std::optional<T>& prev, const std::optional<T>& cur) noexcept(kNothrow) {
        Apply(OrZero(prev), OrZero(cur));
    }

    T Get() const noexcept(kNothrow) { return sum_; }

    T Wrapped() const noexcept(kNothrow) { return sum_; }

   private:
    T sum_{};
};

template <class T>
void CheckFiniteResult(const T& v, [[maybe_unused]] const std::string_view what) noexcept(!nacre::kIsDebug) {
    if constexpr (nacre::kIsDebug && std::is_floating_point_v<T>) {
        if (!std::isfinite(v)) [[unlikely]] {
            throw nacre::util::Exception(std::string(what) + "が非有限値 (NaN / ±Inf) です。");
        }
    }
}

}  // namespace nacre::cbls::detail

#endif  // NACRE_CBLS_DETAIL_AGGREGATE_GUARDS_H
