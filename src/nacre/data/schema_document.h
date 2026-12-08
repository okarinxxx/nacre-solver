#ifndef NACRE_DATA_SCHEMA_DOCUMENT_H
#define NACRE_DATA_SCHEMA_DOCUMENT_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include "nacre/data/record.h"
#include "nacre/data/report.h"
#include "nacre/data/schema.h"
#include "nacre/util/display_format.h"
#include "nacre/util/filesystem.h"
#include "nacre/util/strong_id.h"
#include "nacre/util/traits.h"

namespace nacre::data {

namespace detail {

struct ColumnSpec {
    std::string name;
    std::string type_name;
    bool nullable = false;
};

struct KeySpec {
    std::vector<std::string> fields;
    std::string dict_type_name;
    bool issues = false;
    std::source_location location;
};

struct AbsentSpec {
    std::string field;
    bool warns = false;
    std::optional<std::string> fill;
    std::source_location location;
};

enum class RuleApplication : std::uint8_t {
    EachRow,
    ReadOnly,
};

struct RuleSpec {
    std::optional<std::string> field;
    RuleApplication application = RuleApplication::EachRow;
    std::string condition;
    std::string id;
    Disposition disposition = Disposition::Error;
    std::string fallback;
    bool quiet = false;
    std::string note;
    std::source_location location;
};

struct TableSpec {
    std::string name;
    std::vector<ColumnSpec> columns;
    std::vector<KeySpec> keys;
    std::vector<AbsentSpec> absents;
    std::vector<RuleSpec> rules;
};

inline std::string FormatSourceLocation(const std::string_view file_name, const std::uint_least32_t line,
                                        const std::filesystem::path& markdown_dir) {
    const auto to_text = [](const std::filesystem::path& path) {
        const std::u8string text = path.generic_u8string();
        return std::string(reinterpret_cast<const char*>(text.data()), text.size());
    };
    std::u8string utf8;
    utf8.reserve(file_name.size());
    for (const char c : file_name) utf8.push_back(static_cast<char8_t>(c));
    const std::filesystem::path normal = std::filesystem::path(utf8).lexically_normal();
    const std::string line_text = std::to_string(line);
    if (normal.is_absolute()) {
        const std::filesystem::path relative = normal.lexically_relative(markdown_dir.lexically_normal());
        if (!relative.empty()) {
            std::string target;
            for (const char c : to_text(relative)) {
                switch (c) {
                    case '%':
                        target += "%25";
                        break;
                    case '#':
                        target += "%23";
                        break;
                    case '?':
                        target += "%3F";
                        break;
                    case '<':
                        target += "%3C";
                        break;
                    case '>':
                        target += "%3E";
                        break;
                    default:
                        target += c;
                        break;
                }
            }
            return "[" + to_text(normal.filename()) + ":" + line_text + "](<" + target + "#L" + line_text + ">)";
        }
    }
    return to_text(normal) + ":" + line_text;
}

inline std::string DispositionText(const Disposition disposition, const std::string_view fallback) {
    switch (disposition) {
        case Disposition::Error:
            return "不採用 (エラー)";
        case Disposition::Replaced:
            return std::string(fallback) + " に置き換え (警告)";
        case Disposition::Dropped:
            return "行を除く (警告)";
    }
    return {};
}

inline std::string FormatSchemaMarkdown(const std::span<const TableSpec> tables,
                                        const std::filesystem::path& markdown_dir) {
    std::string out = "# データの仕様 (自動出力)\n";
    const auto append_section = [&out](const std::string_view heading, const std::string_view preface,
                                       const std::vector<std::string>& header,
                                       const std::vector<std::vector<std::string>>& rows) {
        if (rows.empty()) return;
        out += "\n";
        out += heading;
        out += "\n\n";
        if (!preface.empty()) {
            out += preface;
            out += "\n\n";
        }
        nacre::util::detail::AppendMarkdownTable(out, header, rows);
    };
    for (const TableSpec& table : tables) {
        out += "\n## " + nacre::util::detail::EscapeMarkdownCell(table.name) + "\n";

        std::vector<std::vector<std::string>> column_rows;
        for (const ColumnSpec& column : table.columns) {
            column_rows.push_back({column.name, column.type_name, column.nullable ? "可" : "不可"});
        }
        append_section("### 列",
                       "読み込み (ReadCsv / ReadDb) では、全ての列が型として読めること (読めなければ" +
                           DispositionText(kUnreadableDisposition, "") + "。規則の表に「" + Readable{}.Describe() +
                           "」の規則がある列はその扱い)。",
                       {"列", "型", "欠損"}, column_rows);

        std::vector<std::vector<std::string>> key_rows;
        for (std::size_t i = 0; i < table.keys.size(); ++i) {
            const KeySpec& key = table.keys[i];
            std::string fields;
            for (std::size_t k = 0; k < key.fields.size(); ++k) fields += (k == 0 ? "" : ", ") + key.fields[k];
            key_rows.push_back({std::to_string(i + 1), fields, key.dict_type_name,
                                key.issues
                                    ? std::string("発行 (行の順に採番)")
                                    : "解決 (辞書に無ければ" + DispositionText(kUnresolvedKeyDisposition, "") + ")",
                                FormatSourceLocation(key.location.file_name(), key.location.line(), markdown_dir)});
        }
        append_section("### キー",
                       "同じキー (の組) の 2 行目以降は" + DispositionText(kDuplicateKeyDisposition, "") + "。",
                       {"次元", "列", "辞書", "扱い", "場所"}, key_rows);

        std::vector<std::vector<std::string>> absent_rows;
        for (const AbsentSpec& absent : table.absents) {
            const std::string fill = !absent.warns ? std::string("欠損にする")
                                     : absent.fill ? "'" + *absent.fill + "' で埋める (警告)"
                                                   : std::string("欠損で埋める (警告)");
            absent_rows.push_back(
                {absent.field, fill,
                 FormatSourceLocation(absent.location.file_name(), absent.location.line(), markdown_dir)});
        }
        append_section("### 列が無いときの埋め方", "", {"列", "埋め方", "場所"}, absent_rows);

        std::vector<std::vector<std::string>> rule_rows;
        for (std::size_t i = 0; i < table.rules.size(); ++i) {
            const RuleSpec& rule = table.rules[i];
            std::string condition = rule.condition;
            switch (rule.application) {
                case RuleApplication::EachRow:
                    break;
                case RuleApplication::ReadOnly:
                    condition += " (読み込みのときだけ)";
                    break;
            }
            std::string disposition = DispositionText(rule.disposition, rule.fallback);
            if (rule.quiet) disposition += "、一覧に載せず件数だけ数える";
            rule_rows.push_back({std::to_string(i + 1), rule.field.value_or("(行)"), condition, disposition, rule.id,
                                 rule.note,
                                 FormatSourceLocation(rule.location.file_name(), rule.location.line(), markdown_dir)});
        }
        append_section("### 規則 (評価の順)", "", {"#", "対象", "条件", "違反したとき", "ID", "説明", "場所"},
                       rule_rows);
    }
    return out;
}

}  // namespace detail

/**
 * @brief 表の形の宣言 (`Schema`) を集め、人が読む仕様の Markdown (データの仕様 (自動出力)) として書き出す。
 * @note `Table::Column` に渡す `Or` / `Sparse` (行の無いキーの扱い) は載らない。
 * @note 宣言した場所のリンクはビルドした機械のソースのパスを指し、ほかの機械で開くと切れる。
 */
class SchemaDocument {
   public:
    /**
     * @brief 表の形の宣言を写して足す。
     * @param name 節の見出しに使う。一意でなくてよい。
     * @param schema 呼んだ時点の宣言を写し、`Schema` と辞書への参照は持たない。
     * @post 書き出す表の仕様の末尾に、次を写した `detail::TableSpec` が加わる。
     *       - 列はレコードの全メンバ (宣言順)。型は `util::detail::TypeDisplayName`
     *         (`std::optional` は中身の型で、nullable にする)。
     *       - キーは `Schema::KeyDecls` の宣言順。
     *         辞書の型の表示名は `util::detail::TypeDisplayName<キーの型>`。
     *       - 列が無いときの埋め方は `Schema::AbsentDecls` の宣言順。
     *         `Absent(…, Or(値))` は warns で、fill は値の表記 (値が欠損なら無し)。
     *         `Absent(…, Sparse)` は warns でなく、fill は無し。
     *       - 規則は `Schema` が評価する順 (`Readable` の規則を先に登録順、続けて他の規則を登録順)。
     *         条件の文・置き換えの表記・説明・場所は `Field` / `Row` / `Fallback` / `Note` が記録したもの。
     *         application は、`Readable` 以外の規則は EachRow、`Readable` の規則は ReadOnly。
     */
    template <Record T, class Pending, nacre::util::StrongIdType... Keys>
    void Add(std::string name, const Schema<T, Pending, Keys...>& schema) {
        constexpr auto kNames = detail::FieldNames<T>();
        detail::TableSpec table{.name = std::move(name)};
        [&]<std::size_t... I>(std::index_sequence<I...>) {
            (table.columns.push_back(ColumnSpecOf<boost::pfr::tuple_element_t<I, T>>(kNames[I])), ...);
        }(std::make_index_sequence<detail::kFieldCount<T>>{});
        std::apply([&](const auto&... keys) { (table.keys.push_back(KeySpecOf(keys)), ...); }, schema.KeyDecls());
        for (const detail::AbsentDecl<T>& absent : schema.AbsentDecls()) {
            table.absents.push_back(detail::AbsentSpec{.field = std::string(kNames[absent.field]),
                                                       .warns = absent.replaced.has_value(),
                                                       .fill = absent.replaced && *absent.replaced
                                                                   ? std::optional<std::string>(**absent.replaced)
                                                                   : std::nullopt,
                                                       .location = absent.location});
        }
        std::vector<const detail::RuleEntry<T>*> ordered;
        for (const detail::RuleEntry<T>& rule : schema.entries_) ordered.push_back(&rule);
        std::ranges::stable_sort(ordered, {}, [](const detail::RuleEntry<T>* rule) {
            return Schema<T, Pending, Keys...>::EvaluationStage(*rule);
        });
        for (const detail::RuleEntry<T>* entry : ordered) {
            const detail::RuleEntry<T>& rule = *entry;
            const detail::RuleApplication application =
                Schema<T, Pending, Keys...>::EvaluationStage(rule) == Schema<T, Pending, Keys...>::kReadStage
                    ? detail::RuleApplication::ReadOnly
                    : detail::RuleApplication::EachRow;
            table.rules.push_back(
                detail::RuleSpec{.field = rule.field ? std::optional<std::string>(kNames[*rule.field]) : std::nullopt,
                                 .application = application,
                                 .condition = rule.condition_text,
                                 .id = rule.id,
                                 .disposition = rule.disposition,
                                 .fallback = rule.fallback_text,
                                 .quiet = rule.quiet,
                                 .note = rule.note,
                                 .location = rule.location});
        }
        tables_.push_back(std::move(table));
    }

    /**
     * @brief 足した表の仕様を、足した順に Markdown のファイルへ書き出す。
     * @param path 空パスなら何もしない。相対パスは今の作業フォルダを基準にする。
     * @post 空でないパスなら、その位置のファイルの内容は次になる (既存のファイルは上書きする)。
     *       `detail::FormatSchemaMarkdown(<足した表>, <path を絶対パスにしたものの親フォルダ>)`。
     *       Windows では行の区切りの `\n` が `\r\n` になる。
     * @throws nacre::util::Exception 親フォルダの作成・ファイルを開くこと・書き込みに失敗した場合。
     */
    void Write(const std::filesystem::path& path) const {
        if (path.empty()) return;
        nacre::util::WriteDataFile(
            path, detail::FormatSchemaMarkdown(tables_, std::filesystem::absolute(path).parent_path()));
    }

   private:
    template <class M>
    static detail::ColumnSpec ColumnSpecOf(const std::string_view name) {
        return detail::ColumnSpec{
            .name = std::string(name),
            .type_name = std::string(nacre::util::detail::TypeDisplayName<nacre::util::UnwrapOptionalT<M>>()),
            .nullable = nacre::util::IsOptionalV<M>};
    }

    template <Record T, nacre::util::StrongIdType K>
    static detail::KeySpec KeySpecOf(const detail::KeyDecl<T, K>& decl) {
        return detail::KeySpec{.fields = std::vector<std::string>(decl.fields.begin(), decl.fields.end()),
                               .dict_type_name = std::string(nacre::util::detail::TypeDisplayName<K>()),
                               .issues = decl.issues,
                               .location = decl.location};
    }

    std::vector<detail::TableSpec> tables_;
};

}  // namespace nacre::data

#endif  // NACRE_DATA_SCHEMA_DOCUMENT_H
