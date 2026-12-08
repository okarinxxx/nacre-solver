#ifndef RADEN_IO_CSV_H
#define RADEN_IO_CSV_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <istream>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "raden/data/record.h"
#include "raden/data/report.h"
#include "raden/data/schema.h"
#include "raden/io/record.h"
#include "raden/util/exception.h"
#include "raden/util/filesystem.h"

namespace raden::io {

/**
 * @brief CSV の区切り文字。`"`・CR・LF は区切り文字にできない。
 *
 * 文字の定数からは暗黙に作れ (`CsvOptions{.delimiter = ';'}`)、使えない文字は翻訳の時点で拒む。
 * 実行時に決まる文字は `FromChar` で作る。
 */
class CsvDelimiter {
   public:
    consteval CsvDelimiter(char delimiter) : delimiter_(Checked(delimiter)) {}

    /** @throws raden::util::Exception `delimiter` が `"`・CR・LF の場合。 */
    static CsvDelimiter FromChar(char delimiter) { return CsvDelimiter(Checked(delimiter), Unchecked{}); }

    constexpr char ToChar() const noexcept { return delimiter_; }

   private:
    struct Unchecked {};

    constexpr CsvDelimiter(char delimiter, Unchecked) noexcept : delimiter_(delimiter) {}

    static constexpr char Checked(char delimiter) {
        if (delimiter == '"' || delimiter == '\r' || delimiter == '\n') {
            throw raden::util::Exception("区切り文字に \"・CR・LF は使えません。");
        }
        return delimiter;
    }

    char delimiter_;
};

struct CsvOptions {
    CsvDelimiter delimiter = ',';
};

namespace detail {

struct CsvField {
    std::string text;
    bool quoted;
};

inline std::optional<std::string_view> CsvFieldText(const CsvField& field) {
    if (!field.quoted && field.text.empty()) {
        return std::nullopt;
    }
    return field.text;
}

class CsvTokenizer {
   public:
    CsvTokenizer(std::string_view content, CsvDelimiter delimiter, std::string_view source)
        : content_(content), delimiter_(delimiter.ToChar()), source_(source) {
        constexpr std::string_view kUtf8Bom = "\xEF\xBB\xBF";
        if (content_.starts_with(kUtf8Bom)) {
            position_ = kUtf8Bom.size();
        }
    }

    bool NextRecord(std::vector<CsvField>& fields) {
        fields.clear();
        if (position_ >= content_.size()) {
            return false;
        }
        record_line_ = line_;
        while (true) {
            fields.push_back(NextField());
            if (position_ >= content_.size()) {
                return true;
            }
            const char terminator = content_[position_];
            if (terminator == delimiter_) {
                ++position_;
                continue;
            }
            position_ += terminator == '\r' ? 2 : 1;
            ++line_;
            return true;
        }
    }

    std::size_t RecordLine() const noexcept { return record_line_; }

   private:
    bool AtLineEnd() const noexcept {
        const char current = content_[position_];
        return current == '\n' ||
               (current == '\r' && position_ + 1 < content_.size() && content_[position_ + 1] == '\n');
    }

    raden::util::Exception SyntaxError(std::string_view reason) const {
        return raden::util::Exception("CSV の構文が不正です (" + std::string(reason) +
                                          ")。line:" + std::to_string(field_line_) + " source:" + std::string(source_));
    }

    CsvField NextField() {
        field_line_ = line_;
        if (position_ >= content_.size() || content_[position_] != '"') {
            const std::size_t begin = position_;
            while (position_ < content_.size() && content_[position_] != delimiter_ && !AtLineEnd()) {
                if (content_[position_] == '"') {
                    throw SyntaxError("引用符で囲まれていないフィールドに \" があります");
                }
                ++position_;
            }
            return CsvField{.text = std::string(content_.substr(begin, position_ - begin)), .quoted = false};
        }

        ++position_;
        std::string text;
        while (true) {
            if (!(position_ < content_.size())) {
                throw SyntaxError("引用符が閉じていません");
            }
            const char current = content_[position_++];
            if (current == '"') {
                if (position_ < content_.size() && content_[position_] == '"') {
                    text += '"';
                    ++position_;
                    continue;
                }
                break;
            }
            if (current == '\n') {
                ++line_;
            }
            text += current;
        }
        if (!(content_.size() <= position_) && content_[position_] != delimiter_ && !AtLineEnd()) {
            throw SyntaxError("閉じ引用符の直後に区切り文字・行末以外の文字があります");
        }
        return CsvField{.text = std::move(text), .quoted = true};
    }

    std::string_view content_;
    char delimiter_;
    std::string_view source_;
    std::size_t position_ = 0;
    std::size_t line_ = 1;
    std::size_t record_line_ = 1;
    std::size_t field_line_ = 1;
};

inline std::string ReadExactly(std::istream& stream, std::uintmax_t size, const std::filesystem::path& path) {
    std::string content(static_cast<std::size_t>(size), '\0');
    stream.read(content.data(), static_cast<std::streamsize>(size));
    if (static_cast<std::uintmax_t>(stream.gcount()) != size) {
        throw raden::util::Exception("ファイルの読み込みに失敗しました。path:" + raden::util::PathToUtf8(path));
    }
    if (stream.peek() != std::char_traits<char>::eof()) {
        throw raden::util::Exception("読み込み中にファイルの大きさが変わりました。path:" +
                                         raden::util::PathToUtf8(path));
    }
    return content;
}

inline std::string ReadWholeFile(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        throw raden::util::Exception("ファイルを開けません。path:" + raden::util::PathToUtf8(path));
    }
    std::error_code error;
    const std::uintmax_t size = std::filesystem::file_size(path, error);
    if (error) {
        throw raden::util::Exception("ファイルの大きさを取れません。path:" + raden::util::PathToUtf8(path));
    }
    return ReadExactly(stream, size, path);
}

template <data::Record T>
DecodedInput<T> DecodeCsv(const std::filesystem::path& path, const CsvOptions& options,
                          std::span<const data::detail::AbsentDecl<T>> absents = {}) {
    const std::string source = raden::util::PathToUtf8(path);
    const std::string content = ReadWholeFile(path);
    CsvTokenizer tokenizer(content, options.delimiter, source);

    std::vector<CsvField> fields;
    if (!tokenizer.NextRecord(fields)) {
        throw raden::util::Exception("ヘッダ行がありません。source:" + source);
    }
    std::vector<std::string> column_names;
    column_names.reserve(fields.size());
    for (CsvField& field : fields) {
        column_names.push_back(std::move(field.text));
    }
    const auto column_of_field = BindColumns<T>(column_names, source, absents);
    DecodedInput<T> decoded{.rows = {}, .filled = FilledDecls<T>(column_of_field, absents)};

    while (tokenizer.NextRecord(fields)) {
        if (fields.size() != column_names.size()) {
            throw raden::util::Exception(
                "フィールド数がヘッダと異なります。expected:" + std::to_string(column_names.size()) +
                " actual:" + std::to_string(fields.size()) + " line:" + std::to_string(tokenizer.RecordLine()) +
                " source:" + source);
        }
        const auto get_text = [&](std::size_t field) { return CsvFieldText(fields[*column_of_field[field]]); };
        decoded.rows.push_back(DecodeRow<T>(get_text, tokenizer.RecordLine(), decoded.filled));
    }
    return decoded;
}

inline void AppendCsvField(const std::optional<std::string>& text, CsvDelimiter delimiter, std::string& out) {
    if (!text) {
        return;
    }
    const bool needs_quote =
        text->empty() || text->find_first_of(std::string{delimiter.ToChar(), '"', '\r', '\n'}) != std::string::npos;
    if (!needs_quote) {
        out += *text;
        return;
    }
    out += '"';
    for (const char c : *text) {
        out += c;
        if (c == '"') {
            out += '"';
        }
    }
    out += '"';
}

struct CsvContent {
    std::string text;
    std::size_t row_count = 0;
};

template <std::ranges::input_range R>
    requires data::Record<std::ranges::range_value_t<R>>
CsvContent FormatCsv(R&& records, CsvDelimiter delimiter) {
    using T = std::ranges::range_value_t<R>;
    CsvContent content;
    const auto append_line = [&](const auto& texts) {
        for (std::size_t field = 0; field < texts.size(); ++field) {
            if (field > 0) {
                content.text += delimiter.ToChar();
            }
            AppendCsvField(texts[field], delimiter, content.text);
        }
        content.text += "\r\n";
    };

    std::array<std::optional<std::string>, data::detail::kFieldCount<T>> header;
    constexpr auto kNames = data::detail::FieldNames<T>();
    for (std::size_t field = 0; field < kNames.size(); ++field) {
        header[field] = std::string(kNames[field]);
    }
    append_line(header);

    for (const T& record : records) {
        append_line(EncodeRow(record));
        ++content.row_count;
    }
    return content;
}

}  // namespace detail

/**
 * @brief CSV ファイルを読み込み、形の宣言で検証する。
 *
 * 1 行目をヘッダとし、ヘッダ名とメンバ名で列を対応付ける (列の順序は問わず、余分な列は無視する)。
 * 引用符なしの空欄は欠損として扱い、`std::optional` のメンバでだけ受け付ける。
 * 引用符付きの空文字列 (`""`) は空文字列の値として扱う。構文は RFC 4180 に沿う (引用符で囲んだ
 * フィールド・`""` のエスケープ・引用符の中の改行を扱い、行末は CRLF と LF を受け付け、先頭の UTF-8 BOM は
 * 読み飛ばす)。変換できない値は `Readable` の規則に従って扱い、その後に他の規則を登録順に適用する。
 * 違反は例外にせず sink に積む (各違反には CSV の物理行番号 `source_line` と出どころ `source` が付く)。
 * `Schema::Absent` を宣言したメンバは、対応する列が無ければ全ての行を宣言の値で埋め、`Or` の宣言なら
 * `present` の Replaced (警告) をメンバごとに 1 件、規則の違反より先に積む。
 *
 * @param sink `Report&` をそのまま渡すと出どころは path、`report.Source(名前)` を渡すとその名前になる。
 * @return 採用した行 (ファイル内の順)。
 * @throws raden::util::Exception ファイルを開けないか読み込めない場合、
 *         CSV の構文が不正な場合 (行番号は不正のあったフィールドの始まる行)、ヘッダ行が無い場合、
 *         ヘッダとフィールド数の異なる行がある場合 (空行も 1 フィールドの行として数える。ファイルの末尾の改行の後の
 *         余分な空行も同じ)、`Absent` の宣言が無いメンバの列が無いか列名が重複している場合。
 */
template <data::Record T, class Pending, raden::util::StrongIdType... Keys>
std::vector<T> ReadCsv(const std::filesystem::path& path, const data::Schema<T, Pending, Keys...>& schema,
                       const data::Sink& sink, const CsvOptions& options = {}) {
    static_assert(sizeof...(Keys) == 0,
                  "キー付きの Schema は ReadCsv に渡せません。ReadCsv(path, report) で読んだ行を data::Bind に"
                  "渡してください");
    const data::Sink sink_with_source = sink.WithDefault(raden::util::PathToUtf8(path));
    detail::DecodedInput<T> decoded = detail::DecodeCsv<T>(path, options, schema.AbsentDecls());
    detail::ReportFilledColumns<T>(decoded.filled, sink_with_source);
    return schema.CheckDecoded(std::move(decoded.rows), sink_with_source);
}

/**
 * @brief CSV ファイルを読み込み、変換できない値を報告に積む。
 *
 * 列の対応付けと値の変換は形の宣言付きの `ReadCsv` と同じ。変換できない値は `readable` の
 * Error として sink に積み、その行は返さない。
 *
 * @param sink 出どころの既定は形の宣言付きの `ReadCsv` と同じ。
 * @return 変換できた行 (ファイル内の順)。
 * @throws raden::util::Exception 形の宣言付きの `ReadCsv` と同じ。
 */
template <data::Record T>
std::vector<T> ReadCsv(const std::filesystem::path& path, const data::Sink& sink, const CsvOptions& options = {}) {
    return ReadCsv(path, data::Schema<T>(), sink, options);
}

/**
 * @brief CSV ファイルを読み込み、レコードの並びとして返す。
 *
 * 列の対応付けと値の変換は形の宣言付きの `ReadCsv` と同じ。
 *
 * @return 行はファイル内の順。
 * @throws raden::util::Exception 形の宣言付きの `ReadCsv` と同じ失敗に加え、
 *         値を変換できない箇所がある場合 (全件を集めてから `Report::ThrowIfErrors` の書式で送出する。
 *         各違反の出どころは path)。
 */
template <data::Record T>
std::vector<T> ReadCsv(const std::filesystem::path& path, const CsvOptions& options = {}) {
    data::Report report;
    std::vector<T> rows = ReadCsv<T>(path, report, options);
    report.ThrowIfErrors();
    return rows;
}

/**
 * @brief レコードの並びを CSV ファイルへ書き出す。
 *
 * 1 行目にメンバ名のヘッダを書き、行末は CRLF とする。欠損は引用符なしの空欄、
 * 空文字列は `""` として書き、`ReadCsv` で同じ値に読み戻せる形にする。
 * 浮動小数は値を失わずに読み戻せる最短の表現で書く。既存のファイルは上書きする。
 * 親のフォルダが無ければ、途中のフォルダも含めて作ってから書く。内容の組み立て中の例外 (非有限値など) では
 * フォルダを作らず、既存のファイルにも触れない。
 *
 * @throws raden::util::Exception 浮動小数のメンバが非有限値の場合、親のフォルダを作れない場合、
 *         ファイルを開けないか書き込みに失敗した場合。
 */
template <std::ranges::input_range R>
    requires data::Record<std::ranges::range_value_t<R>>
void WriteCsv(const std::filesystem::path& path, R&& records, const CsvOptions& options = {}) {
    const std::string content = detail::FormatCsv(std::forward<R>(records), options.delimiter).text;

    raden::util::CreateParentDirectory(path);
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    if (!stream) {
        throw raden::util::Exception("ファイルを開けません。path:" + raden::util::PathToUtf8(path));
    }
    stream.write(content.data(), static_cast<std::streamsize>(content.size()));
    stream.flush();
    if (!stream) {
        throw raden::util::Exception("ファイルへの書き込みに失敗しました。path:" +
                                         raden::util::PathToUtf8(path));
    }
}

}  // namespace raden::io

#endif  // RADEN_IO_CSV_H
