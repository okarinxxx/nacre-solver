#ifndef RADEN_UTIL_STRONG_ID_H
#define RADEN_UTIL_STRONG_ID_H

#include <boost/functional/hash.hpp>
#include <compare>
#include <cstddef>
#include <functional>
#include <limits>
#include <ostream>
#include <string>
#include <type_traits>

#include "raden/definition.h"

namespace raden::util {

/**
 * @brief タグ型で区別される強い型付けの ID。
 * @tparam Tag 実体化は不要。
 * @invariant `ToIndex() == std::numeric_limits<std::size_t>::max()` のとき未定義、それ以外は有効。
 */
template <typename Tag>
class StrongId {
   public:
    /**
     * @brief 未定義値で構築する。
     */
    constexpr StrongId() = default;

    constexpr explicit StrongId(std::size_t index) noexcept : index_(index) {}

    static constexpr StrongId<Tag> Undefined() noexcept {
        return static_cast<StrongId<Tag>>(std::numeric_limits<std::size_t>::max());
    }

    bool IsUndefined() const noexcept { return index_ == std::numeric_limits<std::size_t>::max(); }

    std::size_t ToIndex() const noexcept { return index_; }

    /**
     * @brief 文字列表現を返す。
     * @return 有効なら十進表記、未定義なら `"Undefined"`。
     */
    std::string ToString() const {
        if (index_ != std::numeric_limits<std::size_t>::max()) {
            return std::to_string(index_);
        } else {
            return "Undefined";
        }
    }

    static StrongId<Tag> FromIndex(std::size_t index) noexcept { return StrongId<Tag>(index); }

    friend bool operator==(const StrongId<Tag>&, const StrongId<Tag>&) noexcept = default;

    friend auto operator<=>(const StrongId<Tag>&, const StrongId<Tag>&) = default;

    friend std::ostream& operator<<(std::ostream& os, const StrongId<Tag>& obj) {
        if (!obj.IsUndefined()) {
            os << obj.ToIndex();
        } else {
            os << "Undefined";
        }
        return os;
    }

   private:
    std::size_t index_ = std::numeric_limits<std::size_t>::max();
};

template <class T>
struct IsStrongId : std::false_type {};

template <class Tag>
struct IsStrongId<StrongId<Tag>> : std::true_type {};

template <class T>
inline constexpr bool IsStrongIdV = IsStrongId<std::remove_cvref_t<T>>::value;

template <class T>
concept StrongIdType = IsStrongIdV<T>;

}  // namespace raden::util

/**
 * @brief `StrongId` の型を 1 行で定義する。
 *
 * 同じスコープにタグ型の名前 (`Name` に `Tag` を付けたもの) を置けない。名前空間の中と関数の中で使える。
 */
#define RADEN_DEFINE_STRONG_ID(Name) \
    struct Name##Tag {};                 \
    using Name = ::raden::util::StrongId<Name##Tag>

namespace std {
template <typename Tag>
struct hash<raden::util::StrongId<Tag>> {
    /**
     * @brief `ToIndex()` のハッシュ値を返す。
     * @complexity O(1)
     */
    std::size_t operator()(const raden::util::StrongId<Tag>& id) const noexcept {
        return std::hash<std::size_t>()(id.ToIndex());
    }
};
}  // namespace std
namespace boost {
template <typename Tag>
struct hash<raden::util::StrongId<Tag>> {
    /**
     * @brief `ToIndex()` のハッシュ値を返す。
     * @complexity O(1)
     */
    std::size_t operator()(const raden::util::StrongId<Tag>& id) const noexcept {
        return boost::hash<std::size_t>()(id.ToIndex());
    }
};
}  // namespace boost

#endif  // RADEN_UTIL_STRONG_ID_H
