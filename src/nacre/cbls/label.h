#ifndef NACRE_CBLS_LABEL_H
#define NACRE_CBLS_LABEL_H

#include <string>
#include <string_view>

namespace nacre::cbls {

class Label;

namespace detail {
Label LibraryLabel(std::string_view text) noexcept;
}  // namespace detail

/**
 * @brief ノード・内部変数のラベル。計算の種類を表し、内部変数の同一性 (冪等性キー) の一部になる。
 * @note 文字列は参照で持つ。引数として渡し、呼び出しの間だけ使う。
 * @note ヘルパー (集約・対の評価など) が返す内部変数の冪等性キーは、ラベル・オペランドの並び・入力変数・定数
 *   (スカラーは値、表は内容で intern した識別子)・形・パラメータ (`Kth` の k など) で決まる。同じキーのヘルパーを
 *   複数回呼んでもノード登録をスキップし、既存の変数 (配列を返すヘルパーは既存の変数群) を返す。別のヘルパーと
 *   同じノードを共有するなど、キーの決まり方がこれと異なるヘルパーは、その docstring に書く。
 */
class Label {
   public:
    Label(const char* text) noexcept : text_(text) {}
    Label(std::string_view text) noexcept : text_(text) {}
    Label(const std::string& text) noexcept : text_(text) {}

    std::string_view Text() const noexcept { return text_; }

    bool IsLibrary() const noexcept { return library_; }

   private:
    Label(const std::string_view text, const bool library) noexcept : text_(text), library_(library) {}

    friend Label detail::LibraryLabel(std::string_view text) noexcept;

    std::string_view text_;
    bool library_ = false;
};

namespace detail {
inline Label LibraryLabel(const std::string_view text) noexcept { return Label(text, true); }
}  // namespace detail

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_LABEL_H
