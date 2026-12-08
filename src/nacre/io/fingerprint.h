#ifndef NACRE_IO_FINGERPRINT_H
#define NACRE_IO_FINGERPRINT_H

#include <cstddef>
#include <ranges>
#include <string>
#include <utility>

#include "nacre/data/record.h"
#include "nacre/io/csv.h"
#include "nacre/util/sha256.h"

namespace nacre::io {

/** @brief 行の並びの指紋。 */
struct DataFingerprint {
    std::size_t row_count = 0;
    /** @brief 64 桁の小文字の 16 進。 */
    std::string sha256;

    friend bool operator==(const DataFingerprint&, const DataFingerprint&) = default;
};

/**
 * @brief 読んだ行の並びの指紋を作る。
 *
 * `sha256` は、既定の設定の `WriteCsv` が同じ行を書いたファイルの内容 (メンバ名のヘッダ・宣言の順の列・
 * CRLF・欠損は引用符なしの空欄・空文字列は `""`・浮動小数は最短の往復表現) の SHA-256 である。
 * 行は渡された順のまま、文字列の値は正規化しない (行の順や値の前後の空白・改行が違えば違う指紋になる)。
 * 同じ値なら CSV と DB のどちらから読んでも、版・プラットフォームをまたいでも同じ指紋になる。正規の形
 * (行末・引用の規則・浮動小数の表記を含む) は版をまたいで保ち、変えるのは破壊的変更とする。
 *
 * @throws nacre::util::Exception 浮動小数のメンバが非有限値の場合。
 */
template <std::ranges::input_range R>
    requires data::Record<std::ranges::range_value_t<R>>
DataFingerprint Fingerprint(R&& records) {
    const detail::CsvContent content = detail::FormatCsv(std::forward<R>(records), CsvOptions{}.delimiter);
    return {.row_count = content.row_count, .sha256 = util::Sha256Hex(content.text)};
}

}  // namespace nacre::io

#endif  // NACRE_IO_FINGERPRINT_H
