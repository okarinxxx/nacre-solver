#ifndef NACRE_CBLS_WORK_HANDLE_H
#define NACRE_CBLS_WORK_HANDLE_H

#include "nacre/cbls/definition.h"
#include "nacre/cbls/work.h"

namespace nacre::cbls {

/**
 * @brief 型付き Work 変数への不透明なハンドル。
 * @invariant 有効なハンドルは WorkDefManager だけが作る。デフォルト構築したハンドルは未定義 (WorkId::Undefined() /
 *            ModelId::Undefined())。
 * @note 別モデルで発行したハンドルと未定義のハンドルは、Model 公開 API の入口で送出する。
 */
template <class T>
class WorkHandle {
   public:
    WorkHandle() = default;

    const WorkId& GetWorkId() const noexcept { return work_id_; }

    const ModelId& GetModelId() const noexcept { return model_id_; }

   private:
    WorkHandle(const WorkId& work_id, const ModelId& model_id) : work_id_(work_id), model_id_(model_id) {}

    friend class WorkDefManager;

    WorkId work_id_ = WorkId::Undefined();
    ModelId model_id_ = ModelId::Undefined();
};

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_WORK_HANDLE_H
