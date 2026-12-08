#ifndef NACRE_UTIL_ID_REMAPPER_H
#define NACRE_UTIL_ID_REMAPPER_H

#include <concepts>
#include <cstddef>
#include <map>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

#include "nacre/definition.h"
#include "nacre/util/exception.h"
#include "nacre/util/func.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/strong_id.h"
#include "nacre/util/traits.h"

namespace nacre::util {

namespace detail {

template <class O, class Original>
concept Narrowing = !std::same_as<std::remove_cvref_t<O>, Original> && !nacre::util::NonNarrowingTo<O, Original>;

}  // namespace detail

/**
 * @brief 2 つの ID 型間の双方向マッピングを管理する。
 *
 * 採番済みの変換先 ID 群は `[0, size())` の密なキー空間を成す。
 *
 * @invariant 登録済みの変換元 ID と変換先 ID は全単射に対応する。次に採番する変換先 ID の整数値は `size()` に等しい。
 * @note スレッド安全性: 外部同期が必要。
 */
template <class Original, nacre::util::StrongIdType Remapped>
class IdRemapper {
   public:
    using const_iterator = typename std::map<Original, Remapped>::const_iterator;

    /**
     * @brief 変換元 ID の列から一括構築する。
     *
     * 採番順は `Original` の正準順であり、入力の並び順に依存しない。
     *
     * @param keys 重複は 1 件に畳まれる。
     * @return 未凍結。
     * @throws Exception `Original` が浮動小数点型で keys に NaN を含む場合。
     * @complexity O(N log N) (N は keys の要素数)。
     */
    template <std::ranges::input_range R>
        requires nacre::util::NonNarrowingTo<std::ranges::range_value_t<R>, Original>
    static IdRemapper FromKeys(R&& keys) {
        std::vector<Original> canonical;
        if constexpr (std::ranges::sized_range<R>) {
            canonical.reserve(std::ranges::size(keys));
        }
        for (auto&& key : keys) {
            canonical.push_back(key);
        }
        canonical = nacre::util::Canonicalize(std::move(canonical));

        IdRemapper remapper;
        for (const auto& key : canonical) {
            remapper.Register(key);
        }
        return remapper;
    }

    /**
     * @brief 変換元 ID が登録済みかを判定する。
     * @complexity O(log n)
     */
    bool Contains(const Original& original) const { return to_remapped_.find(original) != to_remapped_.end(); }

    template <class O>
        requires detail::Narrowing<O, Original>
    bool Contains(const O&) const = delete;

    /**
     * @brief 変換元 ID を登録し、対応する変換先 ID を返す。
     *
     * 同一の変換元 ID が既に登録済みの場合は既存の変換先 ID を返す (冪等)。
     * 新規登録時は採番済み件数を変換先 ID として自動採番する。
     *
     * @post `Contains(original)` が `true` となり、`ToRemapped(original)` は返り値と一致する。
     * @throws Exception 凍結済みの場合 (Release でも検査する)。
     * @complexity O(log n)
     */
    const Remapped& Register(const Original& original) {
        if (frozen_) [[unlikely]] {
            throw nacre::util::Exception("凍結済みの IdRemapper には登録できません。original:" +
                                             nacre::util::ToString(original));
        }
        auto [it, inserted] = to_remapped_.emplace(original, Remapped::FromIndex(to_original_.size()));
        if (inserted) {
            to_original_.push_back(original);
        }
        return it->second;
    }

    template <class O>
        requires detail::Narrowing<O, Original>
    const Remapped& Register(const O&) = delete;

    /**
     * @brief 変換元 ID から変換先 ID を取得する。
     * @throws Exception 未登録の場合。
     * @complexity O(log n)
     */
    const Remapped& ToRemapped(const Original& original) const {
        auto it = to_remapped_.find(original);
        if (it != to_remapped_.end()) {
            return it->second;
        }
        throw nacre::util::Exception("ID変換に失敗しました。original:" + nacre::util::ToString(original));
    }

    template <class O>
        requires detail::Narrowing<O, Original>
    const Remapped& ToRemapped(const O&) const = delete;

    /**
     * @brief 欠損を取りうる変換元 ID から変換先 ID を取得する。欠損は欠損のまま返す。
     * @throws Exception `original` が値を持ち、未登録の場合。
     * @complexity O(log n)
     */
    template <std::same_as<Original> O>
    std::optional<Remapped> ToRemapped(const std::optional<O>& original) const {
        if (!original.has_value()) return std::nullopt;
        return ToRemapped(*original);
    }

    /**
     * @brief 変換元 ID から変換先 ID を取得する。未登録でも例外を送出しない。
     * @complexity O(log n)
     */
    std::optional<Remapped> Find(const Original& original) const {
        auto it = to_remapped_.find(original);
        if (it == to_remapped_.end()) return std::nullopt;
        return it->second;
    }

    template <class O>
        requires detail::Narrowing<O, Original>
    std::optional<Remapped> Find(const O&) const = delete;

    /**
     * @brief 変換先 ID から変換元 ID を取得する。
     * @throws Exception 未登録の場合 (Release でも検査する)。
     * @complexity O(1)
     */
    const Original& ToOriginal(const Remapped& remapped) const {
        if (!(remapped.ToIndex() < to_original_.size())) [[unlikely]] {
            throw nacre::util::Exception("ID変換に失敗しました。value:" + nacre::util::ToString(remapped));
        }
        return to_original_[remapped];
    }

    /**
     * @brief 欠損を取りうる変換先 ID から変換元 ID を取得する。欠損は欠損のまま返す。
     * @throws Exception `remapped` が値を持ち、未登録の場合。
     * @complexity O(1)
     */
    template <std::same_as<Remapped> R>
    std::optional<Original> ToOriginal(const std::optional<R>& remapped) const {
        if (!remapped.has_value()) return std::nullopt;
        return ToOriginal(*remapped);
    }

    /**
     * @brief 以後の登録を拒否し、採番済みキー空間を確定させる。
     * @post `IsFrozen()` が `true` となり、`size()` は以後変化しない。
     * @note 既に凍結済みの場合は何もしない (冪等)。
     */
    void Freeze() noexcept { frozen_ = true; }

    bool IsFrozen() const noexcept { return frozen_; }

    std::size_t size() const { return to_remapped_.size(); }

    bool empty() const { return to_remapped_.empty(); }

    /**
     * @brief 全登録を消去し、採番をリセットする。
     * @post 全ペアが削除され、次の `Register()` は 0 から採番する。
     * @throws Exception 凍結済みの場合 (Release でも検査する)。
     * @note `clear()` 前に払い出した変換先 ID は、再 `Register()` の後に `ToOriginal()` で別のペアに解決されうる。
     *       変換先 ID は `clear()` をまたいで単調増加しない。
     */
    void clear() {
        if (frozen_) [[unlikely]] {
            throw nacre::util::Exception("凍結済みの IdRemapper は消去できません。");
        }
        to_remapped_.clear();
        to_original_.clear();
    }

    const_iterator begin() const { return to_remapped_.begin(); }
    const_iterator end() const { return to_remapped_.end(); }

   private:
    std::map<Original, Remapped> to_remapped_;
    nacre::util::IdVector<Remapped, Original> to_original_;
    bool frozen_ = false;
};

}  // namespace nacre::util

#endif  // NACRE_UTIL_ID_REMAPPER_H
