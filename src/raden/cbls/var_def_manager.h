#ifndef RADEN_CBLS_VAR_DEF_MANAGER_H
#define RADEN_CBLS_VAR_DEF_MANAGER_H

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <map>
#include <memory>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <vector>

#include "raden/cbls/definition.h"
#include "raden/cbls/detail/compile_phase.h"
#include "raden/cbls/detail/invariant_key.h"
#include "raden/cbls/var.h"
#include "raden/cbls/var_impl.h"
#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/hash.h"
#include "raden/util/id_vector.h"
#include "raden/util/near_equal.h"
#include "raden/util/type_id.h"

namespace raden::cbls {

/**
 * @brief 変数のまとまりの種類。`Array` は変数配列 (利用者が作る配列と、ヘルパーが新しい変数で出す出力の配列)、`Cells`
 * は ヘルパーの持ち上げの経路のセルの出力 (セルの数だけの変数。添字はライブラリの内部の番号)。
 */
enum class VarGroupKind {
    Array,
    Cells,
};

/**
 * @brief 変数のまとまりの 1 段 (入れ子の配列は外側から 1 段ずつ並ぶ)。`key_type_name` は添字のキー型の表示名
 *        (静的な記憶域を指す)、`size` はこの段の要素数。
 */
struct VarGroupExtent {
    std::string_view key_type_name;
    std::size_t size = 0;
    bool operator==(const VarGroupExtent&) const = default;
};

/**
 * @brief 一緒に作られた変数のまとまり (モデル定義の出力で 1 行にまとめる単位)。
 *        要素の変数は `first_var_id` (先頭の要素の変数 ID) から VarId の連続した範囲を、
 *        入れ子なら外側の段から順に (行優先で) 占める。
 *        `extents` は段ごとのキー型と要素数 (外側から。1 段以上)、`kind` はまとまりの種類。
 */
struct VarGroup {
    VarId first_var_id;
    std::vector<VarGroupExtent> extents;
    VarGroupKind kind = VarGroupKind::Array;

    /** @brief 要素の変数の総数を返す。記録済みのまとまりでは 1 以上。 */
    std::size_t GetVarCount() const noexcept {
        std::size_t count = 1;
        for (const VarGroupExtent& extent : extents) count *= extent.size;
        return count;
    }
};

/**
 * @brief モデルの変数の値型。
 *
 * 算術型は bool・整数型 (文字型を除く。数か文字かの意味論が定まらないため)・浮動小数型に限る。整合性チェックは
 * 値を丸め誤差を除いて比べるので、組み込みの合成 (浮動小数・整数・enum・StrongId・optional・順序つきの範囲・pair・
 * tuple) に載らない構造体 (ToIndex() を持つものを含む) は hidden friend の `CustomNearEqual` を定義する (メンバを
 * std::tie で束ねて NearEqual へ渡す。丸め誤差の入らない型は `a == b` を返す)。
 * ハッシュ表 (unordered 系) は走査順が内容で決まらないので値型に使えない。
 */
template <class T>
concept VarValue = CblsConstType<T> && raden::util::NearComparable<T>;

/**
 * @brief モデル定義フェーズで変数の登録・名前・型の管理を行うクラス。
 * @invariant コンパイル後は変数の追加・変更操作 (AddDecisionVar / AddDerivedVar / GetOrAddDerivedVar / SetName /
 *            SetObjective / Compile) を受け付けない。
 * @invariant 変数の種別は登録時に確定し、以後変わらない。
 * @note 名前は表示専用で、一意でなくてよく、変数の同一性には使わない。変数は `Var` で指す。
 * @note ModelDefinition が所有する。
 * @note スレッド安全性: 外部同期が必要。
 */
class VarDefManager {
    struct TypedIdentity {
        detail::IdentityKey identity;
        raden::util::TypeId type;
        bool operator==(const TypedIdentity&) const = default;
    };
    struct TypedIdentityHash {
        std::size_t operator()(const TypedIdentity& key) const noexcept {
            return static_cast<std::size_t>(
                raden::util::CombineHash(detail::IdentityKeyHash{}(key.identity),
                                             static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(key.type))));
        }
    };

   public:
    /** @brief model_id は発行する Var に保持される。 */
    explicit VarDefManager(ModelId model_id) : model_id_(model_id) {}

    VarDefManager(const VarDefManager&) = delete;
    VarDefManager& operator=(const VarDefManager&) = delete;
    VarDefManager(VarDefManager&&) = delete;
    VarDefManager& operator=(VarDefManager&&) = delete;

    const ModelId& GetModelId() const noexcept { return model_id_; }

    /**
     * @brief 決定変数をモデルに登録する。
     * @param name 空なら `v<id>`。
     * @throws raden::util::Exception コンパイル済みの場合。
     */
    template <class T>
    Var<T> AddDecisionVar(const T& initial_value, const std::string_view name = {}) {
        return RegisterVar<T>(name, initial_value, VarKind::Decision);
    }

    /**
     * @brief 派生変数をモデルに登録する。
     * @param name 空なら `v<id>`。
     * @throws raden::util::Exception コンパイル済みの場合。
     * @note 初期伝播までの値は T{}。
     */
    template <class T>
    Var<T> AddDerivedVar(const std::string_view name = {}) {
        return RegisterVar<T>(name, T{}, VarKind::Derived);
    }

    /**
     * @brief 冪等性キーと値型 T で派生変数を登録する。
     * @tparam T 変数の値型。同じキーでも値型が違えば別の変数になる。
     * @param key 変数の名前はキーの label になる (一意でなくてよい)。
     * @throws raden::util::Exception 同一キー・同一値型の変数が登録済み、またはコンパイル済みの場合。
     */
    template <class T>
    Var<T> AddDerivedVar(const detail::InvariantKey& key) {
        TypedIdentity typed{key.Identity(), raden::util::TypeIdOf<T>()};
        if (key_var_ids_.contains(typed)) [[unlikely]] {
            throw raden::util::Exception("冪等性キー(" + key.Label() + ")の派生変数は既に登録されています。");
        }
        const Var<T> var = RegisterVar<T>(key.Label(), T{}, VarKind::Derived);
        key_var_ids_.emplace(std::move(typed), var.GetVarId());
        return var;
    }

    /**
     * @brief 冪等性キーと値型 T の派生変数が存在すれば取得し、なければ新規登録する。
     * @tparam T 同じキーでも値型が違えば別の変数になる。
     * @throws raden::util::Exception 新規登録時にコンパイル済みの場合。
     */
    template <class T>
    Var<T> GetOrAddDerivedVar(const detail::InvariantKey& key) {
        const auto it = key_var_ids_.find(TypedIdentity{key.Identity(), raden::util::TypeIdOf<T>()});
        if (it != key_var_ids_.end()) {
            return Var<T>(it->second, model_id_);
        }
        return AddDerivedVar<T>(key);
    }

    /** @brief 冪等性キーと値型 T の派生変数が登録済みかを判定する。 */
    template <class T>
    bool HasVar(const detail::InvariantKey& key) const {
        return key_var_ids_.contains(TypedIdentity{key.Identity(), raden::util::TypeIdOf<T>()});
    }

    /**
     * @brief 変数の種別を返す。
     * @throws raden::util::Exception var_id が未定義、または登録済み範囲外の場合。
     */
    VarKind GetVarKind(VarId var_id) const {
        CheckVarDefined(var_id);
        return var_kinds_[var_id];
    }

    /**
     * @brief `Var` で指した変数の種別を返す。
     * @throws raden::util::Exception var_id が未定義、または登録済み範囲外の場合。
     */
    template <class T>
    VarKind GetVarKind(const Var<T> var) const {
        return GetVarKind(var.GetVarId());
    }

    /**
     * @brief 変数の名前 (表示名) を返す。
     * @return 常に空でない。
     * @throws raden::util::Exception var_id が未定義、または登録済み範囲外の場合。
     */
    const std::string& GetName(VarId var_id) const {
        CheckVarDefined(var_id);
        return var_names_[var_id];
    }

    /**
     * @brief `Var` で指した変数の名前 (表示名) を返す。
     * @return 常に空でない。
     * @throws raden::util::Exception var_id が未定義、または登録済み範囲外の場合。
     */
    template <class T>
    const std::string& GetName(const Var<T> var) const {
        return GetName(var.GetVarId());
    }

    /**
     * @brief 変数の説明 (人が読む文) を返す。
     * @return 付けていなければ空。参照はこの管理者が次に `SetName` を受けるまで有効。
     * @throws raden::util::Exception var_id が未定義、または登録済み範囲外の場合。
     */
    std::string_view GetDescription(VarId var_id) const {
        CheckVarDefined(var_id);
        const auto it = var_descriptions_.find(var_id);
        return it == var_descriptions_.end() ? std::string_view{} : std::string_view{it->second};
    }

    /**
     * @brief 変数に名前 (表示名) と説明を組で付ける。既存の名前と説明は上書きされ、説明を省けば説明は無しになる。
     * @throws raden::util::Exception var が未定義/範囲外、コンパイル済み、または名前が空の場合。
     */
    template <class T>
    void SetName(const Var<T> var, std::string name, std::string description = {}) {
        const VarId var_id = var.GetVarId();
        CheckVarDefined(var_id);
        detail::ThrowIfCompiled(compiled_, __func__);
        if (name.empty()) [[unlikely]] {
            throw raden::util::Exception("変数の名前が空です。");
        }
        var_names_[var_id] = std::move(name);
        if (description.empty()) {
            var_descriptions_.erase(var_id);
        } else {
            var_descriptions_.insert_or_assign(var_id, std::move(description));
        }
    }

    /**
     * @brief 変数の値型の表示名を返す。
     * @return 静的な記憶域を指す。
     * @throws raden::util::Exception var_id が未定義、または登録済み範囲外の場合。
     */
    std::string_view GetValueTypeName(VarId var_id) const {
        CheckVarDefined(var_id);
        return var_storage_ops_[var_id]->value_type_name();
    }

    /**
     * @brief 一緒に作られた変数のまとまりを記録する (名前は持たない)。
     * @param var_ids 要素の変数 ID を、外側の段から順に (行優先で) 平らに並べた列。
     * @param extents 段ごとのキー型と要素数 (外側から。1 段以上)。
     * @post 要素が 0 個なら何も記録しない。先頭の変数 ID が同じで段と種類も同じまとまりが記録済みなら何も足さない
     *       (冪等の再登録)。それ以外はまとまりを 1 つ足す。記録したまとまりの変数 ID の範囲は互いに重ならない。
     * @throws raden::util::Exception コンパイル済みの場合、要素の変数 ID が未定義か範囲外の場合、要素数が段ごとの
     *         要素数の積と食い違う場合、要素の変数 ID が先頭から 1 ずつ増える連続した範囲でない場合、先頭の変数 ID が
     *         同じ記録済みのまとまりと段か種類が食い違う場合、記録済みのまとまりと変数 ID の範囲が重なる場合。
     */
    void RecordVarGroup(const std::span<const VarId> var_ids, std::vector<VarGroupExtent> extents,
                        const VarGroupKind kind) {
        detail::ThrowIfCompiled(compiled_, __func__);
        for (const VarId var_id : var_ids) CheckVarDefined(var_id);
        if (var_ids.empty()) return;
        const VarId first = var_ids.front();
        std::size_t product = 1;
        for (const VarGroupExtent& extent : extents) product *= extent.size;
        if (extents.empty() || product != var_ids.size()) [[unlikely]] {
            throw raden::util::Exception("変数のまとまりの要素数 (" + std::to_string(var_ids.size()) +
                                             ") が段ごとの要素数の積と食い違います。");
        }
        for (std::size_t i = 0; i < var_ids.size(); ++i) {
            if (var_ids[i].ToIndex() != first.ToIndex() + i) [[unlikely]] {
                throw raden::util::Exception(
                    "変数のまとまりの要素の変数 ID が連続していません。新しい変数の配列は "
                    "ModelDefinition::IssueNewArrayGroup で、既存の変数を含む配列は detail::IssueArrayWithoutGroup "
                    "で発行してください。");
            }
        }
        const std::size_t begin = first.ToIndex();
        const std::size_t end = begin + var_ids.size();
        const auto same = var_group_index_.find(begin);
        if (same != var_group_index_.end()) {
            const VarGroup& recorded = var_groups_[same->second];
            if (recorded.extents != extents || recorded.kind != kind) [[unlikely]] {
                throw raden::util::Exception("先頭の変数 ID が同じ変数のまとまりが、別の段か種類で記録済みです。");
            }
            return;
        }
        const auto next = var_group_index_.lower_bound(begin);
        const bool overlaps_next = next != var_group_index_.end() && next->first < end;
        const bool overlaps_prev = next != var_group_index_.begin() &&
                                   std::prev(next)->first + var_groups_[std::prev(next)->second].GetVarCount() > begin;
        if (overlaps_next || overlaps_prev) [[unlikely]] {
            throw raden::util::Exception("変数のまとまりの変数 ID の範囲 [" + std::to_string(begin) + ", " +
                                             std::to_string(end) + ") が、記録済みのまとまりと重なります。");
        }
        var_group_index_.emplace(begin, var_groups_.size());
        var_groups_.push_back(VarGroup{.first_var_id = first, .extents = std::move(extents), .kind = kind});
    }

    /** @brief 記録したまとまりを記録の順に返す。 */
    std::span<const VarGroup> GetVarGroups() const noexcept { return var_groups_; }

    const raden::util::IdVector<VarId, std::unique_ptr<VarImplBase>>& GetInitialVars() const noexcept {
        return initial_vars_;
    }

    /** @brief 変数ごとの記憶域の性質を返す。各要素は値型ごとの静的な表を指す。 */
    const raden::util::IdVector<VarId, const detail::VarStorageOps*>& GetVarStorageOps() const noexcept {
        return var_storage_ops_;
    }

    /**
     * @brief 指定変数の初期 VarImpl を返す。
     * @throws raden::util::Exception var_id が未定義、または登録済み範囲外の場合。
     */
    const std::unique_ptr<VarImplBase>& GetInitialVar(VarId var_id) const {
        CheckVarDefined(var_id);
        return initial_vars_[var_id];
    }

    /**
     * @brief 初期値を返す。
     * @throws raden::util::Exception var_id が未定義、または登録済み範囲外の場合。
     *         Debug ビルドでは T が登録型と不一致のときも送出する。
     */
    template <class T>
    const T& GetInitialValue(VarId var_id) const {
        CheckVarDefined(var_id);
        const VarImpl<T>* impl = detail::VarImplUtility::CastVar<T>(initial_vars_[var_id].get());
        return impl->GetValue();
    }

    /**
     * @brief `Var` で指した変数の初期値を返す。
     * @throws raden::util::Exception var_id が未定義、または登録済み範囲外の場合。
     *         Debug ビルドでは T が登録型と不一致のときも送出する。
     */
    template <class T>
    const T& GetInitialValue(const Var<T> var) const {
        const VarId var_id = var.GetVarId();
        return GetInitialValue<T>(var_id);
    }

    /**
     * @brief 目的変数を設定する。
     * @throws raden::util::Exception コンパイル済み、または指定変数が未定義/範囲外の場合。
     */
    void SetObjective(const Var<double> objective_var) {
        detail::ThrowIfCompiled(compiled_, __func__);
        const VarId var_id = objective_var.GetVarId();
        CheckVarDefined(var_id);
        objective_var_id_ = var_id;
    }

    /**
     * @brief 目的変数の ID を返す。
     * @throws raden::util::Exception 目的変数が未設定の場合。
     */
    VarId GetObjectiveVarId() const {
        if (objective_var_id_.IsUndefined()) [[unlikely]] {
            throw raden::util::Exception("目的変数が登録されていません。");
        }
        return objective_var_id_;
    }

    bool HasObjectiveVarId() const noexcept { return !objective_var_id_.IsUndefined(); }

    /**
     * @brief 変数の初期値を文字列化して返す。
     * @throws raden::util::Exception var_id が未定義、または登録済み範囲外の場合。
     * @complexity `ObservationView::DescribeVarInitialValue` に同じ。
     */
    std::string DescribeInitialValue(VarId var_id) const {
        CheckVarDefined(var_id);
        return initial_vars_[var_id]->ToString();
    }

    std::size_t GetVarCount() const noexcept { return initial_vars_.size(); }

    /** @throws raden::util::Exception 変数が 1 つも登録されていない場合。 */
    void ThrowIfNoVarDefined() const {
        if (initial_vars_.empty()) [[unlikely]] {
            throw raden::util::Exception("変数が一つも定義されていません。");
        }
    }

    /**
     * @brief 変数定義を確定し、ランタイムへの遷移を許可する。
     * @throws raden::util::Exception コンパイル済み、または変数が未登録の場合。
     */
    void Compile() {
        detail::ThrowIfCompiled(compiled_, __func__);
        ThrowIfNoVarDefined();

        compiled_ = true;
    }

    /**
     * @brief コンパイル前に戻し、変数定義の変更を再び許す。
     * @post 未コンパイルに戻る。変数の定義と初期値はそのまま残る。未コンパイルで呼んだ場合は何も変わらない。
     */
    void DiscardCompiled() noexcept { compiled_ = false; }

   private:
    template <VarValue T>
    Var<T> RegisterVar(const std::string_view name, const T& initial_value, VarKind var_kind) {
        detail::ThrowIfCompiled(compiled_, __func__);

        const VarId var_id = VarId::FromIndex(initial_vars_.size());
        initial_vars_.push_back(std::make_unique<VarImpl<T>>(initial_value));
        var_storage_ops_.push_back(&detail::kVarStorageOps<T>);
        var_names_.push_back(name.empty() ? detail::VarIdToken(var_id) : std::string(name));
        var_kinds_.push_back(var_kind);
        return Var<T>(var_id, model_id_);
    }

    void CheckVarDefined(VarId var_id) const {
        if (var_id.IsUndefined()) [[unlikely]] {
            throw raden::util::Exception("変数が登録されていません。");
        }
        raden::util::CheckInvalid(var_id, initial_vars_.size());
    }

    raden::util::IdVector<VarId, std::unique_ptr<VarImplBase>> initial_vars_;
    raden::util::IdVector<VarId, const detail::VarStorageOps*> var_storage_ops_;
    raden::util::IdVector<VarId, std::string> var_names_;
    std::unordered_map<VarId, std::string> var_descriptions_;
    raden::util::IdVector<VarId, VarKind> var_kinds_;
    std::unordered_map<TypedIdentity, VarId, TypedIdentityHash> key_var_ids_;
    std::vector<VarGroup> var_groups_;
    std::map<std::size_t, std::size_t> var_group_index_;
    VarId objective_var_id_;
    bool compiled_ = false;
    ModelId model_id_ = ModelId::Undefined();
};

}  // namespace raden::cbls

#endif  // RADEN_CBLS_VAR_DEF_MANAGER_H
