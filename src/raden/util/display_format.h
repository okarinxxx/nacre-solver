#ifndef RADEN_UTIL_DISPLAY_FORMAT_H
#define RADEN_UTIL_DISPLAY_FORMAT_H

#include <algorithm>
#include <boost/type_index.hpp>
#include <climits>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <vector>

#include "raden/util/strong_id.h"

namespace raden::util::detail {

inline constexpr std::size_t kDisplayListLimit = 10;

inline std::string JoinDisplayList(const std::span<const std::string> items, const std::size_t total_count) {
    const std::size_t shown = std::min(items.size(), kDisplayListLimit);
    std::string joined;
    for (std::size_t i = 0; i < shown; ++i) {
        if (i != 0) joined += ", ";
        joined += items[i];
    }
    if (total_count > shown) {
        joined += (shown == 0 ? "… ほか " : ", … ほか ") + std::to_string(total_count - shown) + " 件";
    }
    return joined;
}

inline std::string_view LastScopeComponent(const std::string_view pretty_name) {
    std::string_view name = pretty_name;
    for (const std::string_view keyword : {std::string_view("struct "), std::string_view("class "),
                                           std::string_view("enum "), std::string_view("union ")}) {
        if (name.starts_with(keyword)) {
            name.remove_prefix(keyword.size());
            break;
        }
    }
    std::size_t depth = 0;
    std::size_t start = 0;
    for (std::size_t i = 0; i < name.size(); ++i) {
        if (name[i] == '<') {
            ++depth;
        } else if (name[i] == '>' && depth > 0) {
            --depth;
        } else if (depth == 0 && name[i] == ':' && i + 1 < name.size() && name[i + 1] == ':') {
            start = i + 2;
            ++i;
        }
    }
    return name.substr(start);
}

inline std::string UnqualifiedTypeName(const std::string_view pretty_name) {
    std::string_view name = LastScopeComponent(pretty_name);
    name = name.substr(0, name.find('<'));
    while (!name.empty() && name.back() == ' ') name.remove_suffix(1);
    return std::string(name);
}

template <class T>
std::string_view TypeDisplayName();

inline std::string StripLeadingKindWord(const std::string_view pretty_name) {
    for (const std::string_view keyword : {std::string_view("struct "), std::string_view("class "),
                                           std::string_view("enum "), std::string_view("union ")}) {
        if (pretty_name.starts_with(keyword)) return std::string(pretty_name.substr(keyword.size()));
    }
    return std::string(pretty_name);
}

template <class T>
struct TypeDisplayNameTrait {
    static std::string Make() {
        if constexpr (std::is_same_v<T, bool>) {
            return "bool";
        } else if constexpr (std::is_integral_v<T>) {
            return std::string(std::is_signed_v<T> ? "int" : "uint") + std::to_string(sizeof(T) * CHAR_BIT);
        } else if constexpr (std::is_same_v<T, float>) {
            return "float";
        } else if constexpr (std::is_same_v<T, double>) {
            return "double";
        } else if constexpr (std::is_same_v<T, long double>) {
            return "long double";
        } else {
            const std::string pretty = boost::typeindex::type_id<T>().pretty_name();
            if (LastScopeComponent(pretty).find('<') == std::string_view::npos) return UnqualifiedTypeName(pretty);
            return StripLeadingKindWord(pretty);
        }
    }
};

template <template <class...> class C, class Full, class... P>
concept SameSpecializationWith = requires { requires std::is_same_v<C<P...>, Full>; };

template <template <class...> class C, class Full, class Prefix, class Rest>
struct ShortestTemplateArgs;
template <template <class...> class C, class Full, class... P, class... R>
struct ShortestTemplateArgs<C, Full, std::tuple<P...>, std::tuple<R...>> {
    static auto Pick() {
        if constexpr (sizeof...(R) == 0 || SameSpecializationWith<C, Full, P...>) {
            return std::type_identity<std::tuple<P...>>{};
        } else {
            return ShortestTemplateArgs<C, Full, std::tuple<P..., std::tuple_element_t<0, std::tuple<R...>>>,
                                        decltype(TupleTail(std::declval<std::tuple<R...>>()))>::Pick();
        }
    }

    template <class R0, class... Tail>
    static std::tuple<Tail...> TupleTail(std::tuple<R0, Tail...>);
};

template <class Args>
struct JoinedTypeDisplayNames;
template <class... A>
struct JoinedTypeDisplayNames<std::tuple<A...>> {
    static std::string Make() {
        std::string joined;
        ((joined += (joined.empty() ? "" : ", "), joined += TypeDisplayName<A>()), ...);
        return joined;
    }
};

template <template <class...> class C, class... Args>
struct TypeDisplayNameTrait<C<Args...>> {
    static std::string Make() {
        using Shortest =
            typename decltype(ShortestTemplateArgs<C, C<Args...>, std::tuple<>, std::tuple<Args...>>::Pick())::type;
        const std::string name = UnqualifiedTypeName(boost::typeindex::type_id<C<Args...>>().pretty_name());
        if constexpr (std::tuple_size_v<Shortest> == 0) {
            return name;
        } else {
            return name + "<" + JoinedTypeDisplayNames<Shortest>::Make() + ">";
        }
    }
};

template <class Tag>
struct TypeDisplayNameTrait<raden::util::StrongId<Tag>> {
    static std::string Make() { return UnqualifiedTypeName(boost::typeindex::type_id<Tag>().pretty_name()); }
};

template <>
struct TypeDisplayNameTrait<std::string> {
    static std::string Make() { return "string"; }
};

template <class T>
std::string_view TypeDisplayName() {
    static const std::string name = TypeDisplayNameTrait<std::remove_cv_t<T>>::Make();
    return name;
}

inline std::string EscapeMarkdownCell(const std::string_view text) {
    std::string escaped;
    escaped.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (c == '\\') {
            escaped += "\\\\";
        } else if (c == '|') {
            escaped += "\\|";
        } else if (c == '\r') {
            escaped += ' ';
            if (i + 1 < text.size() && text[i + 1] == '\n') ++i;
        } else if (c == '\n') {
            escaped += ' ';
        } else {
            escaped += c;
        }
    }
    return escaped;
}

inline void AppendMarkdownRow(std::string& out, const std::vector<std::string>& cells) {
    out += "|";
    for (const std::string& cell : cells) out += " " + EscapeMarkdownCell(cell) + " |";
    out += "\n";
}

inline void AppendMarkdownTable(std::string& out, const std::vector<std::string>& header,
                                const std::vector<std::vector<std::string>>& rows) {
    if (rows.empty()) {
        out += "無し\n";
        return;
    }
    AppendMarkdownRow(out, header);
    out += "|";
    for (std::size_t i = 0; i < header.size(); ++i) out += "---|";
    out += "\n";
    for (const std::vector<std::string>& row : rows) AppendMarkdownRow(out, row);
}

}  // namespace raden::util::detail

#endif  // RADEN_UTIL_DISPLAY_FORMAT_H
