#ifndef RADEN_CBLS_VAR_ACCESSOR_H
#define RADEN_CBLS_VAR_ACCESSOR_H

#include <concepts>
#include <type_traits>

#include "raden/cbls/definition.h"
#include "raden/cbls/detail/partition_array.h"
#include "raden/cbls/var_impl.h"
#include "raden/cbls/var_ref.h"
#include "raden/cbls/var_runtime_manager.h"
#include "raden/cbls/work.h"
#include "raden/cbls/work_ref.h"
#include "raden/cbls/work_runtime_manager.h"
#include "raden/util/traits.h"

namespace raden::cbls {

/**
 * @brief 型 T の VarAccessor 権限定義。既定は kMutable を除く全操作の許可で、型ごとに特殊化してフラグを落とすと、
 *        その型への操作をコンパイル時に禁止できる。
 */
template <class T>
struct VarAccessorCapability {
    /** @brief SetValue 可能か。 */
    static constexpr bool kSettable = true;
    /** @brief GetPrevValue 可能か。 */
    static constexpr bool kHasPrev = true;
    /** @brief IsChanged 可能か。 */
    static constexpr bool kHasChanged = true;
    /**
     * @brief MutateValue 可能か。既定では算術型・キーの値のスカラー (`StrongIdType` の K) と、それらの optional は
     *        不可で、変数 (VarWriteRef) にも Work 変数 (WorkRef) にも SetValue で書く。
     */
    static constexpr bool kMutable = !std::is_arithmetic_v<raden::util::UnwrapOptionalT<T>> &&
                                     !raden::util::StrongIdType<raden::util::UnwrapOptionalT<T>>;
};

template <class T>
concept VarAccessorSettable = VarAccessorCapability<std::remove_cvref_t<T>>::kSettable;
template <class T>
concept VarAccessorHasPrevValue = VarAccessorCapability<std::remove_cvref_t<T>>::kHasPrev;
template <class T>
concept VarAccessorHasIsChanged = VarAccessorCapability<std::remove_cvref_t<T>>::kHasChanged;
template <class T>
concept VarAccessorMutable = VarAccessorCapability<std::remove_cvref_t<T>>::kMutable;
/**
 * @brief T が RebuildValue (値全体の置き換え) 可能であることを要求する concept。操作履歴を持つ変数型が満たし、
 *        操作履歴を持たない型 (算術型・std::vector など) と分割の値型 (PartitionSet / PartitionSequence) は満たさない。
 */
template <class T>
concept VarAccessorRebuildable =
    !PartitionArrayMember<std::remove_cvref_t<T>> &&
    requires(VarImpl<std::remove_cvref_t<T>>& impl, const std::remove_cvref_t<T>& v) { impl.RebuildValue(v); };

/**
 * @brief VarAccessorCapability に基づいて変数への読み書きを制御するファサード。
 */
class VarAccessor {
   public:
    /**
     * @brief 変数値を設定する。
     * @pre トランザクション中であること (VarRuntimeManager の伝播開始済)。
     * @pre 値型の `operator==` が状態の同一性 (等しいなら置換できる) を表すこと。
     * @post 現在値と `operator==` で等しい値の書き込みは何もしない (変化として数えず、下流を起こさない)。
     * @throws raden::util::Exception トランザクション外で呼ばれた場合 (Debug 限定)。
     * @throws raden::util::Exception 書く値が浮動小数の非有限値を含む場合、またはキーの値か要素がキー空間の
     *         範囲外の場合 (いずれも Debug 限定。変数の種別を問わない。キー空間が未宣言のキーの型は範囲を検査しない)。
     */
    template <class T, class U>
        requires VarAccessorSettable<T> && std::equality_comparable<T> && CblsSettableFrom<U, T>
    void SetValue(const VarWriteRef<T> var_ref,
                  const U& new_value) noexcept(noexcept(var_runtime_manager_.SetValue(var_ref, new_value))) {
        var_runtime_manager_.SetValue(var_ref, new_value);
    }
    template <class T, class U>
        requires(!VarAccessorSettable<T>) && CblsSettableFrom<U, T>
    void SetValue(const VarWriteRef<T>, const U&) = delete;

    template <class T, class U>
        requires VarAccessorSettable<T> && CblsSettableFrom<U, T>
    void SetValue(const WorkRef<T> work_ref,
                  const U& new_value) noexcept(noexcept(work_runtime_manager_.SetValue(work_ref, new_value))) {
        work_runtime_manager_.SetValue(work_ref, new_value);
    }
    template <class T, class U>
        requires(!VarAccessorSettable<T>) && CblsSettableFrom<U, T>
    void SetValue(const WorkRef<T>, const U&) = delete;

    template <class T>
    const T& GetValue(const VarReadRef<T> var_ref) const noexcept(!raden::kIsDebug) {
        return var_runtime_manager_.GetValue(var_ref);
    }
    template <class T>
    const T& GetValue(const VarWriteRef<T> var_ref) const noexcept(!raden::kIsDebug) {
        return var_runtime_manager_.GetValue(var_ref);
    }
    template <class T>
    const T& GetValue(const WorkRef<T> work_ref) const noexcept(!raden::kIsDebug) {
        return work_runtime_manager_.GetValue(work_ref);
    }
    /**
     * @brief 参照体の値を返す。定数参照は参照先への const 参照を、式参照は葉の現在値から評価した値を返す。
     */
    template <ReadableRef R>
    decltype(auto) GetValue(const R& ref) const {
        return ref.Read(*this);
    }

    /**
     * @brief トランザクション開始時の値を返す。
     * @pre トランザクション中であること。
     * @throws raden::util::Exception トランザクション外で呼ばれた場合 (Debug 限定)。
     */
    template <class T>
        requires VarAccessorHasPrevValue<T>
    const T& GetPrevValue(const VarReadRef<T> var_ref) const noexcept(!raden::kIsDebug) {
        return var_runtime_manager_.GetPrevValue(var_ref);
    }
    /**
     * @brief トランザクション開始時の値を返す。
     * @pre トランザクション中であること。
     * @throws raden::util::Exception トランザクション外で呼ばれた場合 (Debug 限定)。
     */
    template <class T>
        requires VarAccessorHasPrevValue<T>
    const T& GetPrevValue(const VarWriteRef<T> var_ref) const noexcept(!raden::kIsDebug) {
        return var_runtime_manager_.GetPrevValue(var_ref);
    }
    template <class T>
        requires(!VarAccessorHasPrevValue<T>)
    const T& GetPrevValue(const VarReadRef<T>) const = delete;
    template <class T>
        requires(!VarAccessorHasPrevValue<T>)
    const T& GetPrevValue(const VarWriteRef<T>) const = delete;

    /**
     * @brief 変数値がトランザクション内で変化したかを判定する。
     * @pre トランザクション中であること。
     * @throws raden::util::Exception トランザクション外で呼ばれた場合 (Debug 限定)。
     */
    template <class T>
        requires VarAccessorHasIsChanged<T>
    bool IsChanged(const VarReadRef<T> var_ref) const noexcept(noexcept(var_runtime_manager_.IsChanged(var_ref))) {
        return var_runtime_manager_.IsChanged(var_ref);
    }
    template <class T>
        requires(!VarAccessorHasIsChanged<T>)
    bool IsChanged(const VarReadRef<T>) const = delete;

    /**
     * @brief 変数値への変更用参照を返す。
     * @pre トランザクション中であること。
     * @post 参照を取った時点で変数は変更済みとみなされ、Rollback の対象になる。
     * @throws raden::util::Exception トランザクション外で呼ばれた場合 (Debug 限定)。
     * @note 参照を通した書き込みは、SetValue と違い書く値を検査しない。
     */
    template <class T>
        requires VarAccessorMutable<T>
    T& MutateValue(const VarWriteRef<T> var_ref) {
        return var_runtime_manager_.MutateValue(var_ref);
    }
    template <class T>
        requires(!VarAccessorMutable<T>)
    T& MutateValue(const VarWriteRef<T>) = delete;

    /**
     * @brief 差分ではなく値全体を置き換える (全構築)。
     * @post 差分を積まず、下流も全構築される。
     * @pre トランザクション中であること。
     * @pre new_value のキーの値・要素がキー空間の範囲内であること (Debug では検査して送出する。Release では検査せず、
     *      範囲外の要素を含む値を書いた後の振る舞いは未定義)。
     * @throws raden::util::Exception トランザクション外で呼ばれた場合 (Debug 限定)。
     * @throws raden::util::Exception 伝播モードが PropagationMode::Full でない (差分構築の伝播中に呼ばれた) 場合。
     * @throws raden::util::Exception 新しい値が浮動小数の非有限値を含む場合、またはキーの値か要素がキー空間の
     *         範囲外の場合 (いずれも Debug 限定。変数の種別を問わない。キー空間が未宣言のキーの型は範囲を検査しない)。
     */
    template <class T>
        requires VarAccessorRebuildable<T>
    void RebuildValue(const VarWriteRef<T> var_ref, const std::type_identity_t<T>& new_value) {
        var_runtime_manager_.RebuildValue(var_ref, new_value);
    }
    template <class T>
        requires(!VarAccessorRebuildable<T>)
    void RebuildValue(const VarWriteRef<T>, const std::type_identity_t<T>&) = delete;
    template <class T, class U>
        requires(!CblsRebuildableFrom<U, T>)
    void RebuildValue(VarWriteRef<T>, const U&) = delete;

    template <class T>
        requires VarAccessorMutable<T>
    T& MutateValue(const WorkRef<T> work_ref) noexcept(!raden::kIsDebug) {
        return work_runtime_manager_.MutateValue(work_ref);
    }
    template <class T>
        requires(!VarAccessorMutable<T>)
    T& MutateValue(const WorkRef<T>) = delete;

   private:
    VarAccessor(VarRuntimeManager& var_runtime_manager, WorkRuntimeManager& work_runtime_manager)
        : var_runtime_manager_(var_runtime_manager), work_runtime_manager_(work_runtime_manager) {}

    friend class ModelState;

    VarRuntimeManager& var_runtime_manager_;
    WorkRuntimeManager& work_runtime_manager_;
};

}  // namespace raden::cbls

#endif  // RADEN_CBLS_VAR_ACCESSOR_H
