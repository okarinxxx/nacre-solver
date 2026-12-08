#ifndef RADEN_CBLS_VAR_IMPL_H
#define RADEN_CBLS_VAR_IMPL_H

#include <algorithm>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <memory_resource>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include "raden/cbls/detail/recorded_operation_bytes.h"
#include "raden/definition.h"
#include "raden/util/display_format.h"
#include "raden/util/exception.h"
#include "raden/util/hash.h"
#include "raden/util/near_equal.h"
#include "raden/util/stream_operators.h"
#include "raden/util/strong_id.h"
#include "raden/util/type_id.h"

namespace raden::cbls {

class VarImplBase;

struct VarTag {};
using VarId = raden::util::StrongId<VarTag>;

namespace detail {
inline std::string VarIdToken(const VarId var_id) { return "v" + std::to_string(var_id.ToIndex()); }

template <raden::StreamPrintable T>
std::string FormatVarValue(const T& value) {
    std::ostringstream oss;
    oss.precision(std::numeric_limits<double>::digits10);
    raden::PrintTo(oss, value);
    return oss.str();
}

template <class Impl>
constexpr std::size_t ArenaAlignmentOf() noexcept {
    constexpr std::size_t kCacheLine = 64;
    if constexpr (sizeof(Impl) <= kCacheLine) {
        return std::max(std::bit_ceil(sizeof(Impl)), alignof(Impl));
    } else {
        return alignof(Impl);
    }
}

class KeySpaceSizeQuery {
   public:
    virtual std::optional<std::size_t> Find(raden::util::TypeId key_type) const = 0;

   protected:
    KeySpaceSizeQuery() = default;
    KeySpaceSizeQuery(const KeySpaceSizeQuery&) = default;
    KeySpaceSizeQuery(KeySpaceSizeQuery&&) = default;
    KeySpaceSizeQuery& operator=(const KeySpaceSizeQuery&) = default;
    KeySpaceSizeQuery& operator=(KeySpaceSizeQuery&&) = default;
    ~KeySpaceSizeQuery() = default;
};

template <class T>
inline constexpr bool kHasElemBound = false;
}  // namespace detail

/**
 * @brief すべての変数実装の型消去基底クラス。
 */
class VarImplBase {
   public:
    VarImplBase(const VarImplBase&) = default;
    VarImplBase(VarImplBase&&) = default;
    VarImplBase& operator=(const VarImplBase&) = default;
    VarImplBase& operator=(VarImplBase&&) = default;
    virtual ~VarImplBase() = default;

    virtual raden::util::TypeId GetTypeId() const noexcept = 0;

    /** @brief Save の後、Commit / Rollback されていなければ (backup があれば) true を返す。 */
    bool IsSaved() const noexcept { return saved_; }

    /**
     * @brief 現在値を backup として保存する。Commit / Rollback で破棄される。
     * @post IsSaved() が true になる (既存 backup は上書きされる)。
     */
    virtual void Save() = 0;
    /**
     * @brief 現在値を確定し、backup を破棄する。
     * @post IsSaved() が false になる。現在値は変化しない。
     */
    virtual void Commit() = 0;
    /**
     * @brief 現在値を backup に戻し、backup を破棄する。
     * @post IsSaved() が false になる。backup があれば現在値は Save 時の値に戻る。
     */
    virtual void Rollback() = 0;

    /** @brief 変数値のクローンを作成する。backup はコピーされない。 */
    virtual std::unique_ptr<VarImplBase> CloneValue() const = 0;
    /**
     * @brief 変数値のクローンをアリーナ上に作成する。backup はコピーされない。
     * @param key_spaces 値がキーを要素に持つ集合か順序の容器なら、クローンを宣言済みのキー空間の大きさの上で構築する
     *        (集合は Debug の要素の上限、順序の容器は要素の上限)。キー空間が未宣言なら値を代入で写す (集合は
     *        上限を持たず、順序の容器は値の上限を写す)。
     * @post 送出したときは、アリーナに構築したクローンを破棄してから送出する (アリーナの領域は返さない)。
     * @throws raden::util::Exception キー空間の大きさが容器の扱える上限を超える場合、または値がキー空間の外の
     *         要素を持つ場合 (Debug 限定)。
     */
    virtual VarImplBase* CloneValueToArena(std::pmr::memory_resource& arena,
                                           const detail::KeySpaceSizeQuery& key_spaces) const = 0;

    virtual void CopyValueFrom(const VarImplBase* src) = 0;

    virtual std::string ToString() const = 0;
    /**
     * @brief 独立に計算した別の変数と、値が丸め誤差を除いて等しいかを判定する。
     * @return 同じ値型で、値が `raden::util::NearEqual` で等しければ true。null・値型の不一致は false。
     * @throws raden::util::Exception 比べた浮動小数に非有限値 (NaN / ±Inf) がある場合。
     */
    virtual bool NearEqualValue(const VarImplBase* other) const = 0;

    /**
     * @brief 試行の書き込みが正味の変化を残しているか。書かれても値が試行開始時へ戻った変数と、参照を取られただけで
     *        操作されていない変数は false。ただし変化を判定できない型 (比較できない値型・操作の記録に対応しない
     *        容器) は、Save 済みなら true。
     */
    virtual bool HasTrialChange() const = 0;

    /**
     * @brief 試行の操作を、記録のバイト列の末尾へ追記する。記録は同じ値型の変数の `ReplayOperationRecord` だけが
     *        読める。
     * @param hashes_out 非 nullptr なら、記録した操作の順方向と逆遷移のハッシュ値 (変数 ID を含まない) を入れる。
     * @return 正味の変化 (HasTrialChange) があり 1 バイト以上を追記したら true。無ければ何もせず false。
     * @throws raden::util::Exception 近傍操作非対応の型の場合 (型によっては正味の変化があるときだけ)。
     * @note 追記先の容量が足りるあいだはアロケーションを伴わない。
     */
    virtual bool AppendOperationRecord(detail::RecordedOperationBytes& out,
                                       detail::OperationHashes* hashes_out) const = 0;

    /**
     * @brief 記録した操作を変数に再現する。
     * @param record 同じ値型の変数の `AppendOperationRecord` が追記した 1 件分のバイト列。
     * @pre 今の値に対し、記録した操作が順に適用可能であること。
     * @throws raden::util::Exception 近傍操作非対応の型の場合、または記録した操作の適用が送出する場合。
     */
    virtual void ReplayOperationRecord(std::span<const std::byte> record) = 0;

   protected:
    VarImplBase() noexcept = default;

    void SetSaved(bool saved) noexcept { saved_ = saved; }

   private:
    bool saved_ = false;
};

inline std::ostream& operator<<(std::ostream& os, const VarImplBase& var) { return os << var.ToString(); }

/** @brief 型付き変数実装。 */
template <class T>
class VarImpl final : public VarImplBase {
   public:
    VarImpl() = default;
    explicit VarImpl(const T& value) : value_(value) {}

    static constexpr bool kRecordsOperations =
        std::equality_comparable<T> && raden::util::DeterministicHashable<T> && std::is_trivially_copyable_v<T>;

    VarImpl(const VarImpl&) = delete;
    VarImpl& operator=(const VarImpl&) = delete;
    VarImpl(VarImpl&&) = delete;
    VarImpl& operator=(VarImpl&&) = delete;

    raden::util::TypeId GetTypeId() const noexcept override { return raden::util::TypeIdOf<T>(); }

    void SetValue(const T& value) { value_ = value; }

    const T& GetValue() const { return value_; }

    T& GetValueRef() { return value_; }

    /** @brief Save 時の値を返す。Save していなければ現在値 (Save 時から変わっていない値) を返す。 */
    const T& GetPrevValue() const noexcept { return IsSaved() ? backup_value_ : value_; }

    /** @brief Save 済みで、今の値が Save 時の値と違えば true を返す。Save していなければ false。 */
    bool IsChanged() const { return IsSaved() && value_ != backup_value_; }

    void Save() override {
        backup_value_ = value_;
        SetSaved(true);
    }

    void Commit() override { SetSaved(false); }

    void Rollback() override {
        if (IsSaved()) {
            std::swap(value_, backup_value_);
            SetSaved(false);
        }
    }

    std::unique_ptr<VarImplBase> CloneValue() const override { return std::make_unique<VarImpl<T>>(value_); }

    VarImplBase* CloneValueToArena(std::pmr::memory_resource& arena,
                                   [[maybe_unused]] const detail::KeySpaceSizeQuery& key_spaces) const override {
        void* mem = arena.allocate(sizeof(VarImpl<T>), detail::ArenaAlignmentOf<VarImpl<T>>());
        return ::new (mem) VarImpl<T>(value_);
    }

    /**
     * @brief 他の変数実装から値をコピーする。
     * @pre src の値型が本オブジェクトと一致すること。
     * @throws raden::util::Exception Debug 限定で src が nullptr または型不一致の場合。
     */
    void CopyValueFrom(const VarImplBase* src) override {
        if constexpr (raden::kIsDebug) {
            if (!src) [[unlikely]] {
                throw raden::util::Exception("変数のキャストに失敗しました。nullです。");
            }
            if (src->GetTypeId() != this->GetTypeId()) [[unlikely]] {
                throw raden::util::Exception("変数のキャストに失敗しました。型が一致しません。");
            }
        }
        const auto& s = static_cast<const VarImpl<T>&>(*src);
        value_ = s.value_;
    }

    /**
     * @brief 変数値を文字列化して返す。StrongId・ストリーム出力可能な型 (算術型・`raden::operator<<` 群の
     *        optional / コンテナ等を含む) に対応し、それ以外は "(non-printable)" を返す。
     */
    std::string ToString() const override {
        if constexpr (raden::util::StrongIdType<T>) {
            return value_.ToString();
        } else if constexpr (raden::StreamPrintable<T>) {
            return detail::FormatVarValue(value_);
        } else {
            return "(non-printable)";
        }
    }

    bool NearEqualValue(const VarImplBase* other) const override {
        if (!other || other->GetTypeId() != this->GetTypeId()) return false;
        return raden::util::NearEqual(value_, static_cast<const VarImpl<T>&>(*other).value_);
    }

    /**
     * @brief 試行の書き込みが正味の変化を残しているか。比較できる型は Save 時の値と違えば true、比較できない型は
     *        Save 済みなら true。
     */
    bool HasTrialChange() const override {
        if constexpr (std::equality_comparable<T>) {
            return IsChanged();
        } else {
            return IsSaved();
        }
    }

    /**
     * @brief 試行の操作 (Save 時の値から今の値への書き換え) を、記録のバイト列の末尾へ追記する。
     * @throws raden::util::Exception 近傍操作非対応の型 (kRecordsOperations が偽) に正味の変化がある場合。
     */
    bool AppendOperationRecord(detail::RecordedOperationBytes& out, detail::OperationHashes* hashes_out) const override;

    /**
     * @brief 記録した書き換えを再現する (記録した値を書く)。
     * @throws raden::util::Exception 近傍操作非対応の型 (kRecordsOperations が偽) の場合。record の長さが値型の
     *         大きさと違う場合 (Debug 限定)。
     */
    void ReplayOperationRecord(std::span<const std::byte> record) override;

   private:
    T value_{};
    T backup_value_{};
};

namespace detail {
class VarImplUtility {
   public:
    template <class T>
    static VarImpl<T>* CastVar(VarImplBase* base) noexcept(!raden::kIsDebug) {
        return const_cast<VarImpl<T>*>(CastVar<T>(static_cast<const VarImplBase*>(base)));
    }
    template <class T>
    static const VarImpl<T>* CastVar(const VarImplBase* base) noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            if (!base) [[unlikely]] {
                throw raden::util::Exception("変数のキャストに失敗しました。nullです。");
            }
            const auto expected = raden::util::TypeIdOf<T>();
            if (base->GetTypeId() != expected) [[unlikely]] {
                throw raden::util::Exception("変数のキャストに失敗しました。型が一致しません。");
            }
        }
        return static_cast<const VarImpl<T>*>(base);
    }
};
}  // namespace detail

template <class T>
bool VarImpl<T>::AppendOperationRecord(detail::RecordedOperationBytes& out, detail::OperationHashes* hashes_out) const {
    if (!HasTrialChange()) return false;
    if constexpr (kRecordsOperations) {
        if (hashes_out != nullptr) {
            const auto before = raden::util::HashableValue(backup_value_);
            const auto after = raden::util::HashableValue(value_);
            *hashes_out = {.forward = static_cast<std::size_t>(raden::util::HashUInt64(before, after)),
                           .inverse = static_cast<std::size_t>(raden::util::HashUInt64(after, before))};
        }
        out.Append(value_);
        return true;
    } else {
        throw raden::util::Exception(
            "この変数型は近傍操作をサポートしていません。"
            "Move / Repair / Choice ノードの出力変数に operator== 非対応、決定的ハッシュ非対応、"
            "あるいは trivially copyable でない型が指定されている可能性があります。");
    }
}

template <class T>
void VarImpl<T>::ReplayOperationRecord(std::span<const std::byte> record) {
    if constexpr (kRecordsOperations) {
        detail::RecordedOperationReader reader(record);
        const T value = reader.Read<T>();
        if constexpr (raden::kIsDebug) {
            if (!reader.AtEnd()) [[unlikely]] {
                throw raden::util::Exception("記録した操作の長さが変数の値型の大きさと一致しません。");
            }
        }
        SetValue(value);
    } else {
        (void)record;
        throw raden::util::Exception(
            "この変数型は近傍操作をサポートしていないため、記録した操作を再現できません。");
    }
}

namespace detail {
inline constexpr std::size_t kVarSlotStride = sizeof(VarImpl<std::int64_t>);

template <class T>
inline constexpr bool kVarSlotted =
    sizeof(VarImpl<T>) <= kVarSlotStride && kVarSlotStride % ArenaAlignmentOf<VarImpl<T>>() == 0;

struct VarStorageOps {
    raden::util::TypeId type_id;
    std::size_t size;
    std::size_t align;
    bool slotted;
    std::string_view (*value_type_name)();
};

template <class T>
inline constexpr VarStorageOps kVarStorageOps{raden::util::TypeIdOf<T>(), sizeof(VarImpl<T>),
                                              ArenaAlignmentOf<VarImpl<T>>(), kVarSlotted<T>,
                                              &util::detail::TypeDisplayName<T>};
}  // namespace detail

/**
 * @brief Move / Repair / Choice の出力変数に取れる値型 (近傍操作の操作履歴を作れる型)。スカラーは operator== と
 *        決定的ハッシュを持ち trivially copyable であること。コンテナはその特殊化が操作の記録に対応していること。
 */
template <class T>
concept OperationRecordable = VarImpl<T>::kRecordsOperations;

}  // namespace raden::cbls

#endif  // RADEN_CBLS_VAR_IMPL_H
