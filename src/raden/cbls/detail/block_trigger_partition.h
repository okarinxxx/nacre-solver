#ifndef RADEN_CBLS_DETAIL_BLOCK_TRIGGER_PARTITION_H
#define RADEN_CBLS_DETAIL_BLOCK_TRIGGER_PARTITION_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "raden/definition.h"
#include "raden/util/epoch_flag_set.h"
#include "raden/util/strong_id.h"

namespace raden::cbls::detail {

template <raden::util::StrongIdType BlockKey>
class BlockTriggerPartition {
   public:
    void Clear(const std::size_t block_count) {
        if (touched_.Size() < block_count) [[unlikely]] {
            touched_.Resize(block_count);
            block_pair_count_.resize(block_count, 0);
            block_begin_in_written_.resize(block_count, 0);
        }
        touched_.Clear();
        blocks_.clear();
        pairs_.clear();
    }

    void Touch(const BlockKey k) {
        if (touched_.Test(k)) return;
        touched_.Set(k);
        block_pair_count_[k.ToIndex()] = 0;
        blocks_.push_back(k);
    }

    void Add(const BlockKey k, const std::uint32_t e) {
        Touch(k);
        const std::size_t block = k.ToIndex();
        ++block_pair_count_[block];
        pairs_.emplace_back(static_cast<std::uint32_t>(block), e);
    }

    void Finish() {
        if (blocks_.size() > 1) std::sort(blocks_.begin(), blocks_.end());
        std::uint32_t written_end = 0;
        for (const BlockKey k : blocks_) {
            const std::size_t block = k.ToIndex();
            block_begin_in_written_[block] = written_end;
            written_end += block_pair_count_[block];
            block_pair_count_[block] = 0;
        }
        if (written_.size() < written_end) written_.resize(written_end);
        for (const auto& [block, e] : pairs_) written_[block_begin_in_written_[block] + block_pair_count_[block]++] = e;
    }

    std::span<const BlockKey> Blocks() const noexcept { return blocks_; }

    bool Touched(const BlockKey k) const noexcept(!raden::kIsDebug) { return touched_.Test(k); }

    std::span<const std::uint32_t> Written(const BlockKey k) const noexcept(!raden::kIsDebug) {
        if (!Touched(k)) return {};
        const std::size_t block = k.ToIndex();
        return std::span<const std::uint32_t>(written_).subspan(block_begin_in_written_[block],
                                                                block_pair_count_[block]);
    }

   private:
    raden::util::EpochFlagSet<BlockKey> touched_;
    std::vector<std::uint32_t> block_pair_count_;
    std::vector<std::uint32_t> block_begin_in_written_;
    std::vector<BlockKey> blocks_;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> pairs_;
    std::vector<std::uint32_t> written_;
};

}  // namespace raden::cbls::detail

#endif  // RADEN_CBLS_DETAIL_BLOCK_TRIGGER_PARTITION_H
