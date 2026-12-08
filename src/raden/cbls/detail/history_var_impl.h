#ifndef RADEN_CBLS_DETAIL_HISTORY_VAR_IMPL_H
#define RADEN_CBLS_DETAIL_HISTORY_VAR_IMPL_H

#include <cstddef>
#include <memory>
#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>

#include "raden/cbls/detail/recorded_operation_bytes.h"
#include "raden/cbls/var_impl.h"
#include "raden/util/exception.h"
#include "raden/util/near_equal.h"
#include "raden/util/type_id.h"

namespace raden::cbls::detail {

enum class OperationRecording : bool {
    kUnsupported,
    kSupported,
};

template <class T>
concept RecordsOperationHistory = requires(const T& value) { value.GetOperations(); };

template <class ValueT, OperationRecording Recording>
struct ReplayScratchOf {
    struct type {};
};

template <class ValueT>
struct ReplayScratchOf<ValueT, OperationRecording::kSupported> {
    using type = std::remove_cvref_t<decltype(std::declval<const ValueT&>().GetOperations())>;
};

template <class ValueT>
struct ValueOnlyVarLayout : VarImplBase {
    ValueT value;
};

template <class Derived, class ValueT, OperationRecording Recording = OperationRecording::kUnsupported>
class HistoryVarImpl : public VarImplBase {
   public:
    static constexpr bool kRecordsOperations = Recording == OperationRecording::kSupported;

    HistoryVarImpl(const HistoryVarImpl&) = delete;
    HistoryVarImpl& operator=(const HistoryVarImpl&) = delete;
    HistoryVarImpl(HistoryVarImpl&&) = delete;
    HistoryVarImpl& operator=(HistoryVarImpl&&) = delete;

    raden::util::TypeId GetTypeId() const noexcept final { return raden::util::TypeIdOf<ValueT>(); }

    const ValueT& GetValue() const { return value_; }

    ValueT& GetValueRef() { return value_; }

    void RebuildValue(const ValueT& value) { value_.Assign(value); }

    void AlignMaxElemCount([[maybe_unused]] const KeySpaceSizeQuery& key_spaces) {
        if constexpr (kHasElemBound<ValueT> && requires(const ValueT& value) { value.GetMaxElemCount(); }) {
            const std::optional<std::size_t> key_count = KeyCountOf(key_spaces);
            if (key_count.has_value()) value_.AlignElemBound(*key_count);
        }
    }

    void Save() final {
        value_.BeginTransaction();
        SetSaved(true);
    }

    void Commit() final {
        value_.Commit();
        SetSaved(false);
    }

    void Rollback() final {
        value_.Rollback();
        SetSaved(false);
    }

    std::unique_ptr<VarImplBase> CloneValue() const override {
        auto p = std::make_unique<Derived>();
        p->value_.Assign(value_);
        p->value_.Commit();
        return p;
    }

    void CopyValueFrom(const VarImplBase* src) override {
        const auto* derived = detail::VarImplUtility::CastVar<ValueT>(src);
        value_.Assign(derived->value_);
        value_.Commit();
    }

    VarImplBase* CloneValueToArena(std::pmr::memory_resource& arena,
                                   [[maybe_unused]] const KeySpaceSizeQuery& key_spaces) const override {
        void* mem = arena.allocate(sizeof(Derived), ArenaAlignmentOf<Derived>());
        std::unique_ptr<Derived, DestroyInPlace> clone;
        if constexpr (kHasElemBound<ValueT>) {
            const std::optional<std::size_t> key_count = KeyCountOf(key_spaces);
            if (key_count.has_value()) clone.reset(::new (mem) Derived(value_, *key_count));
        }
        if (clone == nullptr) {
            clone.reset(::new (mem) Derived());
            clone->value_.Assign(value_);
        }
        clone->value_.Commit();
        return clone.release();
    }

    std::string ToString() const override { return FormatVarValue(value_); }

    bool NearEqualValue(const VarImplBase* other) const override {
        if (!other || other->GetTypeId() != this->GetTypeId()) return false;
        return raden::util::NearEqual(value_, static_cast<const HistoryVarImpl&>(*other).value_);
    }

    bool HasTrialChange() const final {
        if constexpr (kRecordsOperations) {
            return !value_.GetOperations().empty();
        } else {
            return IsSaved();
        }
    }

    bool AppendOperationRecord(RecordedOperationBytes& out, OperationHashes* hashes_out) const override {
        if constexpr (!kRecordsOperations) {
            (void)out;
            (void)hashes_out;
            throw raden::util::Exception(
                "この変数型は近傍操作をサポートしていません。Invariant 出力専用の中間変数型です。");
        } else {
            if (!HasTrialChange()) return false;
            const auto& operations = value_.GetOperations();
            if (hashes_out != nullptr) {
                *hashes_out = {.forward = operations.GetHash(), .inverse = operations.GetInverseHash()};
            }
            operations.AppendRecordTo(out);
            return true;
        }
    }

    void ReplayOperationRecord(std::span<const std::byte> record) override {
        if constexpr (!kRecordsOperations) {
            static_assert(sizeof(HistoryVarImpl) == sizeof(ValueOnlyVarLayout<ValueT>));
            (void)record;
            throw raden::util::Exception(
                "この変数型は近傍操作をサポートしていません。Invariant 出力専用の中間変数型です。");
        } else {
            replay_scratch_.AssignFromRecord(record);
            value_.ApplyOperations(replay_scratch_);
        }
    }

   protected:
    HistoryVarImpl() = default;

    explicit HistoryVarImpl(const ValueT& value) : value_(value) {}

    HistoryVarImpl(const ValueT& value, const std::size_t key_count) : value_(value, key_count) {}

   private:
    struct DestroyInPlace {
        void operator()(Derived* p) const noexcept { std::destroy_at(p); }
    };

    static std::optional<std::size_t> KeyCountOf(const KeySpaceSizeQuery& key_spaces) {
        return key_spaces.Find(raden::util::TypeIdOf<typename ValueT::value_type>());
    }

    ValueT value_{};
#if defined(_MSC_VER)
    [[msvc::no_unique_address]] typename ReplayScratchOf<ValueT, Recording>::type replay_scratch_{};
#else
    [[no_unique_address]] typename ReplayScratchOf<ValueT, Recording>::type replay_scratch_{};
#endif
};

}  // namespace raden::cbls::detail

#endif  // RADEN_CBLS_DETAIL_HISTORY_VAR_IMPL_H
