#ifndef NACRE_UTIL_BIT_QUEUE_H
#define NACRE_UTIL_BIT_QUEUE_H

#include <cstddef>
#include <string>

#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/hierarchical_bitset.h"

namespace nacre::util {

class BitQueue {
   public:
    BitQueue() = default;

    void Resize(std::size_t bit_count) {
        bit_count_ = bit_count;
        bit_bits_.Resize(bit_count_);
        next_search_bit_ = 0;
        resized_ = true;
    }

    void Clear() noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            CheckResized(__func__);
        }
        bit_bits_.Reset();
        next_search_bit_ = 0;
    }

    void Push(std::size_t priority) noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            Check(priority, __func__);
        }
        bit_bits_.Set(priority);
    }

    bool TryPush(std::size_t priority) noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            CheckResized(__func__);
            if (!(priority < bit_count_)) [[unlikely]] {
                throw nacre::util::Exception("優先Noが最大値を超えています。");
            }
        }
        if (bit_bits_.Test(priority)) return false;
        Push(priority);
        return true;
    }

    bool Contains(std::size_t priority) const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            CheckResized(__func__);
        }
        if (priority >= bit_count_) return false;
        return bit_bits_.Test(priority);
    }

    void Remove(std::size_t priority) noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            CheckResized(__func__);
            if (!(priority < bit_count_)) [[unlikely]] {
                throw nacre::util::Exception("優先Noが最大値を超えています。");
            }
            if (!bit_bits_.Test(priority)) [[unlikely]] {
                throw nacre::util::Exception("未登録の優先Noを登録解除しようとしました。");
            }
        }
        bit_bits_.Reset(priority);
    }

    void RewindTo(std::size_t priority) noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            CheckResized(__func__);
            if (!(priority <= next_search_bit_)) [[unlikely]] {
                throw nacre::util::Exception("検索位置の前方への移動です。RewindTo は巻き戻しのみ許可されます。");
            }
        }
        next_search_bit_ = priority;
    }

    bool Pop(std::size_t& priority_out) noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            CheckResized(__func__);
        }
        const std::size_t bit = FindNext(next_search_bit_);

        if (bit == HierarchicalBitSet::npos) return false;

        bit_bits_.Reset(bit);

        next_search_bit_ = bit + 1;
        priority_out = bit;
        return true;
    }

   private:
    std::size_t FindNext(std::size_t from_bit) const { return bit_bits_.FindNext(from_bit); }

    void CheckResized(const char* func_name) const {
        if (!resized_) [[unlikely]] {
            throw nacre::util::Exception("リサイズされていないため、関数(" + std::string(func_name) +
                                             ")を実行できません。");
        }
    }

    void Check(std::size_t priority, const char* func_name) const {
        CheckResized(func_name);
        if (!(priority < bit_count_)) [[unlikely]] {
            throw nacre::util::Exception("優先Noが最大値を超えています。");
        }
        if (bit_bits_.Test(priority)) [[unlikely]] {
            throw nacre::util::Exception("優先Noがすでにキューに登録されています。");
        }
        if (!(next_search_bit_ <= priority)) [[unlikely]] {
            throw nacre::util::Exception(
                "Pop 済み領域 (単調前進カーソルの背後) への登録です。通知が silent に失われます。");
        }
    }

    bool resized_ = false;
    std::size_t bit_count_ = 0;
    std::size_t next_search_bit_ = 0;
    HierarchicalBitSet bit_bits_;
};

}  // namespace nacre::util

#endif  // NACRE_UTIL_BIT_QUEUE_H
