#ifndef NACRE_CBLS_WORK_RUNTIME_MANAGER_H
#define NACRE_CBLS_WORK_RUNTIME_MANAGER_H

#include <concepts>
#include <memory>
#include <memory_resource>
#include <type_traits>

#include "nacre/cbls/definition.h"
#include "nacre/cbls/detail/compile_phase.h"
#include "nacre/cbls/model_definition.h"
#include "nacre/cbls/work.h"
#include "nacre/cbls/work_ref.h"
#include "nacre/util/exception.h"
#include "nacre/util/id_vector.h"

namespace nacre::cbls {

/**
 * @brief Work 変数のランタイム値管理。
 * @invariant `GetWorkSize()` は構築時の初期 Work 数で固定される。
 * @note トランザクション管理なし (Save / Rollback / Commit なし)。
 */
class WorkRuntimeManager {
   public:
    /**
     * @brief モデル定義の初期 Work 変数の写しを持って構築する。
     * @throws nacre::util::Exception model_definition が未コンパイルの場合。
     */
    explicit WorkRuntimeManager(const ModelDefinition& model_definition)
        : work_arena_(std::pmr::new_delete_resource()) {
        detail::ThrowIfUncompiled(model_definition.IsCompiled(), __func__);
        const auto& initial_works = model_definition.GetWorkDefManager().GetInitialWorks();

        works_.reserve(initial_works.size());
        for (const auto& w : initial_works) {
            works_.push_back(ArenaWork(w->CloneToArena(work_arena_)));
        }
    }

    WorkRuntimeManager(const WorkRuntimeManager&) = delete;
    WorkRuntimeManager& operator=(const WorkRuntimeManager&) = delete;
    WorkRuntimeManager(WorkRuntimeManager&&) = delete;
    WorkRuntimeManager& operator=(WorkRuntimeManager&&) = delete;

    /**
     * @brief Work 変数の値を設定する。T の中身の型の値は有値の optional として書く。
     * @pre work_ref は本マネージャで定義済みの WorkId を指し、その実体の値型が T である。
     * @throws nacre::util::Exception WorkId が範囲外、または実体の型が T と一致しない場合 (いずれも Debug 限定)。
     * @complexity O(1)
     */
    template <class T, class U>
        requires CblsSettableFrom<U, T>
    void SetValue(const WorkRef<T> work_ref,
                  const U& new_value) noexcept(!nacre::kIsDebug && std::is_nothrow_assignable_v<T&, const U&>) {
        const WorkId work_id = work_ref.GetWorkId();
        WorkImpl<T>* impl = detail::WorkImplUtility::CastWork<T>(works_[work_id].get());
        if constexpr (std::same_as<std::remove_cvref_t<U>, T>) {
            impl->GetValueRef() = new_value;
        } else {
            impl->GetValueRef() = detail::MakeSettable<T>(new_value);
        }
    }

    /**
     * @brief Work 変数の現在値を返す。
     * @pre work_ref は本マネージャで定義済みの WorkId を指し、その実体の値型が T である。
     * @throws nacre::util::Exception WorkId が範囲外、または実体の型が T と一致しない場合 (Debug 限定)。
     * @complexity O(1)
     */
    template <class T>
    const T& GetValue(const WorkRef<T> work_ref) const noexcept(!nacre::kIsDebug) {
        const WorkId work_id = work_ref.GetWorkId();
        const WorkImpl<T>* impl = detail::WorkImplUtility::CastWork<T>(works_[work_id].get());
        return impl->GetValue();
    }

    /**
     * @brief Work 変数への可変参照を返す。
     * @pre work_ref は本マネージャで定義済みの WorkId を指し、その実体の値型が T である。
     * @throws nacre::util::Exception WorkId が範囲外、または実体の型が T と一致しない場合 (Debug 限定)。
     * @complexity O(1)
     */
    template <class T>
    T& MutateValue(const WorkRef<T> work_ref) noexcept(!nacre::kIsDebug) {
        const WorkId work_id = work_ref.GetWorkId();
        WorkImpl<T>* impl = detail::WorkImplUtility::CastWork<T>(works_[work_id].get());
        return impl->GetValueRef();
    }

    std::size_t GetWorkSize() const noexcept { return works_.size(); }

   private:
    struct DestroyInArena {
        void operator()(WorkImplBase* work) const noexcept { std::destroy_at(work); }
    };
    using ArenaWork = std::unique_ptr<WorkImplBase, DestroyInArena>;

    std::pmr::monotonic_buffer_resource work_arena_;
    nacre::util::IdVector<WorkId, ArenaWork> works_;
};

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_WORK_RUNTIME_MANAGER_H
