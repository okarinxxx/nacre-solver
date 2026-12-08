#ifndef NACRE_CBLS_VAR_ARRAY_H
#define NACRE_CBLS_VAR_ARRAY_H

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/cbls/definition.h"
#include "nacre/cbls/detail/constant_pool.h"
#include "nacre/cbls/detail/invariant_key.h"
#include "nacre/cbls/expr_leaf.h"
#include "nacre/cbls/key_space.h"
#include "nacre/cbls/var.h"
#include "nacre/cbls/var_array_fwd.h"
#include "nacre/util/exception.h"
#include "nacre/util/hash.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/strong_id.h"

namespace nacre::cbls {

class ModelDefinition;

namespace detail {
struct ArrayIssuer;
struct ArrayVarsAccess;
struct ConstArrayRowsAccess;

inline constexpr std::size_t kNoOffset = static_cast<std::size_t>(-1);

struct FlatIndexTag {};
using FlatIndex = nacre::util::StrongId<FlatIndexTag>;
template <class V>
using FlatValues = nacre::util::IdVector<FlatIndex, V>;

template <class Cell>
struct RowStart {
    const Cell* base = nullptr;
};
template <>
struct RowStart<bool> {
    const std::vector<bool>* bits = nullptr;
    std::size_t offset = kNoOffset;
};

template <class Table>
struct RowCellOf {
    using type = typename Table::value_type;
};
template <nacre::util::StrongIdType K, nacre::util::StrongIdType K2, class W>
struct RowCellOf<nacre::util::IdVector<K, nacre::util::IdVector<K2, W>>>
    : RowCellOf<nacre::util::IdVector<K2, W>> {};
template <class Table>
using RowCellOfT = typename RowCellOf<Table>::type;

template <class Value>
class RowCells {
   public:
    using value_type = Value;
    using key_type = FlatIndex;

    template <class Table>
    static RowCells OfNested(std::shared_ptr<const Table> nested) {
        RowCells cells;
        cells.width_ = InnermostWidth(*nested);
        cells.CollectRows(*nested);
        cells.owner_ = std::move(nested);
        cells.KeepStartOnEmpty();
        return cells;
    }
    static RowCells OfPacked(std::shared_ptr<const FlatValues<Value>> packed, const std::size_t width,
                             const std::size_t row_count) {
        RowCells cells;
        cells.width_ = width;
        cells.rows_.reserve(row_count);
        for (std::size_t r = 0; r < row_count; ++r) {
            if constexpr (std::is_same_v<Value, bool>) {
                cells.rows_.emplace_back(&packed->vec(), r * width);
            } else {
                cells.rows_.emplace_back(packed->data() + r * width);
            }
        }
        cells.owner_ = packed;
        cells.packed_ = std::move(packed);
        cells.KeepStartOnEmpty();
        return cells;
    }
    static RowCells OfRowStarts(std::shared_ptr<const void> owner, std::vector<RowStart<Value>> rows,
                                const std::size_t width) {
        RowCells cells;
        cells.width_ = width;
        cells.rows_ = std::move(rows);
        cells.owner_ = std::move(owner);
        cells.KeepStartOnEmpty();
        return cells;
    }

    std::size_t size() const noexcept { return row_count_ * width_; }
    std::size_t RowCount() const noexcept { return row_count_; }
    std::size_t Width() const noexcept { return width_; }
    const std::shared_ptr<const void>& Owner() const noexcept { return owner_; }
    const std::shared_ptr<const FlatValues<Value>>& Packed() const noexcept { return packed_; }
    const RowStart<Value>& StartAt(const std::size_t row) const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) nacre::util::CheckInvalid(row, rows_.size());
        return rows_[row];
    }
    decltype(auto) At(const std::size_t row, const std::size_t f) const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            nacre::util::CheckInvalid(row, row_count_);
            nacre::util::CheckInvalid(f, width_);
        }
        const RowStart<Value>& start = rows_[row];
        if constexpr (std::is_same_v<Value, bool>) {
            return bool{(*start.bits)[start.offset + f]};
        } else {
            return static_cast<const Value&>(start.base[f]);
        }
    }
    template <class Fn>
    void ForEach(Fn&& fn) const {
        for (std::size_t r = 0; r < row_count_; ++r) {
            for (std::size_t f = 0; f < width_; ++f) fn(At(r, f));
        }
    }

   private:
    template <class Table>
    static std::size_t InnermostWidth(const Table& table) {
        if constexpr (nacre::util::IsIdVectorV<typename Table::value_type>) {
            return table.empty() ? 0 : InnermostWidth(table.front());
        } else {
            return table.size();
        }
    }
    template <class Table>
    void CollectRows(const Table& table) {
        if constexpr (nacre::util::IsIdVectorV<typename Table::value_type>) {
            for (const auto& sub : table) CollectRows(sub);
        } else if constexpr (std::is_same_v<Value, bool>) {
            rows_.emplace_back(&table.vec(), 0);
        } else {
            rows_.emplace_back(table.data());
        }
    }
    void KeepStartOnEmpty() {
        row_count_ = rows_.size();
        if (rows_.empty()) rows_.emplace_back();
    }

    std::shared_ptr<const void> owner_;
    std::shared_ptr<const FlatValues<Value>> packed_;
    std::vector<RowStart<Value>> rows_;
    std::size_t row_count_ = 0;
    std::size_t width_ = 0;
};

struct NoRowCells {};

enum class IssuedKind {
    Var,
    Handle,
    Array,
    Const,
    KeySpace,
    KeySet,
    Index,
};

constexpr std::string_view IssuedKindName(const IssuedKind kind) {
    switch (kind) {
        case IssuedKind::Var:
            return "変数";
        case IssuedKind::Handle:
            return "ハンドル";
        case IssuedKind::Array:
            return "配列";
        case IssuedKind::Const:
            return "定数";
        case IssuedKind::KeySpace:
            return "キー空間";
        case IssuedKind::KeySet:
            return "キー集合";
        case IssuedKind::Index:
            return "添字";
    }
    return "発行物";
}

inline void CheckIssued(const Issuer issuer, const std::string_view subject, const IssuedKind kind) {
    if (issuer.IsUnissued()) [[unlikely]] {
        throw nacre::util::Exception(std::string(subject) + " は既定構築した未発行の" +
                                         std::string(IssuedKindName(kind)) + "です (発行元モデルが未定義)。");
    }
}

inline void CheckIssuer(const Issuer issuer, const ModelId model_id, const std::string_view subject,
                        const IssuedKind kind) {
    CheckIssued(issuer, subject, kind);
    if (issuer.IsIssued() && issuer.GetModelId() != model_id) [[unlikely]] {
        throw nacre::util::Exception(std::string(subject) +
                                         " の発行元モデルが、使うモデルと一致しません (別モデルで発行した" +
                                         std::string(IssuedKindName(kind)) + "です)。");
    }
}

inline void CheckSubscriptIssuers(const Issuer index, const ModelId array_model_id,
                                  const std::string_view index_subject, const IssuedKind index_kind) {
    CheckIssued(Issuer::Of(array_model_id), "添字で引く配列", IssuedKind::Array);
    CheckIssuer(index, array_model_id, index_subject, index_kind);
}

template <class A, class... Keys, class X>
auto Subscript(const A& array, const std::tuple<Keys...>& keys, const X& key);
}  // namespace detail

/**
 * @brief キー空間 K の全キーを走る添字。`Model::Each<K>()` が発行し、`x[t]` で配列 x の要素ごとの式を作る。
 * @invariant 発行元モデルで宣言済みのキー空間を指す。
 */
template <nacre::util::StrongIdType K>
class Each {
   public:
    using key_type = K;

    Each() = delete;

    [[nodiscard]] const KeySpace<K>& GetKeySpace() const noexcept { return key_space_; }

    [[nodiscard]] std::size_t size() const noexcept { return key_space_.size(); }

    [[nodiscard]] ModelId GetModelId() const noexcept { return key_space_.GetModelId(); }

    friend bool operator==(const Each&, const Each&) noexcept = default;

   private:
    explicit Each(const KeySpace<K>& key_space) noexcept : key_space_(key_space) {}

    friend class ModelDefinition;

    KeySpace<K> key_space_;
};

/**
 * @brief キー空間 K の全キーに変数を 1 つずつ持つ変数配列。モデルの定義 API とライブラリの出力が発行し、中身は
 *        変更できない。
 * @tparam T 変数の値型、または入れ子の内側の変数配列型。
 * @invariant 発行済みの配列は、要素数がキー空間 K の大きさに等しく、全要素が発行元モデルの変数を指す。
 *            既定構築した配列は未発行 (発行元モデルが未定義) で、モデルの API に渡すと送出する。
 */
template <nacre::util::StrongIdType K, class T>
class VarArray {
   public:
    using key_type = K;
    using element_type = detail::VarArrayElementT<T>;
    using storage_type = nacre::util::IdVector<K, element_type>;
    using const_iterator = typename storage_type::const_iterator;

    VarArray() : vars_(EmptyStorage()) {}

    [[nodiscard]] std::size_t size() const noexcept { return vars_->size(); }

    [[nodiscard]] bool empty() const noexcept { return vars_->empty(); }

    [[nodiscard]] nacre::util::KeyRange<K> GetKeys() const noexcept { return vars_->GetKeys(); }

    /**
     * @brief キーの要素を返す。モデルの登録のコードがリテラルのキーで引く口 (`x[Loc(3)]`) で、`at` と同じく範囲を
     *        Release でも検査する。
     * @throws nacre::util::Exception `key` が範囲外の場合。
     */
    [[nodiscard]] const element_type& operator[](const K key) const { return vars_->at(key); }

    /**
     * @brief 添字で引き、キーごとに評価される要素ごとの式の葉を返す。
     * @return 平坦な配列なら変数配列の葉、入れ子なら外側を引いた仮置きで、残りの軸を続けて引く (`m[t][assign[t]]`)。
     * @throws nacre::util::Exception 添字と配列の発行元モデルが違う場合 (配列が未発行の場合を含む)。
     * @throws nacre::util::Exception (仮置きを続けて引いたとき) 残りの軸を引く生のキーが範囲外の場合。Release でも
     *         検査する。
     * @complexity 平坦な配列は要素数に線形、入れ子は O(1)。
     */
    [[nodiscard]] auto operator[](const Each<K>& index) const {
        if constexpr (detail::IsVarArrayV<element_type>) {
            return detail::Subscript(*this, std::tuple<>{}, index);
        } else {
            detail::CheckSubscriptIssuers(detail::Issuer::Of(index.GetModelId()), model_id_, "添字",
                                          detail::IssuedKind::Index);
            return detail::MakeVarArrayLeaf(*vars_);
        }
    }

    /**
     * @brief 動的なキーで引く (`w[k]` / `w[assign[t]]`)。値は写さず、選ばれた要素を読む記述子を返す。
     * @return キー変数 (`Var<K>` / `Var<std::optional<K>>`) で引くと単一の要素を読むスカラーの葉、キーの添字付きの
     *         式で引くと要素ごとの式の葉 (選択の葉)。入れ子の配列は外側を引いた仮置きで、残りの軸を続けて引く
     *         (`dist[from[t]][to[t]]`)。1 軸残した仮置きは `Select` の表になる。
     * @pre キーがキー集合 (`Var<Set<K>>` など) でないこと (キー集合の要素は `Select` で選ぶ)。
     * @pre 値の配列のキーがスカラーの式でないこと (`ToVar` で変数にしてから引く)。容器の配列は最後の軸をスカラーの式で
     *      引ける (`xs[w[k]]`)。
     * @note 入れ子の配列を引く各軸のキーは、単一のキー (定数・キー変数) なら全要素へ配り、キーの添字付きの式と添字なら
     *       要素 k で揃える (`rows[t][assign[t]]` の要素 k は `rows[k][assign[k]]`)。前の軸のキーのいずれかが nullopt
     *       なら要素の値も nullopt。
     * @throws nacre::util::Exception 定数のキー (`Const<K>`・定数配列の葉) と配列の発行元モデルが違う場合
     *         (どちらかが未発行の場合を含む)、平坦な配列が未発行の場合。
     * @complexity 構築 O(1)。表の要素は写さない。キーの添字付きの式は写すので、その配列の葉の要素数に線形。
     */
    template <class X>
        requires(!std::same_as<std::remove_cvref_t<X>, K> && !detail::IsEachV<X>)
    [[nodiscard]] auto operator[](const X& key) const {
        if constexpr (detail::IsConstV<X>) {
            detail::CheckSubscriptIssuers(detail::Issuer::Of(key.GetModelId()), model_id_, "定数のキー",
                                          detail::IssuedKind::Const);
            return (*this)[key.Value()];
        } else {
            return detail::Subscript(*this, std::tuple<>{}, key);
        }
    }

    /**
     * @brief キーの要素を範囲検査付きで返す。
     * @throws nacre::util::Exception `key` が範囲外の場合。
     */
    [[nodiscard]] const element_type& at(const K key) const { return vars_->at(key); }

    /**
     * @brief 先頭の要素を返す。
     * @pre 空でないこと (Debug ビルドで検査)。
     */
    [[nodiscard]] const element_type& front() const noexcept(!nacre::kIsDebug) { return vars_->front(); }

    [[nodiscard]] const_iterator begin() const noexcept { return vars_->begin(); }

    [[nodiscard]] const_iterator end() const noexcept { return vars_->end(); }

    [[nodiscard]] ModelId GetModelId() const noexcept { return model_id_; }

    friend bool operator==(const VarArray& lhs, const VarArray& rhs) noexcept {
        if (lhs.model_id_ != rhs.model_id_) return false;
        if (lhs.vars_ == rhs.vars_) return true;
        return SameElements(*lhs.vars_, *rhs.vars_);
    }

   private:
    VarArray(std::shared_ptr<const storage_type> vars, const ModelId model_id)
        : vars_(std::move(vars)), model_id_(model_id) {}

    static const std::shared_ptr<const storage_type>& EmptyStorage() {
        static const std::shared_ptr<const storage_type> empty = std::make_shared<const storage_type>();
        return empty;
    }

    static bool SameElements(const storage_type& lhs, const storage_type& rhs) noexcept {
        if (lhs.size() != rhs.size()) return false;
        for (const K key : lhs.GetKeys()) {
            if constexpr (detail::IsVarArrayV<element_type>) {
                if (!(lhs[key] == rhs[key])) return false;
            } else {
                if (lhs[key].GetVarId() != rhs[key].GetVarId()) return false;
            }
        }
        return true;
    }

    friend struct detail::ArrayIssuer;
    friend struct detail::ArrayVarsAccess;

    std::shared_ptr<const storage_type> vars_;
    ModelId model_id_ = ModelId::Undefined();
};

/**
 * @brief キー空間 K の全キーに定数を 1 つずつ持つ定数配列。変数配列 `VarArray<K, T>` に対応する定数の側の型で、
 *        添字 `c[t]` で要素ごとの式の葉を作る。
 * @note モデルの定義 API が発行する。内容が同じ配列は名前が違っても同じ識別子と実体を共有する (内容で畳めない値型を
 *       除く)。
 * @tparam V 定数の値型、または入れ子の内側の定数配列型。
 * @invariant 発行済みの配列は、要素数がキー空間 K の大きさに等しく、識別子は発行元モデルの定数プールで有効。
 *            既定構築した配列は未発行 (発行元モデルと識別子が未定義) で、モデルの API に渡すと送出する。
 */
template <nacre::util::StrongIdType K, class V>
class ConstArray {
   public:
    using key_type = K;
    using element_type = V;
    using storage_type = nacre::util::IdVector<K, V>;
    /** @brief 定義時に intern した表 (入れ子は行の表の入れ子) */
    using table_type = detail::RawTableT<ConstArray>;
    using const_iterator = typename storage_type::const_iterator;
    using const_reference = typename storage_type::const_reference;

    ConstArray() : values_(EmptyStorage()), table_(EmptyTable()) {}

    [[nodiscard]] std::size_t size() const noexcept { return values_->size(); }

    [[nodiscard]] bool empty() const noexcept { return values_->empty(); }

    [[nodiscard]] nacre::util::KeyRange<K> GetKeys() const noexcept { return values_->GetKeys(); }

    /**
     * @brief キーの要素を返す。モデルの登録のコードがリテラルのキーで引く口 (`w[Loc(3)]`) で、`at` と同じく範囲を
     *        Release でも検査する。
     * @throws nacre::util::Exception `key` が範囲外の場合。
     * @note 探索のループで毎回引く経路 (利用者の関数が捕捉した表) は、範囲の検査を Debug に限る `Values()[key]` で
     *       引く。
     */
    [[nodiscard]] const_reference operator[](const K key) const { return values_->at(key); }

    /**
     * @brief 添字で引き、キーごとに評価される要素ごとの式の葉を返す。
     * @return 平坦な配列なら定数配列の葉、入れ子なら外側を引いた仮置きで、残りの軸を続けて引く
     *         (`rows[t][assign[t]]`)。
     * @throws nacre::util::Exception 添字と配列の発行元モデルが違う場合 (配列が未発行の場合を含む)。
     * @throws nacre::util::Exception (仮置きを続けて引いたとき) 残りの軸を引く生のキーが範囲外の場合。Release でも
     *         検査する。
     * @complexity O(1)。
     */
    [[nodiscard]] auto operator[](const Each<K>& index) const {
        if constexpr (detail::IsConstArrayV<element_type>) {
            return detail::Subscript(*this, std::tuple<>{}, index);
        } else {
            detail::CheckSubscriptIssuers(detail::Issuer::Of(index.GetModelId()), model_id_, "添字",
                                          detail::IssuedKind::Index);
            return detail::MakeConstArrayLeaf(values_, id_, detail::Issuer::Of(model_id_));
        }
    }

    /**
     * @brief 動的なキーで引く (`w[k]` / `w[assign[t]]`)。値は写さず、選ばれた要素を読む記述子を返す。
     * @return キー変数 (`Var<K>` / `Var<std::optional<K>>`) で引くと単一の要素を読むスカラーの葉、キーの添字付きの
     *         式で引くと要素ごとの式の葉 (選択の葉)。入れ子の配列は外側を引いた仮置きで、残りの軸を続けて引く
     *         (`dist[from[t]][to[t]]`)。1 軸残した仮置きは `Select` の表になる。
     * @pre キーがキー集合 (`Var<Set<K>>` など) でないこと (キー集合の要素は `Select` で選ぶ)。
     * @pre 値の配列のキーがスカラーの式でないこと (`ToVar` で変数にしてから引く)。容器の配列は最後の軸をスカラーの式で
     *      引ける (`xs[w[k]]`)。
     * @note 入れ子の配列を引く各軸のキーは、単一のキー (定数・キー変数) なら全要素へ配り、キーの添字付きの式と添字なら
     *       要素 k で揃える (`rows[t][assign[t]]` の要素 k は `rows[k][assign[k]]`)。前の軸のキーのいずれかが nullopt
     *       なら要素の値も nullopt。
     * @throws nacre::util::Exception 定数のキー (`Const<K>`・定数配列の葉) と配列の発行元モデルが違う場合
     *         (どちらかが未発行の場合を含む)、平坦な配列が未発行の場合。
     * @complexity 構築 O(1)。キーの添字付きの式は写すので、その配列の葉の要素数に線形。入れ子の配列の最後の軸を
     *   引く記述子は、値も行の先頭の列も写さずに発行時の実体を共有する
     *   (行の先頭の列は `Model::AddConstArray` が配列ごとに 1 度作る)。ただし最後の軸を単一のキーで
     *   引き、前の軸をキーの添字付きの式か添字で引く形 (`dist[from[t]][c]`) は、添字で引く軸を最内へ並べ替えた写しを
     *   O(表の要素の総数) で作り、定数のプールに写しが 1 部 (表の要素の総数 × 値の大きさ。内容の同じ写しは 1 部に畳む)
     *   常駐する。
     */
    template <class X>
        requires(!std::same_as<std::remove_cvref_t<X>, K> && !detail::IsEachV<X>)
    [[nodiscard]] auto operator[](const X& key) const {
        if constexpr (detail::IsConstV<X>) {
            detail::CheckSubscriptIssuers(detail::Issuer::Of(key.GetModelId()), model_id_, "定数のキー",
                                          detail::IssuedKind::Const);
            return (*this)[key.Value()];
        } else {
            return detail::Subscript(*this, std::tuple<>{}, key);
        }
    }

    /**
     * @brief キーの要素を範囲検査付きで返す。
     * @throws nacre::util::Exception `key` が範囲外の場合。
     */
    [[nodiscard]] const_reference at(const K key) const { return values_->at(key); }

    /**
     * @brief 先頭の要素を返す。
     * @pre 空でないこと (Debug ビルドで検査)。
     */
    [[nodiscard]] const_reference front() const noexcept(!nacre::kIsDebug) { return values_->front(); }

    [[nodiscard]] const_iterator begin() const noexcept { return values_->begin(); }

    [[nodiscard]] const_iterator end() const noexcept { return values_->end(); }

    [[nodiscard]] const storage_type& Values() const noexcept { return *values_; }

    /**
     * @brief 要素の列の共有実体を返す。
     * @return 発行元モデルの定数プールが持つ実体 (入れ子の配列では行の配列の列)。
     */
    [[nodiscard]] const std::shared_ptr<const storage_type>& SharedValues() const noexcept { return values_; }

    /**
     * @brief 定義時に intern した表の実体を返す。
     * @return 発行元モデルの定数プールが持つ実体 (平坦な配列は要素の列、入れ子の配列は行の表の入れ子。識別子は
     *         `GetConstantId()`)。
     */
    [[nodiscard]] const std::shared_ptr<const table_type>& SharedTable() const noexcept { return table_; }

    [[nodiscard]] ConstantId GetConstantId() const noexcept { return id_; }

    [[nodiscard]] ModelId GetModelId() const noexcept { return model_id_; }

    friend bool operator==(const ConstArray& lhs, const ConstArray& rhs) noexcept {
        return lhs.model_id_ == rhs.model_id_ && lhs.id_ == rhs.id_;
    }

   private:
    static constexpr bool kNested = detail::IsConstArrayV<V>;
    using row_cell_type = detail::RowCellOfT<table_type>;
    using row_cells_type =
        std::conditional_t<kNested, std::shared_ptr<const detail::RowCells<row_cell_type>>, detail::NoRowCells>;

    ConstArray(std::shared_ptr<const storage_type> values, std::shared_ptr<const table_type> table, const ConstantId id,
               const ModelId model_id)
        : values_(std::move(values)),
          table_(std::move(table)),
          rows_(MakeRowCells(table_)),
          id_(id),
          model_id_(model_id) {}

    static row_cells_type MakeRowCells(const std::shared_ptr<const table_type>& table) {
        if constexpr (kNested) {
            return std::make_shared<const detail::RowCells<row_cell_type>>(
                detail::RowCells<row_cell_type>::OfNested(table));
        } else {
            return {};
        }
    }

    static const std::shared_ptr<const storage_type>& EmptyStorage() {
        static const std::shared_ptr<const storage_type> empty = std::make_shared<const storage_type>();
        return empty;
    }

    static const std::shared_ptr<const table_type>& EmptyTable() {
        static const std::shared_ptr<const table_type> empty = std::make_shared<const table_type>();
        return empty;
    }

    friend class ModelDefinition;
    friend struct detail::ConstArrayRowsAccess;

    std::shared_ptr<const storage_type> values_;
    std::shared_ptr<const table_type> table_;
#if defined(_MSC_VER)
    [[msvc::no_unique_address]] row_cells_type rows_;
#else
    [[no_unique_address]] row_cells_type rows_;
#endif
    ConstantId id_ = ConstantId::Undefined();
    ModelId model_id_ = ModelId::Undefined();
};

/**
 * @brief モデルに定義した定数 (値 1 つ)。変数 `Var<T>` に対応する定数の側の型で、ヘルパーと Move 規則に定数として渡す。
 * @note モデルの定義 API が発行する。内容が同じ定数は名前が違っても同じ識別子と実体を共有する (内容で畳めない値型を
 *       除く)。式の葉・`In` の入力・配列の添字などの位置では、値を固定した `Var<T>` と同じに読まれる。
 * @invariant 発行済みの定数は値を持ち、識別子は発行元モデルの定数プールで有効。既定構築した定数は未発行
 *            (発行元モデルと識別子が未定義) で、モデルの API に渡すか式の構築に置くと全ての構成で送出する。
 */
template <class T>
class Const {
   public:
    using value_type = T;

    Const() = default;

    /**
     * @brief 値を返す。
     * @throws nacre::util::Exception 未発行の定数の場合。
     */
    [[nodiscard]] const T& Value() const {
        if (!value_) [[unlikely]] {
            throw nacre::util::Exception("既定構築した未発行の定数の値は読めません。");
        }
        return *value_;
    }

    /**
     * @brief 値の共有実体を返す。
     * @return 発行元モデルの定数プールが持つ実体。未発行なら空。
     */
    [[nodiscard]] const std::shared_ptr<const T>& SharedValue() const noexcept { return value_; }

    [[nodiscard]] ConstantId GetConstantId() const noexcept { return id_; }

    [[nodiscard]] ModelId GetModelId() const noexcept { return model_id_; }

    friend bool operator==(const Const& lhs, const Const& rhs) noexcept {
        return lhs.model_id_ == rhs.model_id_ && lhs.id_ == rhs.id_;
    }

   private:
    Const(std::shared_ptr<const T> value, const ConstantId id, const ModelId model_id) noexcept
        : value_(std::move(value)), id_(id), model_id_(model_id) {}

    friend class ModelDefinition;

    std::shared_ptr<const T> value_;
    ConstantId id_ = ConstantId::Undefined();
    ModelId model_id_ = ModelId::Undefined();
};

template <class A>
concept ArrayOperand =
    (detail::IsVarArrayV<A> && !detail::IsVarArrayV<typename std::remove_cvref_t<A>::element_type>) ||
    (detail::IsConstArrayV<A> && !detail::IsConstArrayV<typename std::remove_cvref_t<A>::element_type>);

namespace detail {
template <nacre::util::StrongIdType K, class V>
struct VarArrayOfTable {
    using inner = V;
    using type = VarArray<K, inner>;
};
template <nacre::util::StrongIdType K, nacre::util::StrongIdType K2, class W>
struct VarArrayOfTable<K, nacre::util::IdVector<K2, W>> {
    using inner = typename VarArrayOfTable<K2, W>::type;
    using type = VarArray<K, inner>;
};
template <nacre::util::StrongIdType K, class V>
using VarArrayOfTableT = typename VarArrayOfTable<K, V>::type;

template <nacre::util::StrongIdType K, class V>
struct ConstArrayOfTable {
    using type = ConstArray<K, V>;
};
template <nacre::util::StrongIdType K, nacre::util::StrongIdType K2, class W>
struct ConstArrayOfTable<K, nacre::util::IdVector<K2, W>> {
    using type = ConstArray<K, typename ConstArrayOfTable<K2, W>::type>;
};
template <nacre::util::StrongIdType K, class V>
using ConstArrayOfTableT = typename ConstArrayOfTable<K, V>::type;

template <class T>
struct ConstOfImpl {
    using type = Const<T>;
};
template <nacre::util::StrongIdType K, class V>
struct ConstOfImpl<nacre::util::IdVector<K, V>> {
    using type = ConstArrayOfTableT<K, V>;
};

template <class ModelT, nacre::util::StrongIdType K, class V>
InternedConstant<RawTableT<ConstArray<K, V>>> InternedTable(const ModelT& model, const ConstArray<K, V>& array) {
    CheckIssuer(Issuer::Of(array.GetModelId()), model.GetModelId(), "表にする定数配列", detail::IssuedKind::Array);
    return {array.SharedTable(), array.GetConstantId()};
}

template <class A>
struct ArrayRank : std::integral_constant<std::size_t, 1> {};
template <nacre::util::StrongIdType K, class T>
    requires IsVarArrayV<T>
struct ArrayRank<VarArray<K, T>> : std::integral_constant<std::size_t, 1 + ArrayRank<T>::value> {};
template <nacre::util::StrongIdType K, class V>
    requires IsConstArrayV<V>
struct ArrayRank<ConstArray<K, V>> : std::integral_constant<std::size_t, 1 + ArrayRank<V>::value> {};
template <class A>
inline constexpr std::size_t kArrayRankV = ArrayRank<A>::value;

template <class A, std::size_t I>
struct AxisKey : AxisKey<typename A::element_type, I - 1> {};
template <class A>
struct AxisKey<A, 0> {
    using type = typename A::key_type;
};
template <class A, std::size_t I>
using AxisKeyT = typename AxisKey<A, I>::type;

template <class X>
struct EachKeyOf {
    using type = void;
};
template <nacre::util::StrongIdType K>
struct EachKeyOf<Each<K>> {
    using type = K;
};

template <class... Keys>
struct SubscriptKeyOf {
    using type = void;
    static constexpr bool kSingle = true;
};
template <class Key, class... Rest>
struct SubscriptKeyOf<Key, Rest...> {
    using Self = typename EachKeyOf<std::remove_cvref_t<Key>>::type;
    using Other = typename SubscriptKeyOf<Rest...>::type;
    static constexpr bool kSingle = SubscriptKeyOf<Rest...>::kSingle &&
                                    (std::is_void_v<Self> || std::is_void_v<Other> || std::is_same_v<Self, Other>);
    using type = std::conditional_t<std::is_void_v<Self>, Other, Self>;
};

template <class A, class... Keys>
struct ArrayLookup {
    A array;
    std::tuple<Keys...> keys;
    using key_type = AxisKeyT<A, sizeof...(Keys)>;
    static constexpr std::size_t kRemaining = kArrayRankV<A> - sizeof...(Keys);

    template <class X>
        requires(!IsEachV<X> || (std::same_as<typename X::key_type, key_type> && SubscriptKeyOf<Keys..., X>::kSingle))
    [[nodiscard]] auto operator[](const X& key) const {
        return Subscript(array, keys, key);
    }
};

template <class... Keys>
inline constexpr bool kAllStaticKeysV =
    ((IsEachV<Keys> || nacre::util::StrongIdType<std::remove_cvref_t<Keys>>) && ...);

template <class A, class X, nacre::util::StrongIdType K2>
decltype(auto) StaticAxisCell(const A& array, const X& key, const K2 k) {
    if constexpr (IsEachV<X>) {
        return array[k];
    } else {
        return array.at(key);
    }
}

template <std::size_t I, class A, class Tuple, nacre::util::StrongIdType K2>
decltype(auto) StaticCellAt(const A& array, const Tuple& keys, const K2 k) {
    if constexpr (I + 1 == std::tuple_size_v<Tuple>) {
        return StaticAxisCell(array, std::get<I>(keys), k);
    } else {
        return StaticCellAt<I + 1>(StaticAxisCell(array, std::get<I>(keys), k), keys, k);
    }
}

template <std::size_t I = 0, class Tuple>
std::size_t IndexSizeOf(const Tuple& keys) {
    if constexpr (IsEachV<std::tuple_element_t<I, Tuple>>) {
        return std::get<I>(keys).size();
    } else {
        return IndexSizeOf<I + 1>(keys);
    }
}

template <class A, class... Keys>
auto GatherLeaf(const A& array, const std::tuple<Keys...>& keys) {
    using K2 = typename SubscriptKeyOf<Keys...>::type;
    using Cell = std::remove_cvref_t<decltype(StaticCellAt<0>(array, keys, std::declval<K2>()))>;
    const std::size_t n = IndexSizeOf(keys);
    nacre::util::IdVector<K2, Cell> cells;
    cells.reserve(n);
    for (const K2 k : nacre::util::KeyRange<K2>(n)) {
        cells.push_back(StaticCellAt<0>(array, keys, k));
    }
    if constexpr (IsVarArrayV<A>) {
        return MakeVarArrayLeaf(std::move(cells));
    } else {
        return MakeConstArrayLeaf(std::make_shared<const nacre::util::IdVector<K2, Cell>>(std::move(cells)),
                                  ConstantId::Undefined(), Issuer::Of(array.GetModelId()));
    }
}

template <class A, class... Keys>
auto LookupArray(const A& array, const std::tuple<Keys...>& keys);

template <class A, class... Keys, class X>
auto Subscript(const A& array, const std::tuple<Keys...>& keys, const X& key) {
    if constexpr (IsConstV<X>) {
        CheckSubscriptIssuers(Issuer::Of(key.GetModelId()), array.GetModelId(), "定数のキー",
                              detail::IssuedKind::Const);
        return Subscript(array, keys, key.Value());
    } else {
        constexpr bool kRawKeyMatches =
            !nacre::util::StrongIdType<X> || std::same_as<X, AxisKeyT<A, sizeof...(Keys)>>;
        static_assert(kRawKeyMatches, "定数のキーの型が配列の軸のキー型と一致しません。");
        if constexpr (kRawKeyMatches) {
            if constexpr (IsEachV<X>) {
                CheckSubscriptIssuers(Issuer::Of(key.GetModelId()), array.GetModelId(), "添字",
                                      detail::IssuedKind::Index);
            } else if constexpr (IsConstArrayLeafV<X>) {
                CheckSubscriptIssuers(LeafIssuerOf(key), array.GetModelId(), "定数のキーの配列",
                                      detail::IssuedKind::Array);
            }
            auto next = std::tuple_cat(keys, std::tuple<X>{key});
            if constexpr (sizeof...(Keys) + 1 < kArrayRankV<A>) {
                return ArrayLookup<A, Keys..., X>{array, std::move(next)};
            } else if constexpr (kAllStaticKeysV<Keys..., X>) {
                return GatherLeaf(array, next);
            } else {
                return LookupArray(array, next);
            }
        }
    }
}

struct ArrayIssuer {
    template <nacre::util::StrongIdType K, class T>
    static VarArray<K, T> Issue(nacre::util::IdVector<K, VarArrayElementT<T>> vars, const ModelId model_id) {
        return VarArray<K, T>(
            std::make_shared<const nacre::util::IdVector<K, VarArrayElementT<T>>>(std::move(vars)), model_id);
    }
};

struct ArrayVarsAccess {
    template <nacre::util::StrongIdType K, class T>
    static const nacre::util::IdVector<K, VarArrayElementT<T>>& Vars(const VarArray<K, T>& array) noexcept {
        return *array.vars_;
    }
};

template <nacre::util::StrongIdType K, class T>
const nacre::util::IdVector<K, VarArrayElementT<T>>& VarsOf(const VarArray<K, T>& array) noexcept {
    return ArrayVarsAccess::Vars(array);
}

struct ConstArrayRowsAccess {
    template <nacre::util::StrongIdType K, class V>
        requires IsConstArrayV<V>
    static const auto& Rows(const ConstArray<K, V>& array) noexcept {
        return array.rows_;
    }
};

template <nacre::util::StrongIdType K, class V>
    requires IsConstArrayV<V>
const auto& RowCellsOf(const ConstArray<K, V>& array) noexcept {
    return ConstArrayRowsAccess::Rows(array);
}

enum class ArrayKeySpace {
    Declare,
    LeaveOuterUndeclared,
};

template <class ModelT, nacre::util::StrongIdType K, class Elem>
auto IssueArrayWithoutGroup(ModelT& model, nacre::util::IdVector<K, Elem> elems, const ArrayKeySpace key_space) {
    if constexpr (nacre::util::IsIdVectorV<Elem>) {
        using Row = decltype(IssueArrayWithoutGroup(model, std::declval<Elem>(), ArrayKeySpace::Declare));
        nacre::util::IdVector<K, Row> issued;
        issued.reserve(elems.size());
        for (auto& row : elems) {
            issued.push_back(IssueArrayWithoutGroup(model, std::move(row), ArrayKeySpace::Declare));
        }
        if (key_space == ArrayKeySpace::Declare) model.template DeclareKeySpace<K>(issued.size());
        return ArrayIssuer::Issue<K, Row>(std::move(issued), model.GetModelId());
    } else {
        if (key_space == ArrayKeySpace::Declare) model.template DeclareKeySpace<K>(elems.size());
        return ArrayIssuer::Issue<K, VarValueT<Elem>>(std::move(elems), model.GetModelId());
    }
}

struct VarGroupEntry {
    template <class ModelT, nacre::util::StrongIdType K, class Elem>
    static auto IssueNewArrayGroup(ModelT& model, nacre::util::IdVector<K, Elem> elems,
                                   const ArrayKeySpace key_space) {
        model.DiscardCompiledModel(__func__);
        return model.model_definition_.IssueNewArrayGroup(std::move(elems), key_space);
    }

    template <class ModelT, nacre::util::StrongIdType CellKeyT, class Elem>
    static auto IssueNewCellGroup(ModelT& model, nacre::util::IdVector<CellKeyT, Elem> elems) {
        model.DiscardCompiledModel(__func__);
        return model.model_definition_.IssueNewCellGroup(std::move(elems));
    }
};

template <class ModelT, nacre::util::StrongIdType K, class Elem>
auto IssueOutputArray(ModelT& model, nacre::util::IdVector<K, Elem> elems) {
    return VarGroupEntry::IssueNewArrayGroup(model, std::move(elems), ArrayKeySpace::Declare);
}

template <class ModelT, nacre::util::StrongIdType K, class T>
VarArray<K, T> IssueOutputArray(ModelT&, VarArray<K, T> array) noexcept {
    return array;
}

template <nacre::util::StrongIdType K, class V>
ConstArrayLeaf<K, V> ConstLeafOf(nacre::util::IdVector<K, V> values) {
    return MakeConstArrayLeaf(std::make_shared<const nacre::util::IdVector<K, V>>(std::move(values)),
                              ConstantId::Undefined(), Issuer::Internal());
}

}  // namespace detail

/**
 * @brief 定数の構造体の生の版でメンバの型をそのまま置く別名 (`Model::AddConsts` の入力 `D<RawOf>`)。
 */
template <class T>
using RawOf = T;

/**
 * @brief 定数の構造体の定数の版でメンバの型を定数へ写す別名 (`Model::AddConsts` の出力 `D<ConstOf>`)。表
 *        `IdVector<K, V>` は `Model::AddConstArray` の戻り値の型 (行の表を値に持つ表は入れ子の定数配列)、それ以外の
 *        型 T は `Const<T>` になる。
 */
template <class T>
using ConstOf = typename detail::ConstOfImpl<T>::type;

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_VAR_ARRAY_H
