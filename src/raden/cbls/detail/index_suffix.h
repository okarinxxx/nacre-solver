#ifndef RADEN_CBLS_DETAIL_INDEX_SUFFIX_H
#define RADEN_CBLS_DETAIL_INDEX_SUFFIX_H

#include <cstddef>
#include <string>
#include <string_view>

namespace raden::cbls::detail {

inline void AppendIndexSuffix(std::string& name, const std::size_t index) {
    name += "[";
    name += std::to_string(index);
    name += "]";
}

inline std::string_view StripIndexSuffixes(const std::string_view name, const std::size_t max_depth) {
    std::string_view stripped = name;
    for (std::size_t level = 0; level < max_depth; ++level) {
        if (!stripped.ends_with(']')) break;
        const std::size_t open = stripped.rfind('[');
        const std::size_t digits_begin = open + 1;
        const std::size_t digits_end = stripped.size() - 1;
        const bool would_empty_name = open == 0;
        if (open == std::string_view::npos || would_empty_name || digits_begin >= digits_end) break;
        const std::string_view digits = stripped.substr(digits_begin, digits_end - digits_begin);
        bool all_digits = true;
        for (const char c : digits) all_digits = all_digits && c >= '0' && c <= '9';
        if (!all_digits) break;
        stripped = stripped.substr(0, open);
    }
    return stripped;
}

}  // namespace raden::cbls::detail

#endif  // RADEN_CBLS_DETAIL_INDEX_SUFFIX_H
