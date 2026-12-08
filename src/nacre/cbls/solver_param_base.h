#ifndef NACRE_CBLS_SOLVER_PARAM_BASE_H
#define NACRE_CBLS_SOLVER_PARAM_BASE_H

#include <chrono>
#include <cstddef>
#include <string>

#include "nacre/util/exception.h"

namespace nacre::cbls {

/**
 * @brief 各ソルバーのパラメータの基底。
 * @note 派生クラスは固有パラメータの検証を ValidateImpl() の override に書く。Validate() がそれを呼ぶ。
 */
class SolverParamBase {
   public:
    SolverParamBase() = default;
    SolverParamBase(const SolverParamBase&) = default;
    SolverParamBase(SolverParamBase&&) = default;
    SolverParamBase& operator=(const SolverParamBase&) = default;
    SolverParamBase& operator=(SolverParamBase&&) = default;
    virtual ~SolverParamBase() = default;

    /**
     * @brief 打ち切り条件と、派生の固有パラメータを検証する。
     * @throws nacre::util::Exception max_gen / check_interval が 0、
     *   time_limit が 0 秒以下、または派生の ValidateImpl() が固有パラメータの不正を検出した場合。
     */
    void Validate() const {
        if (max_gen == 0) {
            throw nacre::util::Exception("max_gen は 1 以上である必要があります。");
        }
        if (check_interval == 0) {
            throw nacre::util::Exception("check_interval は 1 以上である必要があります。");
        }
        if (!(std::chrono::seconds(0) < time_limit)) {
            throw nacre::util::Exception(
                "time_limit は正の値である必要があります。(value=" + std::to_string(time_limit.count()) + "s)");
        }
        ValidateImpl();
    }

    /**
     * @brief elapsed が time_limit 以上かを返す。time_limit がどれだけ大きくても溢れない。
     * @param elapsed 探索の開始から測る。非負。
     * @complexity O(1)。
     */
    bool TimeLimitReached(const std::chrono::steady_clock::duration elapsed) const noexcept {
        return std::chrono::duration_cast<std::chrono::seconds>(elapsed) >= time_limit;
    }

    /** @brief 最大世代数 [世代] */
    std::size_t max_gen = 1000000;
    /** @brief 終了判定・区間統計を行う間隔 [世代] */
    std::size_t check_interval = 10000;
    /** @brief 制限時間 [秒]。上限は無く、`std::chrono::seconds::max()` は事実上の無制限になる。 */
    std::chrono::seconds time_limit = std::chrono::seconds(3600);

   protected:
    virtual void ValidateImpl() const {}
};

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_SOLVER_PARAM_BASE_H
