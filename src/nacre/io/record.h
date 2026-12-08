#ifndef NACRE_IO_RECORD_H
#define NACRE_IO_RECORD_H

#include <algorithm>
#include <array>
#include <boost/pfr.hpp>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "nacre/data/record.h"
#include "nacre/data/report.h"
#include "nacre/data/schema.h"
#include "nacre/io/value_codec.h"
#include "nacre/util/exception.h"

namespace nacre::io {

namespace detail {

template <data::Record T>
std::array<std::optional<std::size_t>, data::detail::kFieldCount<T>> BindColumns(
    std::span<const std::string> column_names, std::string_view source,
    std::span<const data::detail::AbsentDecl<T>> absents = {}) {
    constexpr auto kNames = data::detail::FieldNames<T>();
    std::array<std::optional<std::size_t>, data::detail::kFieldCount<T>> column_of_field{};
    std::string missing;
    for (std::size_t field = 0; field < kNames.size(); ++field) {
        for (std::size_t column = 0; column < column_names.size(); ++column) {
            if (column_names[column] != kNames[field]) {
                continue;
            }
            if (column_of_field[field]) {
                throw nacre::util::Exception("列名が重複しています。column:" + std::string(kNames[field]) +
                                                 " source:" + std::string(source));
            }
            column_of_field[field] = column;
        }
        const auto declared = [field](const data::detail::AbsentDecl<T>& decl) { return decl.field == field; };
        if (!column_of_field[field] && std::ranges::none_of(absents, declared)) {
            missing += missing.empty() ? "" : ", ";
            missing += kNames[field];
        }
    }
    if (!missing.empty()) {
        throw nacre::util::Exception("必要な列がありません。columns:" + missing + " source:" + std::string(source));
    }
    return column_of_field;
}

template <data::Record T>
struct DecodedInput {
    std::vector<data::detail::DecodedRow<T>> rows;
    std::vector<const data::detail::AbsentDecl<T>*> filled;
};

template <data::Record T>
std::vector<const data::detail::AbsentDecl<T>*> FilledDecls(
    const std::array<std::optional<std::size_t>, data::detail::kFieldCount<T>>& column_of_field,
    std::span<const data::detail::AbsentDecl<T>> absents) {
    std::vector<const data::detail::AbsentDecl<T>*> filled;
    for (const data::detail::AbsentDecl<T>& decl : absents) {
        if (!column_of_field[decl.field]) {
            filled.push_back(&decl);
        }
    }
    return filled;
}

template <data::Record T>
void ReportFilledColumns(std::span<const data::detail::AbsentDecl<T>* const> filled, const data::Sink& sink) {
    for (const data::detail::AbsentDecl<T>* decl : filled) {
        if (!decl->replaced) {
            continue;
        }
        sink.Add(data::Violation{.row = std::nullopt,
                                 .source_line = std::nullopt,
                                 .rule_id = "present",
                                 .fields = {std::string(data::detail::FieldNames<T>()[decl->field])},
                                 .actual = std::nullopt,
                                 .replaced = decl->replaced,
                                 .disposition = data::Disposition::Replaced,
                                 .params = {}});
    }
}

template <std::size_t I, class GetText, class T>
void DecodeMember(const GetText& get_text, data::detail::DecodedRow<T>& decoded) {
    const std::optional<std::string_view> text = get_text(I);
    if (!ParseFieldValue(text, boost::pfr::get<I>(decoded.record))) {
        decoded.failures.push_back(
            data::detail::FieldFailure{.field = I, .text = text ? std::optional<std::string>(*text) : std::nullopt});
    }
}

template <data::Record T, class GetText>
data::detail::DecodedRow<T> DecodeRow(const GetText& get_text, std::optional<std::size_t> source_line,
                                      std::span<const data::detail::AbsentDecl<T>* const> filled = {}) {
    data::detail::DecodedRow<T> decoded{.record = T{}, .source_line = source_line, .failures = {}};
    const auto is_filled = [&](std::size_t field) {
        return std::ranges::any_of(filled,
                                   [field](const data::detail::AbsentDecl<T>* decl) { return decl->field == field; });
    };
    [&]<std::size_t... I>(std::index_sequence<I...>) {
        ((is_filled(I) ? void() : DecodeMember<I>(get_text, decoded)), ...);
    }(std::make_index_sequence<data::detail::kFieldCount<T>>{});
    for (const data::detail::AbsentDecl<T>* decl : filled) {
        decl->fill(decoded.record);
    }
    return decoded;
}

template <data::Record T>
std::array<std::optional<std::string>, data::detail::kFieldCount<T>> EncodeRow(const T& record) {
    constexpr auto kNames = data::detail::FieldNames<T>();
    std::array<std::optional<std::string>, data::detail::kFieldCount<T>> texts;
    [&]<std::size_t... I>(std::index_sequence<I...>) {
        ((texts[I] = FormatFieldValue(boost::pfr::get<I>(record), kNames[I])), ...);
    }(std::make_index_sequence<data::detail::kFieldCount<T>>{});
    return texts;
}

}  // namespace detail

}  // namespace nacre::io

#endif  // NACRE_IO_RECORD_H
