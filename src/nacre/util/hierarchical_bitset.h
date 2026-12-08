#ifndef NACRE_UTIL_HIERARCHICAL_BITSET_H
#define NACRE_UTIL_HIERARCHICAL_BITSET_H

#include <algorithm>
#include <bit>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

#include "nacre/definition.h"
#include "nacre/util/exception.h"

namespace nacre::util {

class HierarchicalBitSet {
   public:
    HierarchicalBitSet() = default;

    void Resize(std::size_t bit_size) {
        bit_size_ = bit_size;
        word_size_ = BlockCount(bit_size_);
        bits_.assign(word_size_, 0);
        words_.assign(BlockCount(word_size_), 0);
        set_word_count_ = 0;
        ClearRange();

        resized_ = true;
    }

    void Reset() noexcept {
        if (range_begin_ >= range_end_) return;
        const std::size_t last_block = (range_end_ - 1) / kBitsPerWord;
        for (std::size_t block = range_begin_ / kBitsPerWord; block <= last_block; ++block) {
            std::uint64_t summary = words_[block];
            while (summary != 0) {
                const std::size_t word_index = block * kBitsPerWord + std::countr_zero(summary);
                bits_[word_index] = 0;
                summary &= summary - 1;
            }
            words_[block] = 0;
        }
        set_word_count_ = 0;
        ClearRange();
    }

    void Set(std::size_t bit) noexcept(!nacre::kIsDebug) {
        CheckResize(__func__);
        if constexpr (nacre::kIsDebug) {
            nacre::util::CheckInvalid(bit, bit_size_);
        }

        const std::size_t word_index = GetWord(bit);
        std::uint64_t& word = bits_[word_index];
        const std::uint64_t mask = BitMask(bit);
        if ((word & mask) != 0) return;
        const bool was_empty = word == 0;
        word |= mask;

        if (was_empty) {
            words_[GetWord(word_index)] |= BitMask(word_index);
            ++set_word_count_;
            range_begin_ = std::min(range_begin_, word_index);
            range_end_ = std::max(range_end_, word_index + 1);
        }
    }

    void Reset(std::size_t bit) noexcept(!nacre::kIsDebug) {
        CheckResize(__func__);
        if constexpr (nacre::kIsDebug) {
            nacre::util::CheckInvalid(bit, bit_size_);
        }

        const std::size_t word_index = GetWord(bit);
        std::uint64_t& word = bits_[word_index];
        const std::uint64_t mask = BitMask(bit);
        if ((word & mask) == 0) return;
        word &= ~mask;

        if (word == 0) {
            words_[GetWord(word_index)] &= ~BitMask(word_index);
            if (--set_word_count_ == 0) ClearRange();
        }
    }

    bool Test(std::size_t bit) const noexcept(!nacre::kIsDebug) {
        CheckResize(__func__);
        if constexpr (nacre::kIsDebug) {
            nacre::util::CheckInvalid(bit, bit_size_);
        }
        return (bits_[GetWord(bit)] & BitMask(bit)) != 0;
    }

    std::size_t FindNext(std::size_t from_bit) const noexcept(!nacre::kIsDebug) {
        CheckResize(__func__);

        if (from_bit >= bit_size_) return npos;
        const std::size_t start_word_index = GetWord(from_bit);
        if (start_word_index >= range_end_) return npos;

        const std::uint64_t rest = bits_[start_word_index] & (~std::uint64_t{0} << (from_bit % kBitsPerWord));
        if (rest != 0) return BeginBit(start_word_index) + std::countr_zero(rest);

        const std::size_t word_index = FindNextWord(std::max(start_word_index + 1, range_begin_));
        if (word_index == npos) return npos;
        return BeginBit(word_index) + std::countr_zero(bits_[word_index]);
    }

    static constexpr std::size_t npos = std::numeric_limits<std::size_t>::max();

   private:
    static std::size_t BlockCount(std::size_t count) { return (count + (kBitsPerWord - 1)) / kBitsPerWord; }

    static std::size_t GetWord(std::size_t bit) { return bit / kBitsPerWord; }

    static std::uint64_t BitMask(std::size_t bit) { return std::uint64_t{1} << (bit % kBitsPerWord); }

    static std::size_t BeginBit(std::size_t word_index) { return word_index * kBitsPerWord; }

    std::size_t FindNextWord(std::size_t from_word_index) const {
        if (from_word_index >= range_end_) return npos;

        std::size_t block = GetWord(from_word_index);
        const std::size_t last_block = GetWord(range_end_ - 1);
        std::uint64_t summary = words_[block] & (~std::uint64_t{0} << (from_word_index % kBitsPerWord));
        while (summary == 0) {
            if (++block > last_block) return npos;
            summary = words_[block];
        }
        return BeginBit(block) + std::countr_zero(summary);
    }

    void ClearRange() noexcept {
        range_begin_ = word_size_;
        range_end_ = 0;
    }

    void CheckResize(const char* func_name) const noexcept(!nacre::kIsDebug) {
        if constexpr (nacre::kIsDebug) {
            if (!resized_) [[unlikely]] {
                throw nacre::util::Exception("リサイズされていないため、関数(" + std::string(func_name) +
                                                 ")を実行できません。");
            }
        }
    }
    static constexpr std::size_t kBitsPerWord = 64;
    bool resized_ = false;
    std::size_t bit_size_ = 0;
    std::size_t word_size_ = 0;
    std::vector<std::uint64_t> bits_;
    std::vector<std::uint64_t> words_;
    std::size_t set_word_count_ = 0;
    std::size_t range_begin_ = 0;
    std::size_t range_end_ = 0;
};

}  // namespace nacre::util

#endif  // NACRE_UTIL_HIERARCHICAL_BITSET_H
