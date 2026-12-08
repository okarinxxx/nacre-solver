#ifndef NACRE_CBLS_OBJECTIVE_H
#define NACRE_CBLS_OBJECTIVE_H

#include <cmath>
#include <compare>
#include <iomanip>
#include <limits>
#include <sstream>
#include <string>

#include "nacre/definition.h"
#include "nacre/util/exception.h"

namespace nacre::cbls {

/**
 * @brief 目的関数値を保持・比較する値クラス。最小化問題を前提とし、小さいほど良い。
 * @invariant Debug ビルドでは保持する値は有限値である。Release ビルドでは検査しない。
 */
class Objective {
   public:
    Objective() = default;

    /**
     * @brief 値を指定して構築する。
     * @pre value は有限値 (NaN / ±Inf でない) であること。Release では未検査。
     * @throws nacre::util::Exception (Debug 限定) value が非有限値 (NaN / ±Inf) の場合に送出する
     */
    explicit Objective(double value) noexcept(!nacre::kIsDebug) : value_(value) {
        if constexpr (nacre::kIsDebug) {
            if (!std::isfinite(value)) [[unlikely]] {
                throw nacre::util::Exception("Objective に非有限値 (NaN / ±Inf) が渡されました。value=" +
                                                 std::to_string(value));
            }
        }
    }

    auto operator<=>(const Objective&) const = default;
    /** @brief 両者の値が厳密に (誤差を許さずに) 等しければ true を返す。 */
    bool operator==(const Objective&) const = default;

    double GetValue() const { return value_; }

    /**
     * @brief 有効桁数 std::numeric_limits<double>::digits10 (15 桁) の既定 (general) 書式の文字列表現を返す。
     * @note 末尾の不要な桁は出さない (例: `1.5` → `"1.5"`)。
     */
    std::string ToString() const {
        std::ostringstream oss;
        oss << std::setprecision(std::numeric_limits<double>::digits10) << value_;
        return oss.str();
    }

    friend std::ostream& operator<<(std::ostream& os, const Objective& obj) {
        os << obj.ToString();
        return os;
    }

   private:
    double value_ = 0.0;
};

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_OBJECTIVE_H
