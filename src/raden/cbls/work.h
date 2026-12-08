#ifndef RADEN_CBLS_WORK_H
#define RADEN_CBLS_WORK_H

#include <memory_resource>

#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/strong_id.h"
#include "raden/util/type_id.h"

namespace raden::cbls {

struct WorkTag {};

using WorkId = raden::util::StrongId<WorkTag>;

/**
 * @brief Work 変数の型消去基底クラス。
 * @invariant 型 ID は構築時に確定し、生存期間を通じて不変。
 * @note トランザクション管理なし (Save / Rollback / Commit なし)。
 */
class WorkImplBase {
   public:
    WorkImplBase(const WorkImplBase&) = default;
    WorkImplBase(WorkImplBase&&) = default;
    WorkImplBase& operator=(const WorkImplBase&) = default;
    WorkImplBase& operator=(WorkImplBase&&) = default;
    virtual ~WorkImplBase() = default;

    raden::util::TypeId GetTypeId() const noexcept { return type_id_; }

    /**
     * @brief アリーナ上に自身のコピーを生成する。
     * @post 返り値が指すオブジェクトは arena 上に確保されており、解放責務は arena が持つ。
     */
    virtual WorkImplBase* CloneToArena(std::pmr::memory_resource& arena) const = 0;

   protected:
    explicit WorkImplBase(const raden::util::TypeId type_id) noexcept : type_id_(type_id) {}

   private:
    raden::util::TypeId type_id_;
};

/** @brief 型付き Work 変数の実装クラス。 */
template <class T>
class WorkImpl : public WorkImplBase {
   public:
    WorkImpl() : WorkImplBase(raden::util::TypeIdOf<T>()) {}
    explicit WorkImpl(const T& value) : WorkImplBase(raden::util::TypeIdOf<T>()), value_(value) {}

    WorkImpl(const WorkImpl&) = delete;
    WorkImpl& operator=(const WorkImpl&) = delete;
    WorkImpl(WorkImpl&&) = delete;
    WorkImpl& operator=(WorkImpl&&) = delete;

    const T& GetValue() const noexcept { return value_; }

    T& GetValueRef() noexcept { return value_; }

    WorkImplBase* CloneToArena(std::pmr::memory_resource& arena) const override {
        void* mem = arena.allocate(sizeof(WorkImpl<T>), alignof(WorkImpl<T>));
        return ::new (mem) WorkImpl<T>(value_);
    }

   private:
    T value_{};
};

namespace detail {
class WorkImplUtility {
   public:
    template <class T>
    static WorkImpl<T>* CastWork(WorkImplBase* base) noexcept(!raden::kIsDebug) {
        return const_cast<WorkImpl<T>*>(CastWork<T>(static_cast<const WorkImplBase*>(base)));
    }

    template <class T>
    static const WorkImpl<T>* CastWork(const WorkImplBase* base) noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            if (!base) [[unlikely]] {
                throw raden::util::Exception("Work変数のキャストに失敗しました。nullです。");
            }
            if (base->GetTypeId() != raden::util::TypeIdOf<T>()) [[unlikely]] {
                throw raden::util::Exception("Work変数のキャストに失敗しました。型が一致しません。");
            }
        }
        return static_cast<const WorkImpl<T>*>(base);
    }
};
}  // namespace detail

}  // namespace raden::cbls

#endif  // RADEN_CBLS_WORK_H
