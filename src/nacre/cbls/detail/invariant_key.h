#ifndef NACRE_CBLS_DETAIL_INVARIANT_KEY_H
#define NACRE_CBLS_DETAIL_INVARIANT_KEY_H

#include <algorithm>
#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "nacre/cbls/detail/index_suffix.h"
#include "nacre/cbls/label.h"
#include "nacre/cbls/var.h"
#include "nacre/cbls/var_array_fwd.h"
#include "nacre/util/exception.h"
#include "nacre/util/hash.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/traits.h"
#include "nacre/util/type_id.h"

namespace nacre::testing {
class TestAccessor;
}  // namespace nacre::testing

namespace nacre::cbls {
class Model;

namespace detail {
enum class IdentityTag : std::uint64_t {
    kVar = 1,
    kVarList,
    kList,
    kSigned,
    kUnsigned,
    kFloat,
    kBool,
    kIndex,
    kNone,
    kSome,
    kString,
    kIndexed,
    kSuffixed,
    kLibrary,
    kUniqueSerial,
    kVariant,
};

template <class T, class = void>
struct ExactKeyValueTrait
    : std::bool_constant<std::integral<T> || std::floating_point<T> || nacre::util::HasToIndex<T> ||
                         std::convertible_to<const T&, std::string_view>> {};
template <class T>
struct ExactKeyValueTrait<std::optional<T>, void> : ExactKeyValueTrait<T> {};
template <class T>
struct ExactKeyValueTrait<
    T, std::enable_if_t<std::ranges::sized_range<T> && !std::convertible_to<const T&, std::string_view>>>
    : ExactKeyValueTrait<std::remove_cvref_t<std::ranges::range_value_t<T>>> {};

template <class T>
concept ExactKeyValue = ExactKeyValueTrait<std::remove_cvref_t<T>>::value;

template <class Push>
void PackString(const std::string_view text, Push&& push) {
    for (std::size_t pos = 0; pos < text.size(); pos += sizeof(std::uint64_t)) {
        std::uint64_t word = 0;
        std::memcpy(&word, text.data() + pos, std::min(sizeof(std::uint64_t), text.size() - pos));
        push(word);
    }
}

class IdentityRecord {
   public:
    void AddVar(const VarId var_id) { Push(IdentityTag::kVar, var_id.ToIndex()); }

    template <class Range>
    void AddVarList(const Range& vars) {
        Push(IdentityTag::kVarList, std::ranges::size(vars));
        AddValueType<VarValueT<std::ranges::range_value_t<Range>>>();
        for (const auto& var : vars) PushWord(var.GetVarId().ToIndex());
    }

    template <class T>
    void AddValueType() {
        PushWord(static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(nacre::util::TypeIdOf<T>())));
    }

    void OpenList(const std::size_t size) { Push(IdentityTag::kList, size); }

    void AddUniqueSerial(const std::uint64_t serial) { Push(IdentityTag::kUniqueSerial, serial); }

    void AddVariant(const std::string_view variant) {
        PushWord(static_cast<std::uint64_t>(IdentityTag::kVariant));
        AddString(variant);
    }

    void AddLabel(const Label label) {
        if (label.IsLibrary()) PushWord(static_cast<std::uint64_t>(IdentityTag::kLibrary));
        AddString(label.Text());
    }

    template <ExactKeyValue T>
    void AddValue(const T& value) {
        using Raw = std::remove_cvref_t<T>;
        if constexpr (std::convertible_to<const Raw&, std::string_view>) {
            AddString(std::string_view(value));
        } else if constexpr (std::same_as<Raw, bool>) {
            Push(IdentityTag::kBool, value ? 1 : 0);
        } else if constexpr (std::integral<Raw>) {
            Push(std::is_signed_v<Raw> ? IdentityTag::kSigned : IdentityTag::kUnsigned, nacre::util::ToU64(value));
        } else if constexpr (std::floating_point<Raw>) {
            Push(IdentityTag::kFloat, nacre::util::HashableValue(value));
        } else if constexpr (nacre::util::HasToIndex<Raw>) {
            Push(IdentityTag::kIndex, static_cast<std::uint64_t>(value.ToIndex()));
        } else if constexpr (nacre::util::IsOptionalV<Raw>) {
            if (value) {
                PushWord(static_cast<std::uint64_t>(IdentityTag::kSome));
                AddValue(*value);
            } else {
                PushWord(static_cast<std::uint64_t>(IdentityTag::kNone));
            }
        } else {
            OpenList(std::ranges::size(value));
            for (const auto& elem : value) AddValue(elem);
        }
    }

    void AddString(const std::string_view text) {
        Push(IdentityTag::kString, text.size());
        PackString(text, [this](const std::uint64_t word) { PushWord(word); });
    }

    std::uint64_t Hash() const noexcept { return hash_; }

    friend bool operator==(const IdentityRecord& lhs, const IdentityRecord& rhs) noexcept {
        return lhs.hash_ == rhs.hash_ && lhs.words_ == rhs.words_;
    }

   private:
    void Push(const IdentityTag tag, const std::uint64_t payload) {
        PushWord(static_cast<std::uint64_t>(tag));
        PushWord(payload);
    }
    void PushWord(const std::uint64_t word) {
        words_.push_back(word);
        hash_ = nacre::util::CombineHash(hash_, word);
    }

    friend class ::nacre::testing::TestAccessor;

    std::vector<std::uint64_t> words_;
    std::uint64_t hash_ = 0;
};

template <class T>
void AppendVarStructure(IdentityRecord& record, const Var<T>& var) {
    record.AddVar(var.GetVarId());
}

template <class X>
inline constexpr bool kIsVarV = false;
template <class T>
inline constexpr bool kIsVarV<Var<T>> = true;

template <class X>
struct NestedVarValue : NestedVarValue<std::remove_cvref_t<std::ranges::range_value_t<X>>> {};
template <class T>
struct NestedVarValue<Var<T>> {
    using type = T;
};

template <class Range>
    requires std::ranges::sized_range<Range>
void AppendVarStructure(IdentityRecord& record, const Range& vars) {
    using Elem = std::remove_cvref_t<std::ranges::range_value_t<Range>>;
    if constexpr (kIsVarV<Elem>) {
        record.AddVarList(vars);
    } else {
        record.OpenList(std::ranges::size(vars));
        record.AddValueType<typename NestedVarValue<Range>::type>();
        for (const auto& elem : vars) AppendVarStructure(record, elem);
    }
}

template <InvariantInput X>
void AppendInputIdentity(IdentityRecord& record, const X& input) {
    if constexpr (InputDescriptor<X>) {
        InputTraits<X>::AppendIdentity(record, input);
    } else {
        AppendVarStructure(record, input);
    }
}

template <class P>
concept InvariantKeyParam = ExactKeyValue<P> || nacre::util::DeterministicHashable<std::remove_cvref_t<P>>;

class KeyPath {
   public:
    static constexpr std::size_t kCapacity = 8;

    void Push(const std::uint64_t word) {
        if (size_ == kCapacity) [[unlikely]] {
            throw nacre::util::Exception("冪等性キーの派生 (Indexed / Suffixed) の段数が上限を超えています。");
        }
        words_[size_++] = word;
        hash_ = nacre::util::CombineHash(hash_, word);
    }

    std::uint64_t Hash() const noexcept { return hash_; }

    friend bool operator==(const KeyPath& lhs, const KeyPath& rhs) noexcept {
        return lhs.size_ == rhs.size_ && lhs.words_ == rhs.words_;
    }

   private:
    std::array<std::uint64_t, kCapacity> words_{};
    std::uint8_t size_ = 0;
    std::uint64_t hash_ = 0;
};

struct IdentityKey {
    std::shared_ptr<const IdentityRecord> base;
    KeyPath path;

    friend bool operator==(const IdentityKey& lhs, const IdentityKey& rhs) noexcept {
        return lhs.path == rhs.path && (lhs.base == rhs.base || *lhs.base == *rhs.base);
    }
};

class IdentityRecordPool {
   public:
    std::shared_ptr<const IdentityRecord> Intern(IdentityRecord record) {
        const auto range = by_hash_.equal_range(record.Hash());
        for (auto it = range.first; it != range.second; ++it) {
            if (*it->second == record) return it->second;
        }
        auto canonical = std::make_shared<const IdentityRecord>(std::move(record));
        by_hash_.emplace(canonical->Hash(), canonical);
        return canonical;
    }

   private:
    std::unordered_multimap<std::uint64_t, std::shared_ptr<const IdentityRecord>> by_hash_;
};

struct IdentityKeyHash {
    std::size_t operator()(const IdentityKey& key) const noexcept {
        return static_cast<std::size_t>(nacre::util::CombineHash(key.base->Hash(), key.path.Hash()));
    }
};

class InvariantKey {
   public:
    const std::string& Label() const noexcept { return label_; }

    const IdentityKey& Identity() const noexcept { return identity_; }

    InvariantKey Indexed(const std::size_t index) const {
        InvariantKey key = *this;
        key.identity_.path.Push(static_cast<std::uint64_t>(IdentityTag::kIndexed));
        key.identity_.path.Push(index);
        AppendIndexSuffix(key.label_, index);
        return key;
    }

    InvariantKey Suffixed(const std::string_view suffix) const {
        InvariantKey key = *this;
        key.identity_.path.Push(static_cast<std::uint64_t>(IdentityTag::kSuffixed));
        key.identity_.path.Push(suffix.size());
        PackString(suffix, [&key](const std::uint64_t word) { key.identity_.path.Push(word); });
        key.label_ += "_" + std::string(suffix);
        return key;
    }

    InvariantKey WithVariant(const std::string_view variant) const {
        IdentityRecord record = *identity_.base;
        record.AddVariant(variant);
        InvariantKey key = *this;
        key.identity_.base = std::make_shared<const IdentityRecord>(std::move(record));
        key.label_ += "_" + std::string(variant);
        return key;
    }

    friend bool operator==(const InvariantKey& lhs, const InvariantKey& rhs) noexcept {
        return lhs.identity_ == rhs.identity_;
    }

   private:
    InvariantKey(IdentityRecord record, std::string label)
        : InvariantKey(std::make_shared<const IdentityRecord>(std::move(record)), std::move(label)) {}

    InvariantKey(std::shared_ptr<const IdentityRecord> record, std::string label)
        : identity_{std::move(record), {}}, label_(std::move(label)) {}

    friend class nacre::cbls::Model;
    friend class ::nacre::testing::TestAccessor;

    IdentityKey identity_;
    std::string label_;
};
}  // namespace detail
}  // namespace nacre::cbls

#endif  // NACRE_CBLS_DETAIL_INVARIANT_KEY_H
