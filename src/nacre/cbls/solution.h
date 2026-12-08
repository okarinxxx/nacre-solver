#ifndef NACRE_CBLS_SOLUTION_H
#define NACRE_CBLS_SOLUTION_H

#include <memory>
#include <vector>

#include "nacre/cbls/definition.h"
#include "nacre/cbls/objective.h"
#include "nacre/cbls/var_impl.h"
#include "nacre/util/exception.h"

namespace nacre {
namespace testing {
class TestAccessor;
}
namespace cbls {

class VarRuntimeManager;

/**
 * @brief 求解結果の解。可変決定変数 (Move / Repair / Choice の出力変数) の値と目的関数値を持つ。
 * @note 派生変数 (Invariant の出力) と、どの解でも初期値のままの決定変数の値は持たない。
 *       派生変数は ImportSolution の伝播で復元される。
 */
class Solution {
   public:
    Solution(Solution&&) noexcept = default;
    Solution& operator=(Solution&&) noexcept = default;
    Solution(const Solution&) = delete;
    Solution& operator=(const Solution&) = delete;

    ModelId GetModelId() const noexcept { return model_id_; }

    const std::vector<VarId>& GetMutableDecisionVarIds() const noexcept { return mutable_decision_var_ids_; }

    const Objective& GetObjective() const noexcept { return objective_; }

   private:
    explicit Solution(const ModelId model_id, const std::vector<VarId>& mutable_decision_var_ids,
                      std::vector<std::unique_ptr<VarImplBase>>&& vars, const Objective& objective)
        : model_id_(model_id),
          mutable_decision_var_ids_(mutable_decision_var_ids),
          vars_(std::move(vars)),
          objective_(objective) {
        if (mutable_decision_var_ids_.size() != vars_.size()) [[unlikely]] {
            throw nacre::util::Exception("mutable_decision_var_ids と vars のサイズが一致しません。");
        }
    }

    friend class VarRuntimeManager;
    friend class ::nacre::testing::TestAccessor;

    ModelId model_id_;
    std::vector<VarId> mutable_decision_var_ids_;
    std::vector<std::unique_ptr<VarImplBase>> vars_;
    Objective objective_;
};

}  // namespace cbls
}  // namespace nacre

#endif  // NACRE_CBLS_SOLUTION_H
