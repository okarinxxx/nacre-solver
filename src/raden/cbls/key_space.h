#ifndef RADEN_CBLS_KEY_SPACE_H
#define RADEN_CBLS_KEY_SPACE_H

#include <cstddef>

#include "raden/cbls/definition.h"
#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/id_vector.h"
#include "raden/util/strong_id.h"

namespace raden {
namespace testing {
class TestAccessor;
}  // namespace testing

namespace cbls {

class ModelDefinition;

/**
 * @brief モデルが発行する、ID 型 `T` のキー空間 `[0, size())`。
 *
 * 宣言を各 API へ配るための値。発行元の `ModelId` を保持し、別モデルで宣言した空間の混用を検出できる。
 *
 * @invariant `size()` は発行時に確定し、以後不変。`GetModelId()` は発行元モデルを指す。
 */
template <raden::util::StrongIdType T>
class KeySpace {
   public:
    using key_type = T;
    using iterator = raden::util::KeyRangeIterator<T>;
    using const_iterator = iterator;

    KeySpace() = delete;

    [[nodiscard]] std::size_t size() const noexcept { return size_; }

    [[nodiscard]] bool empty() const noexcept { return size_ == 0; }

    /** @brief 範囲外の ID と未定義の ID なら false を返す。 */
    [[nodiscard]] bool contains(const T id) const noexcept { return id.ToIndex() < size_; }

    /**
     * @brief インデックスに対応する ID を返す。
     * @throws raden::util::Exception Debug ビルドで `index >= size()` の場合。
     * @complexity O(1)
     * @note Release ビルドでは検査を行わない。
     */
    [[nodiscard]] T Id(const std::size_t index) const noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            raden::util::CheckInvalid(index, size_);
        }
        return T::FromIndex(index);
    }

    /** @brief 全 ID を昇順に列挙する。 */
    [[nodiscard]] iterator begin() const noexcept { return iterator(0); }

    [[nodiscard]] iterator end() const noexcept { return iterator(size_); }

    [[nodiscard]] ModelId GetModelId() const noexcept { return model_id_; }

    friend bool operator==(const KeySpace<T>&, const KeySpace<T>&) noexcept = default;

   private:
    KeySpace(const std::size_t size, const ModelId model_id) noexcept : size_(size), model_id_(model_id) {}

    friend class ModelDefinition;
    friend class ::raden::testing::TestAccessor;

    std::size_t size_;
    ModelId model_id_;
};

}  // namespace cbls
}  // namespace raden

#endif  // RADEN_CBLS_KEY_SPACE_H
