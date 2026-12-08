#ifndef RADEN_CBLS_INPUT_SLOT_H
#define RADEN_CBLS_INPUT_SLOT_H

#include <compare>
#include <cstdint>
#include <limits>

namespace raden::cbls {

/**
 * @brief 購読辺に載せる入力スロット。
 */
class InputSlot {
   public:
    static constexpr std::uint32_t kNoChannel = std::numeric_limits<std::uint32_t>::max();
    static constexpr std::uint32_t kMaxIndex = std::numeric_limits<std::uint32_t>::max();

    /**
     * @brief チャネルと添字から構築する。
     * @pre channel が `kNoChannel` でないこと。
     */
    constexpr InputSlot(std::uint32_t channel, std::uint32_t index) noexcept : channel_(channel), index_(index) {}

    /** @brief トリガ列に記録しない辺のスロットを返す。 */
    static constexpr InputSlot None() noexcept { return InputSlot(kNoChannel, kMaxIndex); }

    std::uint32_t Channel() const noexcept { return channel_; }
    std::uint32_t Index() const noexcept { return index_; }

    bool operator==(const InputSlot&) const noexcept = default;
    auto operator<=>(const InputSlot&) const noexcept = default;

   private:
    std::uint32_t channel_;
    std::uint32_t index_;
};
static_assert(sizeof(InputSlot) == 8 && alignof(InputSlot) == 4);

/** @brief トリガ列に記録しない辺のスロット。 */
inline constexpr InputSlot kNoInputSlot = InputSlot::None();

}  // namespace raden::cbls

#endif  // RADEN_CBLS_INPUT_SLOT_H
