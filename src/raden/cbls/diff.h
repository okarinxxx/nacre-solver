#ifndef RADEN_CBLS_DIFF_H
#define RADEN_CBLS_DIFF_H

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <tuple>
#include <vector>

#include "raden/cbls/detail/invariant_key.h"
#include "raden/cbls/input_descriptor.h"
#include "raden/cbls/input_slot.h"
#include "raden/cbls/trigger_list.h"
#include "raden/cbls/var.h"
#include "raden/cbls/var_accessor.h"
#include "raden/cbls/var_array.h"
#include "raden/cbls/var_ref.h"
#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/id_vector.h"
#include "raden/util/strong_id.h"

namespace raden::cbls {
/**
 * @brief 変数配列を変更キー付きで読む入力記述子。記述子自体はノードを登録しない。
 * @invariant vars は空の配列 (要素 0 個) も取りうる。そのとき変更キーの列挙は常に空になる。
 */
template <raden::util::StrongIdType Key, class T>
struct ArrayDiff {
    using key_type = Key;
    using value_type = T;

    raden::util::IdVector<Key, Var<T>> vars;
};

/**
 * @brief 変数配列から変更キー付きの入力記述子を作る。ノードは登録しない。ノード関数には、配列の参照群として読め、
 *        この伝播で書かれたキーを列挙できる view が渡る。
 */
template <raden::util::StrongIdType Key, class T>
ArrayDiff<Key, T> Diff(const raden::util::IdVector<Key, Var<T>>& vars) {
    return {vars};
}

/**
 * @brief 変数配列から、要素の列を渡したときと同じ入力記述子を作る。
 * @throws raden::util::Exception array が既定構築した未発行の配列の場合。
 */
template <raden::util::StrongIdType Key, class T>
    requires(!detail::IsVarArrayV<T>)
ArrayDiff<Key, T> Diff(const VarArray<Key, T>& array) {
    detail::CheckIssued(detail::Issuer::Of(array.GetModelId()), "Diff の入力の変数配列", detail::IssuedKind::Array);
    return Diff(detail::VarsOf(array));
}

namespace detail {
template <raden::util::StrongIdType Key>
class ChangedKeys {
   public:
    class Iterator {
       public:
        using iterator_category = std::forward_iterator_tag;
        using value_type = Key;
        using difference_type = std::ptrdiff_t;

        Iterator(const InputSlot* it, const InputSlot* end, std::uint32_t channel) noexcept
            : it_(it), end_(end), channel_(channel) {
            Skip();
        }
        Key operator*() const noexcept { return Key::FromIndex(it_->Index()); }
        Iterator& operator++() noexcept {
            ++it_;
            Skip();
            return *this;
        }
        bool operator==(const Iterator& other) const noexcept { return it_ == other.it_; }

       private:
        void Skip() noexcept {
            while (it_ != end_ && it_->Channel() != channel_) ++it_;
        }
        const InputSlot* it_;
        const InputSlot* end_;
        std::uint32_t channel_;
    };

    ChangedKeys(const TriggerList& triggers, std::uint32_t channel) noexcept
        : triggers_(&triggers), channel_(channel) {}

    Iterator begin() const noexcept {
        return Iterator(triggers_->data(), triggers_->data() + triggers_->size(), channel_);
    }
    Iterator end() const noexcept {
        return Iterator(triggers_->data() + triggers_->size(), triggers_->data() + triggers_->size(), channel_);
    }

   private:
    const TriggerList* triggers_;
    std::uint32_t channel_;
};

template <raden::util::StrongIdType Key, class T>
class DiffView {
   public:
    using key_type = Key;

    DiffView(const VarRefArray<Key, VarReadRef<T>>& refs, const TriggerList& triggers, std::uint32_t channel) noexcept
        : refs_(&refs), triggers_(&triggers), channel_(channel) {}

    VarReadRef<T> operator[](const Key key) const noexcept(!raden::kIsDebug) { return (*refs_)[key]; }
    auto GetKeys() const noexcept { return refs_->GetKeys(); }
    std::size_t size() const noexcept { return refs_->size(); }
    auto begin() const noexcept { return refs_->begin(); }
    auto end() const noexcept { return refs_->end(); }

    ChangedKeys<Key> Changed() const noexcept { return ChangedKeys<Key>(*triggers_, channel_); }

    const TriggerList& Triggers() const noexcept { return *triggers_; }
    std::uint32_t FirstChannel() const noexcept { return channel_; }

   private:
    const VarRefArray<Key, VarReadRef<T>>* refs_;
    const TriggerList* triggers_;
    std::uint32_t channel_;
};

template <raden::util::StrongIdType Key, class T>
struct DiffRef {
    VarRefArray<Key, VarReadRef<T>> refs;
    std::uint32_t channel;

    DiffView<Key, T> Bind(const VarAccessor&, const TriggerList& triggers) const {
        return DiffView<Key, T>(refs, triggers, channel);
    }

    template <class Fn>
    void ForEachStaticSlot(Fn&& fn) const {
        for (const Key key : refs.GetKeys()) {
            fn(refs[key].GetVarId(), InputSlot(channel, static_cast<std::uint32_t>(key.ToIndex())));
        }
    }
};

}  // namespace detail

template <raden::util::StrongIdType Key, class T>
struct InputTraits<ArrayDiff<Key, T>> {
    using Descriptor = ArrayDiff<Key, T>;

    static constexpr std::uint32_t kChannelCount = 1;

    static auto StaticInputs(const Descriptor& diff) { return std::tie(diff.vars); }
    static void AppendIdentity(detail::IdentityRecord& record, const Descriptor& diff) {
        detail::AppendVarStructure(record, diff.vars);
        record.AddString("diff");
    }
    static detail::DiffRef<Key, T> ToRef(const Descriptor& diff, const auto& make_ref,
                                         const std::uint32_t channel_base) {
        return {make_ref(diff.vars), channel_base};
    }
};

}  // namespace raden::cbls

#endif  // RADEN_CBLS_DIFF_H
