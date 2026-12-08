#ifndef NACRE_CBLS_VAR_RUNTIME_MANAGER_H
#define NACRE_CBLS_VAR_RUNTIME_MANAGER_H

#include <algorithm>
#include <cstddef>
#include <memory>
#include <memory_resource>
#include <new>
#include <span>
#include <sstream>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/cbls/definition.h"
#include "nacre/cbls/detail/compile_phase.h"
#include "nacre/cbls/detail/value_check.h"
#include "nacre/cbls/model_definition.h"
#include "nacre/cbls/objective.h"
#include "nacre/cbls/solution.h"
#include "nacre/cbls/var_impl.h"
#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/id_vector.h"

namespace nacre::cbls {

namespace detail {

class VarStorageBlock {
   public:
    VarStorageBlock() noexcept = default;
    VarStorageBlock(const VarStorageBlock&) = delete;
    VarStorageBlock& operator=(const VarStorageBlock&) = delete;
    VarStorageBlock(VarStorageBlock&&) = delete;
    VarStorageBlock& operator=(VarStorageBlock&&) = delete;

    ~VarStorageBlock() {
        if (data_) std::pmr::new_delete_resource()->deallocate(data_, bytes_, align_);
    }

    void Allocate(const std::size_t bytes, const std::size_t align) {
        if (bytes == 0) return;
        data_ = static_cast<std::byte*>(std::pmr::new_delete_resource()->allocate(bytes, align));
        bytes_ = bytes;
        align_ = align;
    }

    std::byte* Data() const noexcept { return data_; }

   private:
    std::byte* data_ = nullptr;
    std::size_t bytes_ = 0;
    std::size_t align_ = 1;
};

class PlannedVarResource final : public std::pmr::memory_resource {
   public:
    void Expect(std::byte* address, const std::size_t bytes, const std::size_t align) noexcept {
        address_ = address;
        bytes_ = bytes;
        align_ = align;
        pending_ = true;
    }

    void CheckConsumed() const {
        if (pending_) [[unlikely]] {
            throw nacre::util::Exception("変数実装の複製が、計画した記憶域を確保しませんでした。");
        }
    }

   private:
    void* do_allocate(const std::size_t bytes, const std::size_t align) override {
        if (!pending_ || bytes != bytes_ || align != align_) [[unlikely]] {
            throw nacre::util::Exception("変数実装の複製が、計画した記憶域と違う確保を求めました。");
        }
        pending_ = false;
        return address_;
    }
    void do_deallocate(void*, std::size_t, std::size_t) override {}
    bool do_is_equal(const std::pmr::memory_resource& other) const noexcept override { return this == &other; }

    std::byte* address_ = nullptr;
    std::size_t bytes_ = 0;
    std::size_t align_ = 1;
    bool pending_ = false;
};

}  // namespace detail

/**
 * @brief トランザクションベースの変数ランタイム管理クラス。
 * @invariant トランザクション外では変更系操作 (SetValue / MutateValue / ReplayOperation 等) を行えない (Debug では
 *            送出する)。
 * @invariant `GetWrittenVarIds()` はトランザクション開始時と Commit / Rollback の後に空。
 * @note 呼ぶ順序は BeginFullPropagation か BeginIncrementalPropagation、SetValue / GetValue、Commit か Rollback。
 * @note スレッド安全性: 外部同期必要。
 */
class VarRuntimeManager {
   public:
    /**
     * @brief 初期変数を記憶域へ深いコピーして構築する。
     * @param model_definition 本マネージャより長く生きること (参照を保持する)。
     * @post 値がキーを要素に持つ容器 (順序の容器・集合) の変数の値は、定義の値 (決定変数の初期値・派生変数の既定の値)
     *       をモデルのキー空間の上で構築し直したもの (`VarImplBase::CloneValueToArena` に同じ)。
     * @throws nacre::util::Exception 未コンパイルの場合、または変数実装の複製が計画した記憶域と違う確保を求めた
     *         場合。
     * @throws std::bad_alloc 記憶域の確保、または変数の複製に失敗した場合。
     */
    explicit VarRuntimeManager(const ModelDefinition& model_definition) : model_definition_(model_definition) {
        detail::ThrowIfUncompiled(model_definition_.IsCompiled(), __func__);

        const VarDefManager& var_def_manager = model_definition_.GetVarDefManager();
        const nacre::util::IdVector<VarId, std::unique_ptr<VarImplBase>>& initial_vars =
            var_def_manager.GetInitialVars();
        const nacre::util::IdVector<VarId, const detail::VarStorageOps*>& storage_ops =
            var_def_manager.GetVarStorageOps();

        const std::size_t slot_bytes = initial_vars.size() * detail::kVarSlotStride;
        std::size_t bytes = slot_bytes;
        std::size_t align = alignof(std::max_align_t);
        for (const detail::VarStorageOps* ops : storage_ops) {
            if (!ops->slotted) bytes = AlignUp(bytes, ops->align) + ops->size;
            align = std::max(align, ops->align);
        }
        var_storage_.Allocate(bytes, align);

        const DeclaredKeySpaceSizes key_space_sizes(model_definition_);
        detail::PlannedVarResource resource;
        vars_.reserve(initial_vars.size());
        std::size_t tail_offset = slot_bytes;
        for (const VarId var_id : initial_vars.GetKeys()) {
            const detail::VarStorageOps& ops = *storage_ops[var_id];
            std::size_t offset = var_id.ToIndex() * detail::kVarSlotStride;
            if (!ops.slotted) {
                offset = tail_offset = AlignUp(tail_offset, ops.align);
                tail_offset += ops.size;
            }
            resource.Expect(var_storage_.Data() + offset, ops.size, ops.align);
            vars_.push_back(ArenaVar(initial_vars[var_id]->CloneValueToArena(resource, key_space_sizes)));
            resource.CheckConsumed();
        }

        const std::size_t var_size = vars_.size();
        written_var_ids_.resize(var_size);
        if constexpr (nacre::kIsDebug) {
            saved_ordinal_.resize(var_size, 0);
        }
    }

    VarRuntimeManager(const VarRuntimeManager&) = delete;
    VarRuntimeManager& operator=(const VarRuntimeManager&) = delete;
    VarRuntimeManager(VarRuntimeManager&&) = delete;
    VarRuntimeManager& operator=(VarRuntimeManager&&) = delete;

    /**
     * @brief 全構築モードでトランザクションを開始する。
     * @pre トランザクション外であること。
     * @throws nacre::util::Exception トランザクション中の場合 (Debug 限定)。
     */
    void BeginFullPropagation() { BeginPropagation(PropagationMode::Full); }

    /**
     * @brief 差分構築モードでトランザクションを開始する。
     * @pre トランザクション外であること。
     * @throws nacre::util::Exception トランザクション中の場合 (Debug 限定)。
     */
    void BeginIncrementalPropagation() { BeginPropagation(PropagationMode::Incremental); }

    PropagationMode GetPropagationMode() const noexcept { return propagation_mode_; }

    /**
     * @brief 変更を確定し、バックアップを破棄する。
     * @pre トランザクション中であること。
     * @throws nacre::util::Exception トランザクション外の場合 (Debug 限定)。
     * @complexity O(書かれた変数の数)。
     */
    void Commit() {
        CheckInTransaction(__func__);

        for (const VarId written_var_id : GetWrittenVarIds()) {
            vars_[written_var_id]->Commit();
        }

        ClearTrialVar();

        in_transaction_ = false;
    }

    /**
     * @brief 変更を破棄し、トランザクション開始時点の値に復元する。
     * @pre トランザクション中であること。
     * @throws nacre::util::Exception トランザクション外の場合 (Debug 限定)。
     * @complexity O(書かれた変数の数 + 履歴を持つ値が試行で記録した操作を逆に当てる費用)。
     */
    void Rollback() {
        CheckInTransaction(__func__);

        for (const VarId written_var_id : GetWrittenVarIds()) {
            vars_[written_var_id]->Rollback();
        }

        ClearTrialVar();

        in_transaction_ = false;
    }

    /**
     * @brief checkpoint 以後の変更のみ破棄し、checkpoint 時点の値へ復元する (部分巻き戻し)。
     * @param written_var_count checkpoint 開設時点の書かれた変数の数 (`GetWrittenVarIds().size()` の記録値)。
     * @pre トランザクション中であること。
     * @pre checkpoint 開設以後に初めて変更された変数のみが切り詰め対象に現れること。
     * @post `GetWrittenVarIds()` は先頭 written_var_count 個に切り詰まる。
     * @throws nacre::util::Exception トランザクション外、または written_var_count が現在の
     *         書かれた変数の数を超える場合 (Debug 限定)。
     * @complexity O(切り詰め対象の変数数 + それらの履歴を持つ値が記録した操作を逆に当てる費用)。
     */
    void RollbackTo(std::size_t written_var_count) {
        CheckInTransaction(__func__);
        if constexpr (nacre::kIsDebug) {
            if (!(written_var_count <= written_var_count_)) [[unlikely]] {
                throw nacre::util::Exception(
                    "checkpoint の書かれた変数の数が現在の書かれた変数の数を超えています。");
            }
        }

        for (std::size_t i = written_var_count; i < written_var_count_; ++i) {
            vars_[written_var_ids_[i]]->Rollback();
        }
        written_var_count_ = written_var_count;
    }

    /**
     * @brief 封印検査 (Debug 限定) の境界を設定する。
     * @param written_var_count 最内 checkpoint 開設時点の書かれた変数の数。
     * @post Debug では、これより前に Save された変数への再書き込みが書き込み時に送出する。Release では何もしない。
     */
    void SetCheckpointFloor([[maybe_unused]] std::size_t written_var_count) noexcept {
        if constexpr (nacre::kIsDebug) {
            checkpoint_floor_ = written_var_count;
            has_checkpoint_ = true;
        }
    }

    /** @brief 封印検査の境界を解除する (全 checkpoint 解決時)。Release では何もしない。 */
    void ClearCheckpointFloor() noexcept {
        if constexpr (nacre::kIsDebug) {
            has_checkpoint_ = false;
        }
    }

    /**
     * @brief 変数値を設定する。値の型は変えない。
     * @param new_value T の中身の型の値は有値の optional として書く。
     * @pre トランザクション中であること。
     * @throws nacre::util::Exception トランザクション外の場合 (Debug 限定)。
     * @throws nacre::util::Exception 書く値が浮動小数の非有限値を含む場合、またはキーの値か要素がキー空間の
     *         範囲外の場合 (いずれも Debug 限定。変数の種別を問わない。キー空間が未宣言のキーの型は
     *         範囲を検査しない)。
     * @post 書く値が現在値と等しければ何も変えない (`GetWrittenVarIds()` にも載らない)。この試行で初めて
     *       書き換える変数は Save され、`GetWrittenVarIds()` の末尾に載る。
     * @complexity 値の比較・保存・代入の費用 (算術型は O(1)。それ以外は値の大きさに比例しうる)。Debug では書く値の
     *             大きさに比例する検査が加わる。
     */
    template <class T, class U>
        requires CblsSettableFrom<U, T>
    void SetValue(const VarWriteRef<T> var_ref,
                  const U& new_value) noexcept(!nacre::kIsDebug && std::is_arithmetic_v<T>) {
        if constexpr (std::same_as<std::remove_cvref_t<U>, T>) {
            SetValueImpl(var_ref, new_value);
        } else {
            SetValueImpl(var_ref, detail::MakeSettable<T>(new_value));
        }
    }

    /**
     * @brief 変数値を返す。
     * @complexity O(1)。
     * @note トランザクション外でも呼び出し可能。
     */
    template <class T>
    const T& GetValue(const VarReadRef<T> var_ref) const noexcept(!nacre::kIsDebug) {
        const VarId var_id = var_ref.GetVarId();
        VarImpl<T>* impl = Locate<T>(var_id);
        return impl->GetValue();
    }

    /**
     * @brief 変数値を返す。
     * @complexity O(1)。
     * @note トランザクション外でも呼び出し可能。
     */
    template <class T>
    const T& GetValue(const VarWriteRef<T> var_ref) const noexcept(!nacre::kIsDebug) {
        const VarId var_id = var_ref.GetVarId();
        VarImpl<T>* impl = Locate<T>(var_id);
        return impl->GetValue();
    }

    /**
     * @brief 変数値を返す。
     * @complexity O(1)。
     * @note トランザクション外でも呼び出し可能。
     */
    template <class T>
    const T& GetValue(const Var<T> var) const noexcept(!nacre::kIsDebug) {
        const VarId var_id = var.GetVarId();
        VarImpl<T>* impl = Locate<T>(var_id);
        return impl->GetValue();
    }

    /**
     * @brief 変数値への変更用参照を返す。参照取得時点で変更済みとみなされる。
     * @pre トランザクション中であること。
     * @throws nacre::util::Exception トランザクション外の場合 (Debug 限定)。
     * @post 参照を通して値を変えなくても書き換えたとみなす。この試行で初めてなら Save され、`GetWrittenVarIds()` の
     *       末尾に載る。
     * @complexity O(1)。この試行で初めて書く変数では変数の実装の Save の費用が加わる (一般の値型では値のコピー)。
     */
    template <class T>
    T& MutateValue(const VarWriteRef<T> var_ref) {
        CheckInTransaction(__func__);

        const VarId var_id = var_ref.GetVarId();
        VarImpl<T>* impl = Locate<T>(var_id);

        SaveOnFirstWrite(var_id, impl);
        has_revertible_write_ = true;

        return impl->GetValueRef();
    }

    /**
     * @brief 差分ではなく値全体を置き換える (全構築)。
     * @pre トランザクション中であること。
     * @pre new_value のキーの値・要素がキー空間の範囲内であること (Debug では検査して送出する。Release では検査せず、
     *      範囲外の要素を含む値を書いた後の振る舞いは未定義)。
     * @post 操作履歴は空。下流は全構築として扱う。値が順序の容器なら、要素の上限は new_value の上限に依らずモデルの
     *       キー空間の大きさに揃う (キー空間が未宣言なら new_value のまま)。値が集合なら、要素の上限は変わらない。
     * @throws nacre::util::Exception トランザクション外の場合 (Debug 限定)。
     * @throws nacre::util::Exception 差分構築の伝播中に呼ばれた場合。
     * @throws nacre::util::Exception 新しい値が浮動小数の非有限値を含む場合、またはキーの値か要素がキー空間の
     *         範囲外の場合 (いずれも Debug 限定。変数の種別を問わない。キー空間が未宣言のキーの型は
     *         範囲を検査しない)。
     * @complexity O(1) 償却 + 値のコピー。Debug では値の大きさに比例する検査が加わる。
     */
    template <class T>
    void RebuildValue(const VarWriteRef<T> var_ref, const std::type_identity_t<T>& new_value) {
        CheckInTransaction(__func__);

        if (propagation_mode_ != PropagationMode::Full) [[unlikely]] {
            throw nacre::util::Exception(
                "差分構築の伝播中に値全体を置き換えることはできません。"
                "全体の置き換えは Rollback 用の巻き戻し情報を破棄するため、全構築の伝播でのみ許されます。");
        }
        CheckWrittenValue(new_value);

        const VarId var_id = var_ref.GetVarId();
        VarImpl<T>* impl = Locate<T>(var_id);

        SaveOnFirstWrite(var_id, impl);

        impl->RebuildValue(new_value);
        impl->AlignMaxElemCount(DeclaredKeySpaceSizes(model_definition_));
    }

    template <class T, class U>
        requires(!CblsRebuildableFrom<U, T>)
    void RebuildValue(VarWriteRef<T>, const U&) = delete;

    /**
     * @brief トランザクション開始時の値を返す。
     * @pre トランザクション中であること。
     * @throws nacre::util::Exception トランザクション外の場合 (Debug 限定)。
     */
    template <class T>
    const T& GetPrevValue(const VarReadRef<T> var_ref) const noexcept(!nacre::kIsDebug) {
        CheckInTransaction(__func__);
        const VarId var_id = var_ref.GetVarId();
        VarImpl<T>* impl = Locate<T>(var_id);
        return impl->GetPrevValue();
    }

    /**
     * @brief トランザクション開始時の値を返す。
     * @pre トランザクション中であること。
     * @throws nacre::util::Exception トランザクション外の場合 (Debug 限定)。
     */
    template <class T>
    const T& GetPrevValue(const VarWriteRef<T> var_ref) const noexcept(!nacre::kIsDebug) {
        CheckInTransaction(__func__);
        const VarId var_id = var_ref.GetVarId();
        VarImpl<T>* impl = Locate<T>(var_id);
        return impl->GetPrevValue();
    }

    /**
     * @brief 変数値がトランザクション内で変化したかを判定する。
     * @pre トランザクション中であること。
     * @throws nacre::util::Exception トランザクション外の場合 (Debug 限定)。
     */
    template <class T>
    bool IsChanged(const VarReadRef<T> var_ref) const
        noexcept(!nacre::kIsDebug && noexcept(std::declval<const T&>() != std::declval<const T&>())) {
        CheckInTransaction(__func__);
        const VarId var_id = var_ref.GetVarId();
        VarImpl<T>* impl = Locate<T>(var_id);
        return impl->IsChanged();
    }

    /**
     * @brief 目的変数の現在値から Objective を生成して返す。
     * @throws nacre::util::Exception 目的変数が未設定の場合。
     */
    Objective GetObjective() const {
        const VarId var_id = model_definition_.GetVarDefManager().GetObjectiveVarId();
        const VarImpl<double>* impl = Locate<double>(var_id);
        return Objective(impl->GetValue());
    }

    /**
     * @brief 今回のトランザクションで書かれた (Save した) 変数 ID の列を、書かれた順に返す。書かれても正味の変化が
     *        残っていない変数を含む。
     */
    std::span<const VarId> GetWrittenVarIds() const noexcept {
        return std::span<const VarId>(written_var_ids_.data(), written_var_count_);
    }

    /**
     * @brief 変数の試行の書き込みが正味の変化を残しているかを返す。
     * @pre var_id はこの試行で書かれた変数であること。
     * @throws nacre::util::Exception (Debug 限定) var_id が範囲外の場合、
     *         または値の戻りうる書き込みが無い試行で正味の変化の無い変数を見た場合。
     * @complexity O(1)。値の戻りうる書き込みが無い試行では、変数に触れずに真を返す。
     */
    bool HasTrialChange(const VarId var_id) const noexcept(!nacre::kIsDebug) {
        if (!has_revertible_write_) {
            if constexpr (nacre::kIsDebug) {
                if (!vars_[var_id]->HasTrialChange()) [[unlikely]] {
                    throw nacre::util::Exception(
                        "値の戻りうる書き込みが無い試行で、正味の変化の無い変数を見ました。変数：" +
                        model_definition_.GetVarDefManager().GetName(var_id));
                }
            }
            return true;
        }
        return vars_[var_id]->HasTrialChange();
    }

    /**
     * @brief 変数の試行の操作を、記録のバイト列の末尾へ追記する。
     * @param hashes_out 非 nullptr なら、記録した操作の順方向と逆遷移のハッシュ値を入れる。
     * @return 正味の変化があり追記したら true。
     * @throws nacre::util::Exception 近傍操作非対応の型の場合 (送出の条件は変数の実装による)。
     */
    bool AppendOperationRecord(VarId var_id, detail::RecordedOperationBytes& out,
                               detail::OperationHashes* hashes_out) const {
        return vars_[var_id]->AppendOperationRecord(out, hashes_out);
    }

    /**
     * @brief 記録した操作を指定変数に適用 (リプレイ) する。
     * @param record `AppendOperationRecord` が var_id と同じ ID の変数 (別の状態のものでもよい) で追記した
     *        1 件分のバイト列。
     * @pre トランザクション中であること。
     * @pre 今の値に対し、記録した操作が順に適用可能であること。
     * @throws nacre::util::Exception トランザクション外の場合 (Debug 限定)。記録した操作の適用が送出する場合。
     */
    void ReplayOperation(VarId var_id, std::span<const std::byte> record) {
        CheckInTransaction(__func__);

        SaveOnFirstWrite(var_id, vars_[var_id].get());

        vars_[var_id]->ReplayOperationRecord(record);
    }

    /**
     * @brief 全変数のクローンを作成する。
     * @complexity O(S) (S は全変数の値の大きさの総和。各変数をヒープへクローンし、値を丸ごと写す)。
     */
    nacre::util::IdVector<VarId, std::unique_ptr<VarImplBase>> CloneVars() const {
        nacre::util::IdVector<VarId, std::unique_ptr<VarImplBase>> vars;
        vars.reserve(vars_.size());
        for (const ArenaVar& var : vars_) {
            vars.push_back(var->CloneValue());
        }
        return vars;
    }

    /**
     * @brief 可変決定変数をクローンして Solution を生成する (初回用)。
     * @throws nacre::util::Exception 目的変数が未設定の場合。
     * @complexity O(S) (S は可変決定変数の値の大きさの総和。各可変決定変数をヒープへクローンし、値を丸ごと写す)。
     */
    Solution CreateSolution(const ModelId model_id, const std::vector<VarId>& mutable_decision_var_ids) const {
        std::vector<std::unique_ptr<VarImplBase>> vars;
        vars.reserve(mutable_decision_var_ids.size());
        for (const VarId var_id : mutable_decision_var_ids) {
            vars.push_back(vars_[var_id]->CloneValue());
        }
        return Solution(model_id, mutable_decision_var_ids, std::move(vars), GetObjective());
    }

    /**
     * @brief 既存の Solution へ値を上書きする。解の各変数の容量が値に足りれば、ヒープを確保しない。
     * @pre dst の可変決定変数構成が本マネージャと整合すること。
     * @complexity `ModelState::ExportSolutionTo` に同じ。
     */
    void ExportSolutionTo(Solution& dst) const {
        for (std::size_t i = 0; i < dst.mutable_decision_var_ids_.size(); ++i) {
            dst.vars_[i]->CopyValueFrom(vars_[dst.mutable_decision_var_ids_[i]].get());
        }
        dst.objective_ = GetObjective();
    }

    /**
     * @brief Solution から可変決定変数を復元する。値は Save を経ずに上書きする。
     * @pre src の可変決定変数構成が本マネージャと整合すること。
     * @pre トランザクション外であること。
     * @throws nacre::util::Exception トランザクション中の場合。Release でも検査する。
     * @complexity O(S) (S は可変決定変数の値の大きさの総和。変数ごとに値を丸ごと写す)。
     */
    void ImportSolutionFrom(const Solution& src) {
        if (in_transaction_) [[unlikely]] {
            throw nacre::util::Exception(std::string("トランザクション中のため、関数(") + __func__ +
                                             ")を実行できません。");
        }
        for (std::size_t i = 0; i < src.mutable_decision_var_ids_.size(); ++i) {
            vars_[src.mutable_decision_var_ids_[i]]->CopyValueFrom(src.vars_[i].get());
        }
    }

    /**
     * @brief 変数の現在値を文字列化して返す。
     * @throws nacre::util::Exception var_id が未定義、または範囲外の場合。
     * @complexity `ObservationView::DescribeVarValue` に同じ。
     */
    std::string DescribeValue(VarId var_id) const { return vars_.at(var_id)->ToString(); }

    /**
     * @brief 同じモデル定義から作った別の状態の同じ変数と、値が丸め誤差を除いて等しいかを判定する。
     * @return 値が `VarImplBase::NearEqualValue` で等しければ true。
     * @pre other は本マネージャと同じモデル定義から作られていること。
     * @throws nacre::util::Exception var_id が未定義・範囲外の場合、または比べた浮動小数に非有限値がある場合。
     */
    bool NearEqualValue(VarId var_id, const VarRuntimeManager& other) const {
        return vars_.at(var_id)->NearEqualValue(other.vars_.at(var_id).get());
    }

   private:
    struct DestroyInStorage {
        void operator()(VarImplBase* var) const noexcept { std::destroy_at(var); }
    };
    using ArenaVar = std::unique_ptr<VarImplBase, DestroyInStorage>;

    class DeclaredKeySpaceSizes final : public detail::KeySpaceSizeQuery {
       public:
        explicit DeclaredKeySpaceSizes(const ModelDefinition& model_definition) noexcept
            : model_definition_(model_definition) {}

        std::optional<std::size_t> Find(const nacre::util::TypeId key_type) const override {
            return model_definition_.FindKeySpaceSize(key_type);
        }

       private:
        const ModelDefinition& model_definition_;
    };

    template <class T>
    VarImpl<T>* Locate(const VarId var_id) const noexcept(!nacre::kIsDebug) {
        if constexpr (detail::kVarSlotted<T>) {
            VarImpl<T>* impl = std::launder(
                reinterpret_cast<VarImpl<T>*>(var_storage_.Data() + var_id.ToIndex() * detail::kVarSlotStride));
            if constexpr (nacre::kIsDebug) {
                if (detail::VarImplUtility::CastVar<T>(vars_[var_id].get()) != impl) [[unlikely]] {
                    throw nacre::util::Exception("変数のスロットの番地が、変数の表の番地と一致しません。");
                }
            }
            return impl;
        } else {
            return detail::VarImplUtility::CastVar<T>(vars_[var_id].get());
        }
    }

    static constexpr std::size_t AlignUp(const std::size_t value, const std::size_t align) noexcept {
        return (value + align - 1) & ~(align - 1);
    }

    template <class T>
    void SetValueImpl(const VarWriteRef<T> var_ref,
                      const T& new_value) noexcept(!nacre::kIsDebug && std::is_arithmetic_v<T>) {
        CheckInTransaction(__func__);
        CheckWrittenValue(new_value);

        const VarId var_id = var_ref.GetVarId();
        VarImpl<T>* impl = Locate<T>(var_id);

        if (impl->GetValue() == new_value) return;

        SaveOnFirstWrite(var_id, impl);

        impl->SetValue(new_value);
    }

    template <class Impl>
    void SaveOnFirstWrite(VarId var_id, Impl* impl) {
        if (!impl->IsSaved()) {
            impl->Save();
            if constexpr (nacre::kIsDebug) {
                saved_ordinal_[var_id] = written_var_count_;
            }
            written_var_ids_[written_var_count_++] = var_id;
            return;
        }
        if constexpr (nacre::kIsDebug) {
            if (has_checkpoint_ && !(checkpoint_floor_ <= saved_ordinal_[var_id])) [[unlikely]] {
                throw nacre::util::Exception(
                    "checkpoint 開設前に変更された変数への再書き込みです。部分巻き戻しで checkpoint "
                    "時点の値を復元できません。");
            }
        }
        has_revertible_write_ = true;
    }

    void ClearTrialVar() noexcept {
        written_var_count_ = 0;
        has_revertible_write_ = false;
        if constexpr (nacre::kIsDebug) {
            has_checkpoint_ = false;
        }
    }

    void BeginPropagation(const PropagationMode mode) {
        CheckOutOfTransaction(__func__);

        ClearTrialVar();

        propagation_mode_ = mode;
        in_transaction_ = true;
    }

    template <class T>
    void CheckWrittenValue([[maybe_unused]] const T& value) const {
        if constexpr (nacre::kIsDebug) {
            detail::CheckValue(value,
                               [this]<nacre::util::StrongIdType Key>(std::type_identity<Key>) {
                                   return model_definition_.FindKeySpaceSize<Key>();
                               },
                               detail::CheckedValueKind::VarWrite, {});
        }
    }

    void CheckOutOfTransaction(const char* func_name) const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            if (in_transaction_) [[unlikely]] {
                throw nacre::util::Exception("トランザクション中のため、関数(" + std::string(func_name) +
                                                 ")を実行できません。");
            }
        }
    }

    void CheckInTransaction(const char* func_name) const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            if (!in_transaction_) [[unlikely]] {
                throw nacre::util::Exception("トランザクション外のため、関数(" + std::string(func_name) +
                                                 ")を実行できません。");
            }
        }
    }

    const ModelDefinition& model_definition_;
    bool in_transaction_ = false;
    PropagationMode propagation_mode_ = PropagationMode::Incremental;
    detail::VarStorageBlock var_storage_;
    nacre::util::IdVector<VarId, ArenaVar> vars_;
    std::vector<VarId> written_var_ids_;
    std::size_t written_var_count_ = 0;
    bool has_revertible_write_ = false;
    nacre::util::IdVector<VarId, std::size_t> saved_ordinal_;
    std::size_t checkpoint_floor_ = 0;
    bool has_checkpoint_ = false;
};

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_VAR_RUNTIME_MANAGER_H
