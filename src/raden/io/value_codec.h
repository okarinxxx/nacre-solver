#ifndef RADEN_IO_VALUE_CODEC_H
#define RADEN_IO_VALUE_CODEC_H

#include <array>
#include <charconv>
#include <cmath>
#include <concepts>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>

#include "raden/data/record.h"
#include "raden/util/exception.h"
#include "raden/util/traits.h"

namespace raden::io {

namespace detail {

inline bool EqualsIgnoringAsciiCase(std::string_view lhs, std::string_view rhs) {
    if (lhs.size() != rhs.size()) {
        return false;
    }
    for (std::size_t i = 0; i < lhs.size(); ++i) {
        const char folded = ('A' <= lhs[i] && lhs[i] <= 'Z') ? static_cast<char>(lhs[i] - 'A' + 'a') : lhs[i];
        if (folded != rhs[i]) {
            return false;
        }
    }
    return true;
}

template <data::ScalarFieldValue V>
bool ParseScalar(std::string_view text, V& out) {
    if constexpr (std::same_as<V, std::string>) {
        out.assign(text);
        return true;
    } else if constexpr (std::same_as<V, bool>) {
        if (EqualsIgnoringAsciiCase(text, "true") || EqualsIgnoringAsciiCase(text, "t") || text == "1") {
            out = true;
            return true;
        }
        if (EqualsIgnoringAsciiCase(text, "false") || EqualsIgnoringAsciiCase(text, "f") || text == "0") {
            out = false;
            return true;
        }
        return false;
    } else {
        const char* const last = text.data() + text.size();
        const auto [ptr, ec] = std::from_chars(text.data(), last, out);
        const bool whole_text_consumed = ec == std::errc{} && ptr == last;
        if constexpr (std::floating_point<V>) {
            return whole_text_consumed && std::isfinite(out);
        } else {
            return whole_text_consumed;
        }
    }
}

template <data::FieldValue V>
bool ParseFieldValue(std::optional<std::string_view> text, V& out) {
    if constexpr (raden::util::IsOptionalV<V>) {
        if (!text) {
            out.reset();
            return true;
        }
        return ParseScalar(*text, out.emplace());
    } else {
        return text && ParseScalar(*text, out);
    }
}

template <data::ScalarFieldValue V>
std::string FormatScalar(const V& value, std::string_view field_name) {
    if constexpr (std::same_as<V, std::string>) {
        return value;
    } else if constexpr (std::same_as<V, bool>) {
        return value ? "true" : "false";
    } else {
        if constexpr (std::floating_point<V>) {
            if (!std::isfinite(value)) {
                throw raden::util::Exception("非有限値は書き出せません。field:" + std::string(field_name));
            }
        }
        std::array<char, 64> buffer{};
        const auto [ptr, ec] = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
        return std::string(buffer.data(), ptr);
    }
}

template <data::FieldValue V>
std::optional<std::string> FormatFieldValue(const V& value, std::string_view field_name) {
    if constexpr (raden::util::IsOptionalV<V>) {
        if (!value) {
            return std::nullopt;
        }
        return FormatScalar(*value, field_name);
    } else {
        return FormatScalar(value, field_name);
    }
}

}  // namespace detail

}  // namespace raden::io

#endif  // RADEN_IO_VALUE_CODEC_H
