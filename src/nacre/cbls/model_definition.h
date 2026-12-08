#ifndef NACRE_CBLS_MODEL_DEFINITION_H
#define NACRE_CBLS_MODEL_DEFINITION_H

#include <atomic>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "nacre/cbls/definition.h"
#include "nacre/cbls/detail/constant_pool.h"
#include "nacre/cbls/detail/index_suffix.h"
#include "nacre/cbls/detail/invariant_key.h"
#include "nacre/cbls/detail/partition_array.h"
#include "nacre/cbls/detail/value_check.h"
#include "nacre/cbls/env.h"
#include "nacre/cbls/key_space.h"
#include "nacre/cbls/node.h"
#include "nacre/cbls/node_def_manager.h"
#include "nacre/cbls/node_handle.h"
#include "nacre/cbls/var.h"
#include "nacre/cbls/var_adapter.h"
#include "nacre/cbls/var_array.h"
#include "nacre/cbls/var_def_manager.h"
#include "nacre/cbls/var_impl.h"
#include "nacre/cbls/work_def_manager.h"
#include "nacre/cbls/work_handle.h"
#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/hash.h"
#include "nacre/util/id_remapper.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/strong_id.h"
#include "nacre/util/traits.h"
#include "nacre/util/type_id.h"

namespace nacre {
namespace testing {
class TestAccessor;
}  // namespace testing

namespace cbls {

namespace detail {
template <class V>
struct TableCell {
    using type = V;
};

template <nacre::util::StrongIdType K, class V>
struct TableCell<nacre::util::IdVector<K, V>> : TableCell<V> {};

template <nacre::util::StrongIdType K, class V>
struct DecisionVarsOfTable {
    using type = nacre::util::IdVector<K, Var<V>>;
};
template <nacre::util::StrongIdType K, nacre::util::StrongIdType K2, class W>
struct DecisionVarsOfTable<K, nacre::util::IdVector<K2, W>> {
    using type = nacre::util::IdVector<K, typename DecisionVarsOfTable<K2, W>::type>;
};

template <class V>
using TableCellT = typename TableCell<V>::type;

template <class T, class U>
using DecisionValueT = std::conditional_t<std::is_void_v<T>, U, T>;

template <nacre::util::StrongIdType K>
std::string ElementName(const std::string_view name, const K key) {
    if (name.empty()) return {};
    std::string element_name(name);
    AppendIndexSuffix(element_name, key.ToIndex());
    return element_name;
}
}  // namespace detail

/** @brief 宣言済みのキー空間 1 つの表示用の情報。`key_type_name` は静的な記憶域を指す。 */
struct KeySpaceInfo {
    std::string_view key_type_name;
    std::size_t size = 0;
    bool operator==(const KeySpaceInfo&) const = default;
};

/**
 * @brief モデルの定義情報を保持するクラス。
 * @invariant コンパイル済みの間は定義変更不可。
 */
class ModelDefinition {
   public:
    /**
     * @brief モデルを構築する。
     * @param env 本オブジェクトより長く生存すること。
     * @throws nacre::util::Exception プロセスで発行できるモデルの ID を使い切った場合。
     */
    ModelDefinition(const Env& env)
        : model_id_(GenerateModelId()),
          env_(env),
          var_def_manager_(model_id_),
          work_def_manager_(model_id_),
          node_def_manager_(model_id_) {}

    ModelDefinition(const ModelDefinition&) = delete;
    ModelDefinition& operator=(const ModelDefinition&) = delete;
    ModelDefinition(ModelDefinition&&) = delete;
    ModelDefinition& operator=(ModelDefinition&&) = delete;

    /** @brief モデル ID を返す。他の ModelDefinition の ID と重ならない。 */
    ModelId GetModelId() const noexcept { return model_id_; }

    /**
     * @brief Var が本モデルで発行されたものかを検証する (別モデルが発行した変数の混用検出)。
     * @throws nacre::util::Exception var の ModelId が本モデルと一致しない場合
     *         (別モデルで発行された変数、または未初期化のデフォルト構築の変数)。
     */
    template <class T>
    void CheckHandleModelId(const Var<T>& var) const {
        detail::CheckIssuer(detail::Issuer::Of(var.GetModelId()), model_id_, "変数", detail::IssuedKind::Var);
    }

    /**
     * @brief WorkHandle が本モデルで発行されたものかを検証する (別モデル発行 handle の混用検出)。
     * @throws nacre::util::Exception handle の ModelId が本モデルと一致しない場合
     *         (別モデルで発行されたハンドル、または未初期化のデフォルト構築ハンドル)。
     */
    template <class T>
    void CheckHandleModelId(const WorkHandle<T>& handle) const {
        detail::CheckIssuer(detail::Issuer::Of(handle.GetModelId()), model_id_, "WorkHandle",
                            detail::IssuedKind::Handle);
    }

    /**
     * @brief NodeHandle が本モデルで発行されたものかを検証する (別モデル発行 handle の混用検出)。
     * @throws nacre::util::Exception handle の ModelId が本モデルと一致しない場合
     *         (別モデルで発行されたハンドル、または未初期化のデフォルト構築ハンドル)。
     */
    template <NodeType K>
    void CheckHandleModelId(const NodeHandle<K>& handle) const {
        detail::CheckIssuer(detail::Issuer::Of(handle.GetModelId()), model_id_, "NodeHandle",
                            detail::IssuedKind::Handle);
    }

    /**
     * @brief IdVector が内包する全 Var の ModelId を検証する。
     * @throws nacre::util::Exception いずれかの末端 Var が別モデル / 未初期化の場合。
     */
    template <class Key, class V>
    void CheckHandleModelId(const nacre::util::IdVector<Key, V>& vec) const {
        for (const auto& elem : vec) {
            CheckHandleModelId(elem);
        }
    }

    /**
     * @brief std::vector が内包する全 Var の ModelId を検証する。
     * @throws nacre::util::Exception いずれかの末端 Var が別モデル / 未初期化の場合。
     */
    template <class V>
    void CheckHandleModelId(const std::vector<V>& vec) const {
        for (const auto& elem : vec) {
            CheckHandleModelId(elem);
        }
    }

    /**
     * @brief 入力記述子の静的入力が内包する全 Var の ModelId を検証する。
     * @throws nacre::util::Exception いずれかの末端 Var が別モデル / 未初期化の場合。
     */
    template <InputDescriptor D>
    void CheckHandleModelId(const D& descriptor) const {
        CheckHandleModelId(InputTraits<D>::StaticInputs(descriptor));
    }

    /**
     * @brief tuple の各要素が内包する全 Var の ModelId を検証する。
     * @throws nacre::util::Exception いずれかの末端 Var が別モデル / 未初期化の場合。
     */
    template <class... Xs>
    void CheckHandleModelId(const std::tuple<Xs...>& t) const {
        std::apply([this](const auto&... elem) { (CheckHandleModelId(elem), ...); }, t);
    }

    /**
     * @brief Spec (In/Out/Read/Work) が内包する全 Var の ModelId を検証する。
     * @throws nacre::util::Exception いずれかの末端 Var が別モデル / 未初期化の場合。
     */
    template <SpecKind K, class... H>
    void CheckHandleModelId(const Spec<K, H...>& spec) const {
        CheckHandleModelId(spec.tuple_);
    }

    const Env& GetEnv() const noexcept { return env_; }

    const VarDefManager& GetVarDefManager() const noexcept { return var_def_manager_; }

    /**
     * @brief 変数定義マネージャを返す。
     * @throws nacre::util::Exception コンパイル済みの場合。
     */
    VarDefManager& GetVarDefManager() {
        detail::ThrowIfCompiled(compiled_, __func__);
        return var_def_manager_;
    }

    const WorkDefManager& GetWorkDefManager() const noexcept { return work_def_manager_; }

    /**
     * @brief ワーク定義マネージャを返す。
     * @throws nacre::util::Exception コンパイル済みの場合。
     */
    WorkDefManager& GetWorkDefManager() {
        detail::ThrowIfCompiled(compiled_, __func__);
        return work_def_manager_;
    }

    const NodeDefManager& GetNodeDefManager() const noexcept { return node_def_manager_; }

    /**
     * @brief ノード定義マネージャを返す。
     * @throws nacre::util::Exception コンパイル済みの場合。
     */
    NodeDefManager& GetNodeDefManager() {
        detail::ThrowIfCompiled(compiled_, __func__);
        return node_def_manager_;
    }

    /**
     * @brief 各定義マネージャをコンパイルし、定義を確定させる。
     * @post IsCompiled()。例外を送出した場合は、本定義も各定義マネージャもコンパイル前のまま変わらない。
     * @throws nacre::util::Exception コンパイル済みの場合。
     * @throws nacre::util::Exception 変数が 1 つも登録されていない場合。
     * @throws nacre::util::Exception `NodeDefManager::Compile` が送出する場合 (依存の循環など)。
     * @throws nacre::util::Exception 変数の宣言種別と実際の生産者が対応しない場合。
     */
    void Compile() {
        detail::ThrowIfCompiled(compiled_, __func__);

        var_def_manager_.ThrowIfNoVarDefined();
        node_def_manager_.Compile(var_def_manager_.GetInitialVars().size());
        if (std::optional<std::string> mismatch = FindVarKindMismatch()) [[unlikely]] {
            node_def_manager_.DiscardCompiled();
            throw nacre::util::Exception(*std::move(mismatch));
        }
        var_def_manager_.Compile();

        compiled_ = true;
    }

    /**
     * @brief コンパイルの産物を捨て、定義フェーズへ戻す。
     * @pre 本定義を参照する実行状態 (ModelState) が残っていないこと。
     * @post !IsCompiled()。各定義マネージャもコンパイル前に戻る。未コンパイルで呼んだ場合は何も変わらない。
     * @post 定義 (変数・初期値・ノード・定数・キー空間) はそのまま残る。
     */
    void DiscardCompiled() noexcept {
        var_def_manager_.DiscardCompiled();
        node_def_manager_.DiscardCompiled();
        compiled_ = false;
    }

    bool IsCompiled() const noexcept { return compiled_; }

    /**
     * @brief ID 型 `T` のキー空間を宣言し、発行する。同じ ID 型を同じサイズで宣言し直すと同じ空間を返す。
     * @post `GetKeySpace<T>()` が本返り値と等しい空間を返す。
     * @throws nacre::util::Exception コンパイル済みの場合、または同一 ID 型が異なるサイズで
     *         宣言済みの場合。
     */
    template <nacre::util::StrongIdType T>
    KeySpace<T> DeclareKeySpace(const std::size_t size) {
        detail::ThrowIfCompiled(compiled_, __func__);

        const nacre::util::TypeId type_id = nacre::util::TypeIdOf<T>();
        const auto [it, inserted] = key_space_index_.emplace(type_id, key_spaces_.size());
        if (inserted)
            key_spaces_.push_back(KeySpaceInfo{.key_type_name = util::detail::TypeDisplayName<T>(), .size = size});
        const std::size_t declared = key_spaces_[it->second].size;
        if (!inserted && declared != size) [[unlikely]] {
            throw nacre::util::Exception(
                "同一の ID 型に対して異なるサイズのキー空間が宣言されました。"
                "1 つのモデルで 1 つの ID 型が取りうる値域は 1 つだけです。宣言済み=" +
                std::to_string(declared) + " 今回=" + std::to_string(size));
        }
        return KeySpace<T>(size, model_id_);
    }

    /**
     * @brief 採番済みの `IdRemapper` を ID 型 `T` のキー空間として宣言し、発行する。
     * @post `remapper.IsFrozen()` が `true` となる。
     * @throws nacre::util::Exception コンパイル済みの場合、または同一 ID 型が異なるサイズで
     *         宣言済みの場合。
     */
    template <class Original, nacre::util::StrongIdType T>
    KeySpace<T> DeclareKeySpace(nacre::util::IdRemapper<Original, T>& remapper) {
        const KeySpace<T> key_space = DeclareKeySpace<T>(remapper.size());
        remapper.Freeze();
        return key_space;
    }

    /**
     * @brief 共有実体を intern し、モデル内の実体とその識別子を返す。
     *        決定的ハッシュと `==` を持つ型は内容の等しい実体を 1 つに畳み、持たない型は登録ごとに別実体になる。
     * @param value 既存実体が無い場合は複製せずそのまま取り込まれる。
     * @throws nacre::util::Exception コンパイル済みの場合、`value` が空の場合、または
     *         同一アドレスが異なる型で intern 済みの場合。
     */
    template <class T>
    InternedConstant<T> InternConstant(std::shared_ptr<const T> value) {
        detail::ThrowIfCompiled(compiled_, __func__);
        return constant_pool_.Intern<T>(std::move(value));
    }

    /**
     * @brief 定数データを intern し、モデル内の実体とその識別子を返す。
     *        決定的ハッシュと `==` を持つ型は内容の等しい実体を 1 つに畳み、持たない型は登録ごとに別実体になる。
     * @throws nacre::util::Exception コンパイル済みの場合。
     */
    template <class T>
    InternedConstant<T> InternConstant(T value) {
        detail::ThrowIfCompiled(compiled_, __func__);
        return constant_pool_.Intern<T>(std::move(value));
    }

    /**
     * @brief 定数に名前と説明を付ける。既存の名前と説明は上書きされる。説明が空なら説明は無しになる。
     *
     * 内容で畳まれた定数 (同じ識別子) は名前と説明を共有する。
     * @throws nacre::util::Exception コンパイル済みの場合、定数が別モデル / 未発行の場合、または名前が空の場合。
     */
    template <class C>
        requires requires(const C& constant) {
            { constant.GetConstantId() } -> std::same_as<ConstantId>;
            { constant.GetModelId() } -> std::same_as<ModelId>;
        }
    void SetConstantName(const C& constant, std::string name, std::string description) {
        detail::ThrowIfCompiled(compiled_, __func__);
        CheckHandleModelId(constant);
        if (name.empty()) [[unlikely]] {
            throw nacre::util::Exception("定数の名前が空です。");
        }
        constant_pool_.SetName(constant.GetConstantId(), std::move(name), std::move(description));
    }

    /** @brief 名前を付けた定数を、識別子の昇順に返す。 */
    const std::map<ConstantId, detail::ConstantName>& GetConstantNames() const noexcept {
        return constant_pool_.Names();
    }

    /**
     * @brief 宣言済みのキー空間を、宣言の順に返す。同じキー型を宣言し直しても位置は最初の宣言のまま。
     * @complexity O(宣言済みのキー空間の数)。
     */
    std::vector<KeySpaceInfo> GetKeySpaceInfos() const { return key_spaces_; }

    /**
     * @brief 新しい変数の列を変数配列として発行し、変数のまとまり (`VarGroupKind::Array`) として記録する。
     * @tparam Elem 要素の型 (`Var<T>`、または 1 段内側の列 `IdVector<K2, ...>`)。
     * @param elems 要素の列 (その配列のために作った新しい変数。行の大きさは揃っていること)。
     * @param key_space 最も外側の段のキー空間を宣言・照合するか (`detail::ArrayKeySpace`)。
     *        内側の段は常に宣言・照合する。
     * @return 発行した変数配列 (入れ子なら入れ子の変数配列)。
     * @post 入れ子の列は最も外側の 1 つのまとまりとして、段ごとのキー型と要素数を付けて記録される (内側の行は記録
     *       されない)。それ以外は `VarDefManager::RecordVarGroup` の事後条件のとおり (要素 0 個は記録しない)。
     * @throws nacre::util::Exception コンパイル済みの場合、キー空間が別の大きさで宣言済みの場合、
     *         `VarDefManager::RecordVarGroup` が送出する場合。
     */
    template <nacre::util::StrongIdType K, class Elem>
    auto IssueNewArrayGroup(nacre::util::IdVector<K, Elem> elems, const detail::ArrayKeySpace key_space) {
        return IssueAndRecordGroup(std::move(elems), key_space, VarGroupKind::Array);
    }

    /**
     * @brief セルの出力の変数の列を、最も外側の段のキー空間を宣言せずに変数配列として発行し、変数のまとまり
     *        (`VarGroupKind::Cells`) として記録する。
     * @tparam CellKeyT セルの添字の型 (ライブラリの内部の番号)。
     * @tparam Elem 要素の型 (`Var<T>`、または 1 段内側の列 `IdVector<K2, ...>`。内側の段のキー空間は宣言・照合する)。
     * @post `IssueNewArrayGroup` と同じ規則で、種類 `VarGroupKind::Cells` のまとまりが記録される。
     * @throws nacre::util::Exception `IssueNewArrayGroup` と同じ。
     */
    template <nacre::util::StrongIdType CellKeyT, class Elem>
    auto IssueNewCellGroup(nacre::util::IdVector<CellKeyT, Elem> elems) {
        return IssueAndRecordGroup(std::move(elems), detail::ArrayKeySpace::LeaveOuterUndeclared, VarGroupKind::Cells);
    }

    /**
     * @brief 冪等性キーの同一性の記録を内容で正準化する。内容の等しい記録には同じ実体を返す。
     *        コンパイル済みでも送出しない。
     * @complexity 平均 O(記録の語数)。
     */
    std::shared_ptr<const detail::IdentityRecord> InternIdentityRecord(detail::IdentityRecord record) {
        return identity_record_pool_.Intern(std::move(record));
    }

    /**
     * @brief 宣言済みのキー空間を返す。
     * @throws nacre::util::Exception 未宣言の場合。
     */
    template <nacre::util::StrongIdType T>
    KeySpace<T> GetKeySpace() const {
        const auto it = key_space_index_.find(nacre::util::TypeIdOf<T>());
        if (it == key_space_index_.end()) [[unlikely]] {
            throw nacre::util::Exception(
                "キー空間が未宣言の ID 型が使用されました。Model::DeclareKeySpace で宣言してください。");
        }
        return KeySpace<T>(key_spaces_[it->second].size, model_id_);
    }

    /**
     * @brief キー空間が宣言済みなら大きさを、未宣言なら無値を返す。
     * @complexity 平均 O(1)。
     */
    template <nacre::util::StrongIdType T>
    std::optional<std::size_t> FindKeySpaceSize() const {
        return FindKeySpaceSize(nacre::util::TypeIdOf<T>());
    }

    /**
     * @brief キー型の型 ID で、キー空間が宣言済みなら大きさを、未宣言なら無値を返す。
     * @complexity 平均 O(1)。
     */
    std::optional<std::size_t> FindKeySpaceSize(const nacre::util::TypeId key_type) const {
        const auto it = key_space_index_.find(key_type);
        if (it == key_space_index_.end()) return std::nullopt;
        return key_spaces_[it->second].size;
    }

    /**
     * @brief キー空間 K の全キーを走る添字を発行する。
     * @throws nacre::util::Exception K のキー空間が未宣言の場合。
     */
    template <nacre::util::StrongIdType K>
    ::nacre::cbls::Each<K> Each() const {
        return ::nacre::cbls::Each<K>(GetKeySpace<K>());
    }

    /**
     * @brief キー付きの決定変数を定義し、変数配列として返す。
     *        名前を指定すると各変数は `name[キー番号]` になる。キー空間 K を要素数で宣言するか、宣言済みの大きさと
     *        照合する。行の表を値に持つ表は、行ごとの変数配列を値に持つ入れ子の配列になる (行の変数は
     *        `name[行のキー番号][キー番号]` で命名し、行のキー空間も同様に宣言・照合する)。表が空なら要素 0 個の
     *        配列になり、キー空間 K は大きさ 0 で宣言する (入れ子では行のキー空間は宣言しない)。
     * @tparam T 変数の値型、または行の表の型。
     * @param name 名前 (表示専用)。空なら各変数は `v<id>`。
     * @throws nacre::util::Exception コンパイル済みの場合、行の大きさが揃っていない場合、キー空間が別の大きさで
     *         宣言済みの場合、値のキーの型のキー空間が呼ぶ前に未宣言の場合 (表が空でも、配列のキー型と同じでも)、
     *         または要素の初期値が検査に通らない場合 (`AddDecisionVar` と同じ)。
     * @complexity `Model::AddDecisionVarArray` に同じ。
     */
    template <class T, nacre::util::StrongIdType K>
    detail::VarArrayOfTableT<K, T> AddDecisionVarArray(const nacre::util::IdVector<K, T>& initial_values,
                                                       const std::string_view name = {}) {
        detail::ThrowIfCompiled(compiled_, __func__);
        detail::RequireValueKeySpace<detail::TableCellT<T>>(KeyExtentOf());
        return IssueNewArrayGroup(AddDecisionVarTable(initial_values, name, {}), detail::ArrayKeySpace::Declare);
    }

    /**
     * @brief 決定変数を定義する。初期値は `AddConst` の値と同じ規則で検査する。
     * @param name 名前 (表示専用)。空なら `v<id>`。
     * @throws nacre::util::Exception コンパイル済みの場合、浮動小数 (浮動小数を要素に持つ範囲の要素を含む) の
     *         初期値が非有限の場合、初期値のキーの型のキー空間が未宣言の場合、またはキーの値か要素がキー空間の
     *         範囲外の場合。
     * @complexity O(初期値の大きさ)。
     */
    template <class T>
    Var<T> AddDecisionVar(T initial_value, const std::string_view name = {}) {
        detail::ThrowIfCompiled(compiled_, __func__);
        return RegisterDecisionVar(std::move(initial_value), name, {});
    }

    /**
     * @brief キー付きの派生変数を定義し、変数配列として返す。
     *        名前を指定すると各変数は `name[キー番号]` になる。値は生産者 (Invariant) が決める。キー空間 K を
     *        要素数で宣言するか、宣言済みの大きさと照合する。
     * @param name 名前 (表示専用)。空なら各変数は `v<id>`。
     * @throws nacre::util::Exception コンパイル済みの場合、または K のキー空間が別の大きさで宣言済みの場合。
     * @complexity `Model::AddDerivedVarArray` に同じ。
     */
    template <class T, nacre::util::StrongIdType K>
    VarArray<K, T> AddDerivedVarArray(const std::size_t count, const std::string_view name = {}) {
        detail::ThrowIfCompiled(compiled_, __func__);
        const KeySpace<K> key_space = DeclareKeySpace<K>(count);

        nacre::util::IdVector<K, Var<T>> vars;
        vars.reserve(count);
        for (const K key : key_space) {
            vars.push_back(var_def_manager_.AddDerivedVar<T>(detail::ElementName(name, key)));
        }
        return IssueNewArrayGroup(std::move(vars), detail::ArrayKeySpace::Declare);
    }

    /**
     * @brief 既存の変数の表を検査して変数配列にする。
     *        キー空間 K を要素数で宣言するか、宣言済みの大きさと照合する。表が空なら要素 0 個の配列になる。同じ変数を
     *        複数のキーに置いてよい。取り込んだ後に元の表を書き換えても配列は変わらない。
     * @throws nacre::util::Exception コンパイル済みの場合、未定義の変数か別モデルの変数を含む場合 (最初に見つかった
     *         キーを示す)、または K のキー空間が別の大きさで宣言済みの場合。
     * @complexity `Model::CollectVarArray` に同じ。
     */
    template <class T, nacre::util::StrongIdType K>
        requires(!PartitionArrayMember<T>)
    VarArray<K, T> CollectVarArray(const nacre::util::IdVector<K, Var<T>>& vars) {
        detail::ThrowIfCompiled(compiled_, __func__);
        for (const K key : vars.GetKeys()) {
            const detail::Issuer owner = detail::Issuer::Of(vars[key].GetModelId());
            if (!owner.IsIssued() || owner.GetModelId() != model_id_) [[unlikely]] {
                detail::CheckIssuer(owner, model_id_, "配列にする表のキー " + std::to_string(key.ToIndex()) + " の変数",
                                    detail::IssuedKind::Var);
            }
        }
        DeclareKeySpace<K>(vars.size());
        return detail::ArrayIssuer::Issue<K, T>(vars, model_id_);
    }

    /**
     * @brief 定数の表を定数配列として定義する。
     *        キー空間 K を要素数で宣言するか、宣言済みの大きさと照合する。要素は `AddConst` と同じ規則で検査する。
     *        行の表を値に持つ表は、行ごとの定数配列を値に持つ入れ子の配列になる (行のキー空間も同様に宣言・照合する)。
     *        表が空なら要素 0 個の配列になり、入れ子では行のキー空間は宣言しない。内容が同じ配列は同じ識別子と実体を
     *        共有する (内容で畳めない値型を除く)。
     * @tparam V 値の型、または行の表の型。
     * @throws nacre::util::Exception コンパイル済みの場合、行の大きさが揃っていない場合、キー空間が別の大きさで
     *         宣言済みの場合、値のキーの型のキー空間が呼ぶ前に未宣言の場合 (表が空でも、配列のキー型と同じでも)、
     *         または要素の検査に通らない場合 (`AddConst` と同じ)。
     * @complexity `Model::AddConstArray` に同じ。
     */
    template <nacre::util::StrongIdType K, class V>
        requires CblsConstType<detail::TableCellT<V>>
    detail::ConstArrayOfTableT<K, V> AddConstArray(nacre::util::IdVector<K, V> table) {
        detail::ThrowIfCompiled(compiled_, __func__);
        return MakeConstArray(std::move(table));
    }

    /**
     * @brief 値を定数として定義する。内容が同じ定数は同じ識別子と実体を共有する (内容で畳めない値型を除く)。
     *        値は型で決まる次の規則で検査する。
     *        - 浮動小数 (optional を含む): 有限であること。
     *        - キーの値のスカラー (`K` / `std::optional<K>`): 値がキー空間 K の範囲内であること。
     *        - キーを要素に持つ範囲 (`Set<U>` / `Sequence<U>` など): 要素がキー空間 U の範囲内であること。
     *        値の型がキーを含むなら、値 (std::nullopt・空の範囲を含む) に依らずそのキー空間の宣言を求める。
     * @throws nacre::util::Exception コンパイル済みの場合、浮動小数 (浮動小数を要素に持つ範囲の要素を含む) の
     *         値が非有限の場合、値のキーの型のキー空間が未宣言の場合、またはキーの値か要素がキー空間の範囲外の場合。
     * @complexity `Model::AddConst` に同じ。
     */
    template <class T>
        requires CblsConstType<T>
    Const<T> AddConst(T value) {
        detail::ThrowIfCompiled(compiled_, __func__);
        CheckValue(value, detail::CheckedValueKind::Constant, {});
        InternedConstant<T> interned = constant_pool_.Intern<T>(std::move(value));
        return Const<T>(std::move(interned.value), interned.id, model_id_);
    }

    /**
     * @brief 変数配列が本モデルで発行されたものかを検証する (別モデル発行・未発行の配列の混用検出)。
     * @throws nacre::util::Exception array の発行元モデルが本モデルと一致しない場合 (別モデルで発行された配列、
     *         または既定構築した未発行の配列)。
     * @complexity O(1)。
     */
    template <nacre::util::StrongIdType K, class T>
    void CheckHandleModelId(const VarArray<K, T>& array) const {
        detail::CheckIssuer(detail::Issuer::Of(array.GetModelId()), model_id_, "変数配列", detail::IssuedKind::Array);
    }

    /**
     * @brief 定数配列が本モデルで発行されたものかを検証する (別モデル発行・未発行の配列の混用検出)。
     * @throws nacre::util::Exception array の発行元モデルが本モデルと一致しない場合 (別モデルで発行された配列、
     *         または既定構築した未発行の配列)。
     * @complexity O(1)。
     */
    template <nacre::util::StrongIdType K, class V>
    void CheckHandleModelId(const ConstArray<K, V>& array) const {
        detail::CheckIssuer(detail::Issuer::Of(array.GetModelId()), model_id_, "定数配列", detail::IssuedKind::Array);
    }

    /**
     * @brief 定数が本モデルで発行されたものかを検証する (別モデル発行・未発行の定数の混用検出)。
     * @throws nacre::util::Exception constant が既定構築した未発行の定数の場合、または別モデルで発行された場合。
     * @complexity O(1)。
     */
    template <class T>
    void CheckHandleModelId(const Const<T>& constant) const {
        detail::CheckIssuer(detail::Issuer::Of(constant.GetModelId()), model_id_, "定数", detail::IssuedKind::Const);
    }

    /**
     * @brief キー空間が本モデルで宣言されたものかを検証する (別モデル宣言・未宣言のキー空間の混用検出)。
     * @throws nacre::util::Exception key_space が既定構築した未発行のキー空間の場合、または別モデルで宣言された
     *         場合。
     * @complexity O(1)。
     */
    template <nacre::util::StrongIdType K>
    void CheckHandleModelId(const KeySpace<K>& key_space) const {
        detail::CheckIssuer(detail::Issuer::Of(key_space.GetModelId()), model_id_, "キー空間",
                            detail::IssuedKind::KeySpace);
    }

   private:
    template <class V>
    void CheckValue(const V& value, const detail::CheckedValueKind kind, const std::string_view where) const {
        detail::CheckValue(value, KeyExtentOf(), kind, where);
    }

    struct KeyExtent {
        const ModelDefinition* definition;

        template <nacre::util::StrongIdType Key>
        auto operator()(std::type_identity<Key>) const {
            return definition->GetKeySpace<Key>().size();
        }
    };

    KeyExtent KeyExtentOf() const { return KeyExtent{this}; }

    template <class T>
    Var<T> RegisterDecisionVar(T initial_value, const std::string_view name, const std::string_view where) {
        CheckValue(initial_value, detail::CheckedValueKind::DecisionInitial, where);
        return var_def_manager_.AddDecisionVar<T>(initial_value, name);
    }

    template <nacre::util::StrongIdType K, class Elem>
    static void CollectGroupShape(const nacre::util::IdVector<K, Elem>& elems, std::vector<VarId>& var_ids,
                                  std::vector<VarGroupExtent>& extents, const bool outer) {
        if (outer)
            extents.push_back(
                VarGroupExtent{.key_type_name = util::detail::TypeDisplayName<K>(), .size = elems.size()});
        bool first_row = outer;
        for (const Elem& elem : elems) {
            if constexpr (nacre::util::IsIdVectorV<Elem>) {
                CollectGroupShape(elem, var_ids, extents, first_row);
                first_row = false;
            } else {
                var_ids.push_back(elem.GetVarId());
            }
        }
    }

    template <nacre::util::StrongIdType K, class Elem>
    auto IssueAndRecordGroup(nacre::util::IdVector<K, Elem> elems, const detail::ArrayKeySpace key_space,
                             const VarGroupKind kind) {
        detail::ThrowIfCompiled(compiled_, __func__);
        std::vector<VarId> var_ids;
        std::vector<VarGroupExtent> extents;
        CollectGroupShape(elems, var_ids, extents, true);
        auto array = detail::IssueArrayWithoutGroup(*this, std::move(elems), key_space);
        if (!var_ids.empty()) var_def_manager_.RecordVarGroup(var_ids, std::move(extents), kind);
        return array;
    }

    template <class T, nacre::util::StrongIdType K>
    typename detail::DecisionVarsOfTable<K, T>::type AddDecisionVarTable(
        const nacre::util::IdVector<K, T>& initial_values, const std::string_view name,
        const std::string_view where) {
        DeclareKeySpace<K>(initial_values.size());

        typename detail::DecisionVarsOfTable<K, T>::type elements;
        elements.reserve(initial_values.size());
        for (const K key : initial_values.GetKeys()) {
            if constexpr (nacre::util::IsIdVectorV<T>) {
                elements.push_back(AddDecisionVarTable(initial_values[key], detail::ElementName(name, key),
                                                       std::string(where) + "[" + std::to_string(key.ToIndex()) + "]"));
            } else {
                elements.push_back(RegisterDecisionVar<T>(initial_values[key], detail::ElementName(name, key), where));
            }
        }
        return elements;
    }

    static std::string DescribeConstPosition(const std::string_view where) {
        return where.empty() ? std::string() : " 位置 = " + std::string(where);
    }

    template <nacre::util::StrongIdType K, class V>
    detail::ConstArrayOfTableT<K, V> MakeConstArray(nacre::util::IdVector<K, V> table) {
        detail::RequireValueKeySpace<detail::TableCellT<V>>(KeyExtentOf());
        CheckConstTable(table, {});
        return IssueConstArray(constant_pool_.Intern<nacre::util::IdVector<K, V>>(std::move(table)).value);
    }

    template <nacre::util::StrongIdType K, class V>
    void CheckConstTable(const nacre::util::IdVector<K, V>& table, const std::string_view where) {
        DeclareKeySpace<K>(table.size());
        if constexpr (nacre::util::IsIdVectorV<V>) {
            if (table.empty()) return;
            const std::size_t width = table.front().size();
            for (const V& row : table) {
                if (row.size() != width) [[unlikely]] {
                    throw nacre::util::Exception("定数配列の行の大きさが揃っていません。" +
                                                     DescribeConstPosition(where));
                }
            }
            for (const K key : table.GetKeys()) {
                CheckConstTable(table[key], std::string(where) + "[" + std::to_string(key.ToIndex()) + "]");
            }
        } else {
            for (const V& cell : table) CheckValue(cell, detail::CheckedValueKind::Constant, where);
        }
    }

    template <nacre::util::StrongIdType K, class V>
    detail::ConstArrayOfTableT<K, V> IssueConstArray(std::shared_ptr<const nacre::util::IdVector<K, V>> table) {
        InternedConstant<nacre::util::IdVector<K, V>> interned = constant_pool_.Intern(std::move(table));
        if constexpr (nacre::util::IsIdVectorV<V>) {
            using Row = detail::ConstArrayOfTableT<typename V::key_type, typename V::value_type>;
            nacre::util::IdVector<K, Row> rows;
            rows.reserve(interned.value->size());
            for (const V& row : *interned.value) {
                rows.push_back(IssueConstArray(std::shared_ptr<const V>(interned.value, &row)));
            }
            return ConstArray<K, Row>(std::make_shared<const nacre::util::IdVector<K, Row>>(std::move(rows)),
                                      std::move(interned.value), interned.id, model_id_);
        } else {
            return ConstArray<K, V>(interned.value, interned.value, interned.id, model_id_);
        }
    }

    static ModelId GenerateModelId() {
        static std::atomic<std::size_t> counter{0};
        const std::size_t index = counter++;
        if (!(index < detail::Issuer::kInternalIndex)) [[unlikely]] {
            throw nacre::util::Exception("モデルの ID を使い切りました。");
        }
        return ModelId::FromIndex(index);
    }

    std::optional<std::string> FindVarKindMismatch() const {
        for (const VarId var_id : var_def_manager_.GetInitialVars().GetKeys()) {
            const bool declared_derived = var_def_manager_.GetVarKind(var_id) == VarKind::Derived;
            const bool has_producer = node_def_manager_.HasDerivedProducer(var_id);
            if (declared_derived == has_producer) continue;

            if (declared_derived) {
                return "派生変数(" + var_def_manager_.GetName(var_id) +
                       ")に値を決める生産者がありません。不変量の登録漏れです。";
            }
            return "決定変数(" + var_def_manager_.GetName(var_id) +
                   ")に不変量が値を書いています。初期値は初期伝播で上書きされ意味を"
                   "持たないため、派生変数として宣言してください。";
        }
        return std::nullopt;
    }

    ModelId model_id_;
    const Env& env_;
    VarDefManager var_def_manager_;
    WorkDefManager work_def_manager_;
    NodeDefManager node_def_manager_;
    detail::ConstantPool constant_pool_;
    detail::IdentityRecordPool identity_record_pool_;
    std::vector<KeySpaceInfo> key_spaces_;
    std::unordered_map<nacre::util::TypeId, std::size_t> key_space_index_;
    bool compiled_ = false;

    friend class ::nacre::testing::TestAccessor;
};

}  // namespace cbls
}  // namespace nacre

#endif  // NACRE_CBLS_MODEL_DEFINITION_H
