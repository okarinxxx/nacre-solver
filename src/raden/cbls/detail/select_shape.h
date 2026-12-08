#ifndef RADEN_CBLS_DETAIL_SELECT_SHAPE_H
#define RADEN_CBLS_DETAIL_SELECT_SHAPE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "raden/cbls/input_slot.h"
#include "raden/cbls/trigger_list.h"
#include "raden/cbls/var_accessor.h"
#include "raden/definition.h"
#include "raden/util/exception.h"

namespace raden::cbls {
enum class SelectShape {
    Entry,
    One,
    Blocks,
    Indexed,
};

template <class C>
class OptionalEntryView {
   public:
    explicit OptionalEntryView(const C* elem) noexcept : elem_(elem) {}

    bool has_value() const noexcept { return elem_ != nullptr; }
    explicit operator bool() const noexcept { return has_value(); }

    const C& operator*() const noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            if (elem_ == nullptr) [[unlikely]] {
                throw raden::util::Exception("OptionalEntryView に要素がありません。");
            }
        }
        return *elem_;
    }
    const C* operator->() const noexcept(!raden::kIsDebug) { return &**this; }

    const C& value() const {
        if (elem_ == nullptr) [[unlikely]] {
            throw raden::util::Exception("OptionalEntryView に要素がありません。");
        }
        return *elem_;
    }

    template <class U>
    C value_or(U&& default_value) const {
        return elem_ != nullptr ? *elem_ : static_cast<C>(std::forward<U>(default_value));
    }

    OptionalEntryView Read(const VarAccessor&) const noexcept { return *this; }

   private:
    const C* elem_;
};

namespace detail {
inline constexpr bool kAtTrialStart = true;
inline constexpr bool kAtCurrent = false;

inline bool InChannelBand(const InputSlot slot, const std::uint32_t first, const std::uint32_t count) noexcept {
    return slot.Channel() - first < count;
}

struct BlockSlotCodec {
    std::uint32_t table_size;

    std::uint32_t Encode(const std::size_t block, const std::size_t elem) const noexcept {
        return static_cast<std::uint32_t>(block) * table_size + static_cast<std::uint32_t>(elem);
    }
    std::pair<std::size_t, std::size_t> Decode(const std::uint32_t index) const noexcept {
        return {index / table_size, index % table_size};
    }
};

inline BlockSlotCodec MakeBlockSlotCodec(const std::size_t table_size) {
    if (!(table_size <= InputSlot::kMaxIndex)) [[unlikely]] {
        throw raden::util::Exception("Select の表が大きすぎます (表の要素数 " + std::to_string(table_size) +
                                         " が入力スロットの添字の上限 " + std::to_string(InputSlot::kMaxIndex) +
                                         " を超えます)。");
    }
    return {static_cast<std::uint32_t>(table_size)};
}

inline void CheckSelectionArrayShape(const std::size_t table_size, const std::size_t block_count,
                                     const bool carries_slots) {
    if (carries_slots && table_size != 0 && !(block_count <= InputSlot::kMaxIndex / table_size)) [[unlikely]] {
        throw raden::util::Exception(
            "Select の配列が大きすぎます (ブロック数 × 表の要素数 が入力スロットの添字の上限 " +
            std::to_string(InputSlot::kMaxIndex) + " を超えます)。");
    }
}

inline const TriggerList& NoTriggers() noexcept {
    static const std::vector<InputSlot> kSlots{};
    static const TriggerList kEmpty(kSlots, nullptr);
    return kEmpty;
}

template <std::size_t N>
constexpr std::array<bool, N> FilledChannels(const bool value) {
    std::array<bool, N> mask{};
    mask.fill(value);
    return mask;
}
template <std::size_t N, std::size_t M>
constexpr std::array<bool, N + M> ConcatChannels(const std::array<bool, N>& a, const std::array<bool, M>& b) {
    std::array<bool, N + M> out{};
    for (std::size_t i = 0; i < N; ++i) out[i] = a[i];
    for (std::size_t j = 0; j < M; ++j) out[N + j] = b[j];
    return out;
}
}  // namespace detail
}  // namespace raden::cbls

#endif  // RADEN_CBLS_DETAIL_SELECT_SHAPE_H
