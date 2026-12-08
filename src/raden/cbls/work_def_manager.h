#ifndef RADEN_CBLS_WORK_DEF_MANAGER_H
#define RADEN_CBLS_WORK_DEF_MANAGER_H

#include <memory>
#include <type_traits>

#include "raden/cbls/definition.h"
#include "raden/cbls/detail/history_var_impl.h"
#include "raden/cbls/work.h"
#include "raden/cbls/work_handle.h"
#include "raden/util/exception.h"
#include "raden/util/id_vector.h"

namespace raden::cbls {

/**
 * @brief Work 変数の値型。
 *
 * 算術型は bool・整数型 (文字型を除く)・浮動小数型に限る。変異のたびに操作履歴を積む容器 (Set・Sequence・Permutation・
 * PartitionSet・PartitionSequence) は、Commit を持たない Work では履歴が伸び続けるので置けない。要素の並びの作業域は
 * `std::vector` で、手ごとに巻き戻す状態は変数 (`Var<C>`) で持つ。
 */
template <class T>
concept WorkValue = CblsVarType<T> && std::is_copy_constructible_v<T> && !detail::RecordsOperationHistory<T>;

/**
 * @brief Work 変数の定義を管理する。
 * @invariant 各 Work 変数の WorkId のインデックスは `GetInitialWorks()` 内の位置に一致し、各要素は非 null。
 * @note ModelDefinition が所有する。
 */
class WorkDefManager {
   public:
    /** @brief model_id を、発行するハンドルの所属モデルとする。 */
    explicit WorkDefManager(const ModelId& model_id) : model_id_(model_id) {}

    WorkDefManager(const WorkDefManager&) = delete;
    WorkDefManager& operator=(const WorkDefManager&) = delete;
    WorkDefManager(WorkDefManager&&) = delete;
    WorkDefManager& operator=(WorkDefManager&&) = delete;

    /**
     * @brief Work 変数を定義し、ハンドルを返す。
     * @complexity O(1) 償却。
     */
    template <WorkValue T>
    WorkHandle<T> AddWork(const T& initial_value = T{}) {
        const WorkId work_id = WorkId::FromIndex(initial_works_.size());
        initial_works_.push_back(std::make_unique<WorkImpl<T>>(initial_value));
        return WorkHandle<T>(work_id, model_id_);
    }

    const raden::util::IdVector<WorkId, std::unique_ptr<WorkImplBase>>& GetInitialWorks() const noexcept {
        return initial_works_;
    }

   private:
    ModelId model_id_;
    raden::util::IdVector<WorkId, std::unique_ptr<WorkImplBase>> initial_works_;
};

}  // namespace raden::cbls

#endif  // RADEN_CBLS_WORK_DEF_MANAGER_H
