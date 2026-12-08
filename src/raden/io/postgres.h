#ifndef RADEN_IO_POSTGRES_H
#define RADEN_IO_POSTGRES_H

#include <libpq-fe.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <concepts>
#include <cstddef>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

#include "raden/data/record.h"
#include "raden/data/report.h"
#include "raden/data/schema.h"
#include "raden/io/csv.h"
#include "raden/io/record.h"
#include "raden/util/exception.h"

namespace raden::io {

namespace detail {

template <class V>
concept SqlParam = std::same_as<V, std::nullopt_t> || data::FieldValue<V> ||
                   (std::convertible_to<const V&, std::string_view> && !std::same_as<V, std::nullptr_t>);

inline void RejectNul(std::string_view text, std::string_view where) {
    if (text.find('\0') != std::string_view::npos) {
        throw raden::util::Exception("NUL を含む文字列は PostgreSQL へ送れません。" + std::string(where));
    }
}

template <class V>
std::optional<std::string> FormatParam(const V& value) {
    static_assert(!std::same_as<V, std::nullptr_t>, "SQL のパラメータの NULL は std::nullopt で渡してください");
    static_assert(std::same_as<V, std::nullptr_t> || SqlParam<V>,
                  "SQL のパラメータには FieldValue を満たす値か文字列を渡してください");
    std::optional<std::string> text;
    if constexpr (std::same_as<V, std::nullopt_t>) {
        return std::nullopt;
    } else if constexpr (data::FieldValue<V>) {
        text = FormatFieldValue(value, "parameter");
    } else {
        if constexpr (std::is_pointer_v<V>) {
            if (value == nullptr) {
                throw raden::util::Exception(
                    "SQL のパラメータに null のポインタは渡せません。NULL は std::nullopt で渡してください。");
            }
        }
        text = std::string(std::string_view(value));
    }
    if (text) {
        RejectNul(*text, "parameter");
    }
    return text;
}

}  // namespace detail

/**
 * @brief PostgreSQL への 1 本の接続。
 *
 * 破棄時に接続を閉じる。閉じた時点で終わっていないトランザクションはサーバがロールバックする。
 * クライアントの文字コードは UTF-8 に固定する。サーバからの通知 (NOTICE 等) は既定で捨てる。
 *
 * @note スレッド安全性: 1 つの接続を複数スレッドから同時に使ってはならない。
 */
class Connection {
   public:
    /**
     * @brief 接続する。
     * @param conninfo libpq の接続文字列 (`host=... dbname=... user=...` または URI)。
     * @throws raden::util::Exception 接続できない場合、またはクライアントの文字コードを設定できない場合。
     */
    explicit Connection(const std::string& conninfo) : connection_(PQconnectdb(conninfo.c_str()), &PQfinish) {
        if (connection_ == nullptr) {
            throw raden::util::Exception("PostgreSQL へ接続できません (メモリ不足)。");
        }
        if (PQstatus(connection_.get()) != CONNECTION_OK) {
            throw raden::util::Exception("PostgreSQL へ接続できません。" + LastError());
        }
        if (PQsetClientEncoding(connection_.get(), "UTF8") != 0) {
            throw raden::util::Exception("クライアントの文字コードを UTF8 に設定できません。" + LastError());
        }
        PQsetNoticeProcessor(connection_.get(), [](void*, const char*) {}, nullptr);
    }

    /**
     * @brief SQL 文を実行する (結果の行は使わない)。
     *
     * パラメータは `$1`, `$2`, ... で参照する。値は SQL へ埋め込まず、文字列として別に送る。
     *
     * @param sql 1 文に限る。
     * @param params パラメータ (`FieldValue` を満たす値か、文字列。`std::nullopt` は NULL)。
     * @return 文が処理した行の数 (INSERT / UPDATE / DELETE は対象の行数、SELECT は結果の行数)。
     *         行数を持たない文 (DDL・`BEGIN` 等) では 0。
     * @throws raden::util::Exception 実行に失敗した場合、SQL かパラメータの文字列が NUL を含む場合、パラメータが
     *         非有限値・null のポインタの場合 (送信前)。
     */
    template <class... Params>
    std::size_t Execute(const std::string& sql, const Params&... params);

    /**
     * @brief 接続の生のハンドルを返す。
     * @return 所有権は移らない。
     */
    PGconn* Handle() const noexcept { return connection_.get(); }

    /**
     * @brief 直近のエラーメッセージを返す。
     * @return 末尾の改行は除く。
     */
    std::string LastError() const {
        std::string message = PQerrorMessage(connection_.get());
        while (!message.empty() && (message.back() == '\n' || message.back() == '\r')) {
            message.pop_back();
        }
        return message;
    }

   private:
    std::unique_ptr<PGconn, decltype(&PQfinish)> connection_{nullptr, &PQfinish};
};

namespace detail {

using ResultPtr = std::unique_ptr<PGresult, decltype(&PQclear)>;

inline std::string QuoteIdentifier(Connection& connection, std::string_view name) {
    const std::unique_ptr<char, decltype(&PQfreemem)> quoted(
        PQescapeIdentifier(connection.Handle(), name.data(), name.size()), &PQfreemem);
    if (quoted == nullptr) {
        throw raden::util::Exception("識別子を引用できません。" + connection.LastError() +
                                         " name:" + std::string(name));
    }
    return std::string(quoted.get());
}

inline std::string QuoteTableName(Connection& connection, std::string_view table) {
    RejectNul(table, "table");
    const std::size_t dot = table.find('.');
    const bool qualified = dot != std::string_view::npos;
    const std::string_view schema = qualified ? table.substr(0, dot) : std::string_view();
    const std::string_view name = qualified ? table.substr(dot + 1) : table;
    if (name.empty() || (qualified && schema.empty()) || name.find('.') != std::string_view::npos) {
        throw raden::util::Exception("表名は `表` か `スキーマ.表` の形で、各部を空にできません。table:" +
                                         std::string(table));
    }
    return (qualified ? QuoteIdentifier(connection, schema) + "." : std::string()) + QuoteIdentifier(connection, name);
}

template <class... Params>
ResultPtr Query(Connection& connection, const std::string& sql, const Params&... params) {
    RejectNul(sql, "sql");
    const std::array<std::optional<std::string>, sizeof...(Params)> texts{FormatParam(params)...};
    std::array<const char*, sizeof...(Params)> values{};
    for (std::size_t i = 0; i < texts.size(); ++i) {
        values[i] = texts[i] ? texts[i]->c_str() : nullptr;
    }
    ResultPtr result(PQexecParams(connection.Handle(), sql.c_str(), static_cast<int>(values.size()), nullptr,
                                  values.empty() ? nullptr : values.data(), nullptr, nullptr, 0),
                     &PQclear);
    const ExecStatusType status = result ? PQresultStatus(result.get()) : PGRES_FATAL_ERROR;
    if (status != PGRES_COMMAND_OK && status != PGRES_TUPLES_OK) {
        throw raden::util::Exception("SQL の実行に失敗しました。" + connection.LastError() + " sql:" + sql);
    }
    return result;
}

template <data::Record T>
DecodedInput<T> DecodeResult(const PGresult* result, std::string_view source,
                             std::span<const data::detail::AbsentDecl<T>> absents = {}) {
    const int column_count = PQnfields(result);
    std::vector<std::string> column_names;
    column_names.reserve(static_cast<std::size_t>(column_count));
    for (int column = 0; column < column_count; ++column) {
        column_names.emplace_back(PQfname(result, column));
    }
    const auto column_of_field = BindColumns<T>(column_names, source, absents);
    DecodedInput<T> decoded{.rows = {}, .filled = FilledDecls<T>(column_of_field, absents)};

    const int row_count = PQntuples(result);
    decoded.rows.reserve(static_cast<std::size_t>(row_count));
    for (int row = 0; row < row_count; ++row) {
        const auto get_text = [&](std::size_t field) -> std::optional<std::string_view> {
            const int column = static_cast<int>(*column_of_field[field]);
            if (PQgetisnull(result, row, column) != 0) {
                return std::nullopt;
            }
            return std::string_view(PQgetvalue(result, row, column),
                                    static_cast<std::size_t>(PQgetlength(result, row, column)));
        };
        decoded.rows.push_back(DecodeRow<T>(get_text, std::nullopt, decoded.filled));
    }
    return decoded;
}

}  // namespace detail

template <class... Params>
std::size_t Connection::Execute(const std::string& sql, const Params&... params) {
    const detail::ResultPtr result = detail::Query(*this, sql, params...);
    const std::string_view text = PQcmdTuples(result.get());
    std::size_t count = 0;
    std::from_chars(text.data(), text.data() + text.size(), count);
    return count;
}

/**
 * @brief 接続の上の 1 つのトランザクション。
 *
 * 構築時に `BEGIN` を送り、`Commit()` で確定する。確定しないまま破棄すると、ロールバックする。
 * 入れ子には対応しない。
 *
 * @note 接続より先に破棄すること。
 */
class Transaction {
   public:
    /**
     * @brief トランザクションを始める。
     * @throws raden::util::Exception 接続が既にトランザクション中の場合、`BEGIN` に失敗した場合。
     */
    explicit Transaction(Connection& connection) : connection_(connection) {
        if (PQtransactionStatus(connection_.Handle()) != PQTRANS_IDLE) {
            throw raden::util::Exception("トランザクションを開始できません。接続が既にトランザクション中です。");
        }
        connection_.Execute("BEGIN");
    }

    /**
     * @brief 確定していなければロールバックする。
     *
     * 接続がトランザクション中でなければ (利用者が `COMMIT` / `ROLLBACK` を送った後など) 何もしない。
     * ロールバックの失敗は無視する。
     */
    ~Transaction() {
        if (committed_) {
            return;
        }
        const PGTransactionStatusType status = PQtransactionStatus(connection_.Handle());
        if (status == PQTRANS_INTRANS || status == PQTRANS_INERROR) {
            PQclear(PQexec(connection_.Handle(), "ROLLBACK"));
        }
    }

    Transaction(const Transaction&) = delete;
    Transaction& operator=(const Transaction&) = delete;
    Transaction(Transaction&&) = delete;
    Transaction& operator=(Transaction&&) = delete;

    /**
     * @brief トランザクションを確定する。
     * @throws raden::util::Exception 中で失敗した文があってトランザクションが中断している場合 (何も確定しない)、
     *         トランザクションが既に終わっている場合、`COMMIT` に失敗した場合。
     */
    void Commit() {
        // 中断中の COMMIT はサーバが ROLLBACK として成功扱いで返すため、送る前に止める
        switch (PQtransactionStatus(connection_.Handle())) {
            case PQTRANS_INERROR:
                throw raden::util::Exception(
                    "トランザクションを確定できません。中で失敗した文があったため中断しています。");
            case PQTRANS_IDLE:
                throw raden::util::Exception("トランザクションを確定できません。既に終わっています。");
            case PQTRANS_ACTIVE:
            case PQTRANS_INTRANS:
            case PQTRANS_UNKNOWN:
            default:
                break;
        }
        connection_.Execute("COMMIT");
        committed_ = true;
    }

   private:
    Connection& connection_;
    bool committed_ = false;
};

/**
 * @brief 問い合わせの結果を読み込み、形の宣言で検証する。
 *
 * 結果の列名とメンバ名で列を対応付ける (大文字小文字を区別する。余分な列は無視する)。
 * 値のテキストの受け付け方は `ReadCsv` と同じ。
 * NULL は `std::optional` のメンバでだけ受け付ける。変換できない値は `Readable` の規則に従って扱い、
 * その後に他の規則を登録順に適用する。違反は例外にせず sink に積む。
 * 違反の `source_line` は無く、位置は結果の順番で表される。
 * `Schema::Absent` を宣言したメンバは、対応する列が無ければ全ての行を宣言の値で埋め、`Or` の宣言なら
 * `present` の Replaced (警告) をメンバごとに 1 件、規則の違反より先に積む。
 *
 * @param sink `Report&` をそのまま渡すと出どころは sql、`report.Source(名前)` を渡すとその名前になる。
 * @param sql 1 文に限る。パラメータは `$1`, `$2`, ... で参照する。
 * @return 採用した行 (結果の順)。
 * @throws raden::util::Exception 実行に失敗した場合、SQL かパラメータの文字列が NUL を含む場合、パラメータが
 *         非有限値・null のポインタの場合 (送信前)、`Absent` の宣言が無いメンバの列が無いか列名が重複している場合。
 */
template <data::Record T, class Pending, raden::util::StrongIdType... Keys, class... Params>
std::vector<T> ReadDb(Connection& connection, const data::Schema<T, Pending, Keys...>& schema, const data::Sink& sink,
                      const std::string& sql, const Params&... params) {
    static_assert(sizeof...(Keys) == 0,
                  "キー付きの Schema は ReadDb に渡せません。ReadDb(connection, report, sql) で読んだ行を "
                  "data::Bind に渡してください");
    const detail::ResultPtr result = detail::Query(connection, sql, params...);
    const data::Sink sink_with_source = sink.WithDefault(sql);
    detail::DecodedInput<T> decoded = detail::DecodeResult<T>(result.get(), sql, schema.AbsentDecls());
    detail::ReportFilledColumns<T>(decoded.filled, sink_with_source);
    return schema.CheckDecoded(std::move(decoded.rows), sink_with_source);
}

/**
 * @brief 問い合わせの結果を読み込み、変換できない値を報告に積む。
 *
 * 列の対応付けと値の変換は形の宣言付きの `ReadDb` と同じ。変換できない値は `readable` の
 * Error として sink に積み、その行は返さない。
 *
 * @param sink 出どころの既定は形の宣言付きの `ReadDb` と同じ。
 * @param sql 1 文に限る。
 * @return 変換できた行 (結果の順)。
 * @throws raden::util::Exception 実行に失敗した場合、SQL かパラメータの文字列が NUL を含む場合、パラメータが
 *         非有限値・null のポインタの場合 (送信前)、必要な列が無いか列名が重複している場合。
 */
template <data::Record T, class... Params>
std::vector<T> ReadDb(Connection& connection, const data::Sink& sink, const std::string& sql, const Params&... params) {
    return ReadDb(connection, data::Schema<T>(), sink, sql, params...);
}

/**
 * @brief 問い合わせの結果を読み込み、レコードの並びとして返す。
 *
 * 列の対応付けと値の変換は形の宣言付きの `ReadDb` と同じ。
 *
 * @param sql 1 文に限る。パラメータは `$1`, `$2`, ... で参照する。
 * @return 行は結果の順。
 * @throws raden::util::Exception 実行に失敗した場合、SQL かパラメータの文字列が NUL を含む場合、パラメータが
 *         非有限値・null のポインタの場合 (送信前)、必要な列が無いか列名が重複している場合、値を変換できない
 *         箇所がある場合 (全件を集めてから `Report::ThrowIfErrors` の書式で送出する)。
 */
template <data::Record T, class... Params>
std::vector<T> ReadDb(Connection& connection, const std::string& sql, const Params&... params) {
    data::Report report;
    std::vector<T> rows = ReadDb<T>(connection, report, sql, params...);
    report.ThrowIfErrors();
    return rows;
}

namespace detail {

template <data::Record T>
void AppendCopyLine(const T& record, std::string& out) {
    constexpr auto kNames = data::detail::FieldNames<T>();

    const auto texts = EncodeRow(record);
    const std::size_t line_begin = out.size();
    for (std::size_t field = 0; field < texts.size(); ++field) {
        if (texts[field]) {
            RejectNul(*texts[field], "column:" + std::string(kNames[field]));
        }
        if (field > 0) {
            out += ',';
        }
        AppendCsvField(texts[field], ',', out);
    }
    // 引用符なしの \. だけの行は、PostgreSQL 17 以前の COPY がデータの終端とみなし以降の行を黙って捨てる
    if (std::string_view(out).substr(line_begin) == R"(\.)") {
        out.replace(line_begin, std::string::npos, R"("\.")");
    }
    out += '\n';
}

inline constexpr std::size_t kCopyChunkSize = std::size_t{1} << 20;

inline bool SendCopyData(PGconn* handle, std::string_view data) {
    // PQputCopyData は長さを int で受けるので、int に収まる大きさに分けて送る
    for (std::size_t offset = 0; offset < data.size(); offset += kCopyChunkSize) {
        const std::size_t size = std::min(kCopyChunkSize, data.size() - offset);
        if (PQputCopyData(handle, data.data() + offset, static_cast<int>(size)) != 1) {
            return false;
        }
    }
    return true;
}

class CopyInAbortGuard {
   public:
    explicit CopyInAbortGuard(PGconn* handle) noexcept : handle_(handle) {}

    ~CopyInAbortGuard() {
        if (handle_ == nullptr) {
            return;
        }
        PQputCopyEnd(handle_, "送信の途中で例外が発生しました");
        while (PGresult* raw = PQgetResult(handle_)) {
            PQclear(raw);
        }
    }

    CopyInAbortGuard(const CopyInAbortGuard&) = delete;
    CopyInAbortGuard& operator=(const CopyInAbortGuard&) = delete;
    CopyInAbortGuard(CopyInAbortGuard&&) = delete;
    CopyInAbortGuard& operator=(CopyInAbortGuard&&) = delete;

    void Release() noexcept { handle_ = nullptr; }

   private:
    PGconn* handle_;
};

}  // namespace detail

/**
 * @brief レコードの並びを表へ一括投入する (COPY)。
 *
 * 列はメンバ名で指定する (大文字小文字を区別する)。表の他の列は既定値になる。
 * 欠損は NULL、空文字列は空文字列として送る。
 * 変換の失敗 (非有限値・NUL を含む文字列) は COPY を始める前に送出し、表と接続の状態を変えない。
 * 範囲は検証と送信で 2 回走査する。forward_range でない範囲は先に `std::vector` へ写す。
 * 送る内容は全量を 1 本にまとめず、1 MiB ごとに組み立てて送る。
 *
 * @param table `表` か `スキーマ.表`。`.` で分けた各部を 1 つの識別子として引用する (大文字小文字を区別する)。
 *        `.` を含む名前・空の部分・3 部以上は扱えない。SQL の断片は受け付けない。
 * @throws raden::util::Exception 表名が NUL を含むか形が誤る場合・識別子を引用できない場合 (COPY の前)、
 *         浮動小数のメンバが非有限値の場合、文字列のメンバが NUL を含む場合 (COPY の前)、投入に失敗した場合。
 */
template <std::ranges::input_range R>
    requires data::Record<std::ranges::range_value_t<R>>
void WriteDb(Connection& connection, const std::string& table, R&& records) {
    using T = std::ranges::range_value_t<R>;
    if constexpr (!std::ranges::forward_range<R>) {
        std::vector<T> copied;
        for (auto&& record : records) {
            copied.emplace_back(std::forward<decltype(record)>(record));
        }
        WriteDb(connection, table, copied);
        return;
    }
    constexpr auto kNames = data::detail::FieldNames<T>();

    std::string columns;
    for (std::size_t field = 0; field < kNames.size(); ++field) {
        if (field > 0) {
            columns += ", ";
        }
        columns += detail::QuoteIdentifier(connection, kNames[field]);
    }
    const std::string sql =
        "COPY " + detail::QuoteTableName(connection, table) + " (" + columns + ") FROM STDIN WITH (FORMAT csv)";

    std::string buffer;
    for (const T& record : records) {
        buffer.clear();
        detail::AppendCopyLine(record, buffer);
    }

    PGconn* const handle = connection.Handle();
    const detail::ResultPtr started(PQexecParams(handle, sql.c_str(), 0, nullptr, nullptr, nullptr, nullptr, 0),
                                    &PQclear);
    if (!started || PQresultStatus(started.get()) != PGRES_COPY_IN) {
        throw raden::util::Exception("COPY を開始できません。" + connection.LastError() + " sql:" + sql);
    }
    bool sent = true;
    {
        detail::CopyInAbortGuard abort_on_throw(handle);
        buffer.clear();
        for (const T& record : records) {
            detail::AppendCopyLine(record, buffer);
            if (buffer.size() >= detail::kCopyChunkSize) {
                sent = detail::SendCopyData(handle, buffer);
                buffer.clear();
                if (!sent) {
                    break;
                }
            }
        }
        sent = sent && detail::SendCopyData(handle, buffer);
        abort_on_throw.Release();
    }
    if (PQputCopyEnd(handle, sent ? nullptr : "送信に失敗しました") != 1) {
        throw raden::util::Exception("COPY を終えられません。" + connection.LastError() + " table:" + table);
    }
    std::string error;
    while (PGresult* raw = PQgetResult(handle)) {
        const detail::ResultPtr finished(raw, &PQclear);
        if (PQresultStatus(raw) != PGRES_COMMAND_OK && error.empty()) {
            error = PQresultErrorMessage(raw);
        }
    }
    if (!sent || !error.empty()) {
        throw raden::util::Exception("COPY に失敗しました。" + (error.empty() ? connection.LastError() : error) +
                                         " table:" + table);
    }
}

}  // namespace raden::io

#endif  // RADEN_IO_POSTGRES_H
