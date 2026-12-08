#ifndef RADEN_UTIL_FILESYSTEM_H
#define RADEN_UTIL_FILESYSTEM_H

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>

#include "raden/util/exception.h"

namespace raden::util {

namespace detail {

inline std::string NativePathToUtf8(const std::string& native) { return native; }

inline std::string NativePathToUtf8(std::wstring_view native) {
    constexpr char32_t kReplacement = 0xFFFD;
    std::string utf8;
    utf8.reserve(native.size());
    for (std::size_t i = 0; i < native.size(); ++i) {
        const auto unit = static_cast<char32_t>(static_cast<char16_t>(native[i]));
        char32_t code = unit;
        if (unit >= 0xD800 && unit <= 0xDFFF) {
            const bool high = unit <= 0xDBFF;
            const char32_t next = i + 1 < native.size() ? static_cast<char16_t>(native[i + 1]) : char32_t{0};
            if (high && next >= 0xDC00 && next <= 0xDFFF) {
                code = 0x10000 + ((unit - 0xD800) << 10) + (next - 0xDC00);
                ++i;
            } else {
                code = kReplacement;
            }
        }
        if (code < 0x80) {
            utf8 += static_cast<char>(code);
        } else if (code < 0x800) {
            utf8 += static_cast<char>(0xC0 | (code >> 6));
            utf8 += static_cast<char>(0x80 | (code & 0x3F));
        } else if (code < 0x10000) {
            utf8 += static_cast<char>(0xE0 | (code >> 12));
            utf8 += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
            utf8 += static_cast<char>(0x80 | (code & 0x3F));
        } else {
            utf8 += static_cast<char>(0xF0 | (code >> 18));
            utf8 += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
            utf8 += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
            utf8 += static_cast<char>(0x80 | (code & 0x3F));
        }
    }
    return utf8;
}

}  // namespace detail

/**
 * @brief パスを UTF-8 の文字列に写す。`path.string()` と違い、Windows の ANSI コードページに依らない。
 * @return Windows では、対になっていないサロゲートを U+FFFD に置き換える。Windows 以外ではパスのバイト列をそのまま
 *         返す。
 */
inline std::string PathToUtf8(const std::filesystem::path& path) { return detail::NativePathToUtf8(path.native()); }

/**
 * @brief パスの親ディレクトリを、途中のディレクトリも含めて作成する。
 * @throws raden::util::Exception ディレクトリの作成に失敗した場合。
 * @note 親ディレクトリを持たない相対パス (カレント直下) と、親ディレクトリが既にある場合は何もしない。
 */
inline void CreateParentDirectory(const std::filesystem::path& file_path) {
    const std::filesystem::path parent = file_path.parent_path();
    if (parent.empty()) {
        return;
    }
    std::error_code ec;
    std::filesystem::create_directories(parent, ec);
    if (ec) [[unlikely]] {
        throw Exception("出力先フォルダの作成に失敗しました: " + ec.message() + " path=" + PathToUtf8(parent));
    }
}

/**
 * @brief 内容をファイルへ書き出す。親フォルダが無ければ作る。
 * @param file_path 空パスの場合は何もしない。
 * @post 空でないパスが与えられた場合、その位置のファイルの内容は content の全内容になる
 *       (既存のファイルは上書きし、追記しない)。テキストのモードで書き、Windows では `\n` が `\r\n` になる。
 *       書き込みの途中で失敗した場合は、部分的な内容が残り得る。
 * @throws raden::util::Exception 親フォルダの作成に失敗した場合、出力ファイルを開けない場合、
 *         またはストリームへの書き込み・フラッシュに失敗した場合。
 * @note スレッド安全性: 同一ファイルへ並行に書き込む場合は外部同期が必要。
 */
inline void WriteDataFile(const std::filesystem::path& file_path, const std::string& content) {
    if (file_path.empty()) {
        return;
    }
    CreateParentDirectory(file_path);

    std::ofstream ofs(file_path);
    if (!ofs) {
        throw Exception("出力ファイルを開けません: " + PathToUtf8(file_path));
    }
    ofs << content;
    ofs.flush();
    if (!ofs.good()) {
        throw Exception("出力ファイルへの書き込みに失敗しました: " + PathToUtf8(file_path));
    }
}

}  // namespace raden::util

#endif  // RADEN_UTIL_FILESYSTEM_H
