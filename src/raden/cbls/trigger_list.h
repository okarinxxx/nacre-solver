#ifndef RADEN_CBLS_TRIGGER_LIST_H
#define RADEN_CBLS_TRIGGER_LIST_H

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>
#include <type_traits>
#include <vector>

#include "raden/cbls/input_slot.h"
#include "raden/definition.h"
#include "raden/util/epoch_flag_set.h"
#include "raden/util/exception.h"

namespace raden::cbls {

namespace detail {

class DistinctIndexScratch {
   public:
    using Marks = raden::util::EpochFlagSet<std::uint32_t>::RawMarks;

    Marks Begin(const std::size_t index_bound) {
        if constexpr (raden::kIsDebug) {
            if (leased_) [[unlikely]] {
                throw raden::util::Exception("添字の一意化の作業領域は、前の収集が終わる前に借りられません。");
            }
            leased_ = true;
        }
        if (marks_.Size() < index_bound) [[unlikely]]
            marks_.Resize(index_bound);
        marks_.Clear();
        return marks_.Raw();
    }

    void End() noexcept {
        if constexpr (raden::kIsDebug) leased_ = false;
    }

   private:
    raden::util::EpochFlagSet<std::uint32_t> marks_;
    bool leased_ = false;
};

}  // namespace detail

/**
 * @brief トリガ列の帯か添字の列から、同じ添字を 1 回にまとめ、初出の順に Key で返す範囲。
 * @tparam Key `std::uint32_t` か、`Key::FromIndex(std::uint32_t)` を持つキー。
 * @tparam Elem `InputSlot` (チャネル帯で絞る) か `std::uint32_t` (添字の列)。
 * @note 1 度だけ走査する。走査の間、作業領域を借りる別の範囲を作らないこと (Debug で検査する)。
 */
template <class Key, class Elem>
class DistinctIndices {
   public:
    class Iterator {
       public:
        using value_type = Key;
        using difference_type = std::ptrdiff_t;

        Key operator*() const noexcept {
            if constexpr (std::is_same_v<Key, std::uint32_t>) {
                return IndexOf(*pos_);
            } else {
                return Key::FromIndex(IndexOf(*pos_));
            }
        }
        Iterator& operator++() {
            ++pos_;
            Settle();
            return *this;
        }
        void operator++(int) { ++*this; }
        bool operator==(std::default_sentinel_t) const noexcept { return pos_ == end_; }

       private:
        friend class DistinctIndices;

        static std::uint32_t IndexOf(const Elem& elem) noexcept {
            if constexpr (std::is_same_v<Elem, InputSlot>) {
                return elem.Index();
            } else {
                return elem;
            }
        }

        void Settle() {
            for (; pos_ != end_; ++pos_) {
                if constexpr (std::is_same_v<Elem, InputSlot>) {
                    if (pos_->Channel() - first_ >= count_) continue;
                }
                if (flags_ == nullptr) return;
                const std::uint32_t index = IndexOf(*pos_);
                if constexpr (raden::kIsDebug) {
                    if (!(index < bound_)) [[unlikely]] {
                        throw raden::util::Exception(
                            "添字が一意化の作業領域の上限 (配列・キー空間の大きさ) 以上です。");
                    }
                }
                std::uint32_t& flag = flags_[index];
                if (flag == epoch_) continue;
                flag = epoch_;
                return;
            }
        }

        const Elem* pos_ = nullptr;
        const Elem* end_ = nullptr;
        std::uint32_t first_ = 0;
        std::uint32_t count_ = 0;
        std::uint32_t* flags_ = nullptr;
        std::uint32_t epoch_ = 0;
        std::size_t bound_ = 0;
    };

    DistinctIndices() noexcept = default;
    DistinctIndices(const DistinctIndices&) = delete;
    DistinctIndices& operator=(const DistinctIndices&) = delete;
    ~DistinctIndices()
        requires raden::kIsDebug
    {
        if (scratch_ != nullptr) scratch_->End();
    }
    ~DistinctIndices() = default;

    Iterator begin() const {
        Iterator it = start_;
        it.Settle();
        return it;
    }
    std::default_sentinel_t end() const noexcept { return {}; }

   private:
    friend class TriggerList;

    DistinctIndices(const Elem* data, const std::size_t size, const std::uint32_t first, const std::uint32_t count,
                    const std::size_t index_bound, detail::DistinctIndexScratch* scratch) {
        start_.pos_ = data;
        start_.end_ = data + size;
        start_.first_ = first;
        start_.count_ = count;
        start_.bound_ = index_bound;
        if (scratch == nullptr) return;
        const auto marks = scratch->Begin(index_bound);
        start_.flags_ = marks.flags;
        start_.epoch_ = marks.epoch;
        if constexpr (raden::kIsDebug) scratch_ = scratch;
    }

    Iterator start_;
    detail::DistinctIndexScratch* scratch_ = nullptr;
};
static_assert(raden::kIsDebug || std::is_trivially_destructible_v<DistinctIndices<std::uint32_t, InputSlot>>);

/**
 * @brief ノードのトリガ列。この伝播でノードを起こした購読辺のスロットを、書かれた変数の順に並べる。
 * @invariant 1 試行のトリガ列に同じスロットは 2 度載らない (Debug で NodeRuntimeManager::AddTrigger が検査する)。
 * @note ノード関数の実行中だけ有効。
 */
class TriggerList {
   public:
    /**
     * @brief slots の要素を写さずに指す。
     * @param scratch 添字の一意化の作業領域。作業領域を借りる呼び出し (空でないトリガ列での複数チャネルの帯か、
     *        複数チャネルから集めた空でない添字の列の `DistinctIndicesOf`) をしないなら null でよい。
     */
    TriggerList(const std::vector<InputSlot>& slots, detail::DistinctIndexScratch* scratch) noexcept
        : data_(slots.data()), size_(slots.size()), scratch_(scratch) {}

    const InputSlot* begin() const noexcept { return data_; }
    const InputSlot* end() const noexcept { return data_ + size_; }
    const InputSlot* data() const noexcept { return data_; }
    std::size_t size() const noexcept { return size_; }
    bool empty() const noexcept { return size_ == 0; }
    const InputSlot& operator[](const std::size_t i) const noexcept { return data_[i]; }

    /**
     * @brief チャネル帯 [first, first + count) に届いたスロットの添字を、同じ添字を 1 回にまとめ、トリガ列での初出の
     *        順に返す範囲。
     * @param index_bound 帯の添字の排他的上限 (添字が属する配列・キー空間の大きさ)。
     * @pre 帯のスロットの添字が index_bound 未満であること。
     * @pre 複数チャネルの帯では、範囲を走査し終える前に作業領域を借りる別の範囲を作らないこと。
     * @throws raden::util::Exception (Debug 限定) 複数チャネルの帯で index_bound 以上の添字が届いた場合、
     *   走査の間に作業領域を借りた場合。
     * @complexity O(|トリガ列|)。
     */
    template <class Key = std::uint32_t>
    DistinctIndices<Key, InputSlot> DistinctIndicesIn(const std::uint32_t first, const std::uint32_t count,
                                                      const std::size_t index_bound) const {
        const bool dedup = count != 1 && !empty();
        return {data_, size_, first, count, index_bound, dedup ? scratch_ : nullptr};
    }

    /**
     * @brief count 本のチャネルから集めた添字の列を、同じ添字を 1 回にまとめ、列での初出の順に返す範囲。
     * @param indices 添字の列 (各添字は index_bound 未満)。
     * @param count 列を集めたチャネルの数。1 本なら列に同じ添字が無いので、作業領域を借りない。
     * @param index_bound 添字の排他的上限 (添字が属する配列・キー空間の大きさ)。
     * @pre count が 1 なら、indices に同じ添字が無いこと。
     * @pre count が 1 でなければ、範囲を走査し終える前に作業領域を借りる別の範囲を作らないこと。
     * @throws raden::util::Exception (Debug 限定) count が 1 でなく、index_bound 以上の添字がある場合、走査の
     *   間に作業領域を借りた場合。
     * @complexity O(|indices|)。
     */
    template <class Key = std::uint32_t>
    DistinctIndices<Key, std::uint32_t> DistinctIndicesOf(const std::span<const std::uint32_t> indices,
                                                          const std::uint32_t count,
                                                          const std::size_t index_bound) const {
        const bool dedup = count != 1 && !indices.empty();
        return {indices.data(), indices.size(), 0, 0, index_bound, dedup ? scratch_ : nullptr};
    }

   private:
    const InputSlot* data_;
    std::size_t size_;
    detail::DistinctIndexScratch* scratch_;
};

}  // namespace raden::cbls

#endif  // RADEN_CBLS_TRIGGER_LIST_H
