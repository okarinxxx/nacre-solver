#ifndef RADEN_DATA_SCHEMA_H
#define RADEN_DATA_SCHEMA_H

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <numeric>
#include <optional>
#include <ranges>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <unordered_set>
#include <utility>
#include <vector>

#include "raden/data/record.h"
#include "raden/data/report.h"
#include "raden/util/display_format.h"
#include "raden/util/exception.h"
#include "raden/util/id_remapper.h"
#include "raden/util/strong_id.h"
#include "raden/util/traits.h"

namespace raden::data {

namespace detail {

template <std::size_t N>
using KeyText = std::conditional_t<N == 1, std::string, std::array<std::string, N>>;

}  // namespace detail

/**
 * @brief 辞書: 元のキーと密なキーの対応。
 *
 * 1 列のキーなら元のキーは文字列、N 列 (N ≥ 2) の複合キーなら `std::array<std::string, N>` で、
 * 同一性は組の値で決まる。`Dict<K>` と `Dict<K, 1>` は同じ型。
 */
template <raden::util::StrongIdType K, std::size_t N = 1>
using Dict = raden::util::IdRemapper<detail::KeyText<N>, K>;

/**
 * @brief 列の値を辞書へ発行することの印。`Schema::Key` に渡す。
 *
 * `Bind` が行の順に密に採番する。`dict` は未凍結であること。
 */
template <raden::util::StrongIdType K, std::size_t N = 1>
struct Issue {
    Dict<K, N>& dict;
};
template <raden::util::StrongIdType K>
Issue(raden::util::IdRemapper<std::string, K>&) -> Issue<K, 1>;
template <raden::util::StrongIdType K, std::size_t N>
Issue(raden::util::IdRemapper<std::array<std::string, N>, K>&) -> Issue<K, N>;

/**
 * @brief 行・セルが無いときの埋め方。`Table::Column` に渡すと、無いキーを `value` で埋め、`present` の
 *        Replaced (警告) として報告する。
 */
template <class V>
struct Or {
    V value;
};
template <class V>
Or(V) -> Or<V>;

/**
 * @brief 行・セルが無いキーを `std::nullopt` にすることの印。`Table::Column` に渡すと値型が `std::optional`
 *        になり、無いキーは違反にならない。
 */
struct Sparse {};

namespace detail {

template <class V>
std::optional<std::string> DescribeValue(const V& value) {
    if constexpr (raden::util::IsOptionalV<V>) {
        return value ? DescribeValue(*value) : std::nullopt;
    } else if constexpr (std::convertible_to<const V&, std::string_view>) {
        return std::string(std::string_view(value));
    } else if constexpr (std::same_as<V, bool>) {
        return std::string(value ? "true" : "false");
    } else {
        if constexpr (std::floating_point<V>) {
            // 処理系ごとの表記 (-nan(ind) 等) に左右されないよう、非有限値は固定の表記にする
            if (std::isnan(value)) {
                return std::string("nan");
            }
            if (std::isinf(value)) {
                return std::string(value > 0 ? "inf" : "-inf");
            }
        }
        std::array<char, 64> buffer{};
        const auto [ptr, ec] = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value);
        return std::string(buffer.data(), ptr);
    }
}

template <Record T>
std::string DescribeRecord(const T& record) {
    constexpr auto kNames = FieldNames<T>();
    std::string text;
    [&]<std::size_t... I>(std::index_sequence<I...>) {
        ((text +=
          (I == 0 ? "" : ", ") + std::string(kNames[I]) + "=" + DescribeValue(boost::pfr::get<I>(record)).value_or("")),
         ...);
    }(std::make_index_sequence<kFieldCount<T>>{});
    return text;
}

template <Record T>
void ResetField(T& record, std::size_t field) {
    [&]<std::size_t... I>(std::index_sequence<I...>) {
        ((I == field ? (void)(boost::pfr::get<I>(record) = std::remove_cvref_t<decltype(boost::pfr::get<I>(record))>{})
                     : (void)0),
         ...);
    }(std::make_index_sequence<kFieldCount<T>>{});
}

enum class ConditionScope : std::uint8_t {
    Read,
    Value,
    Column,
};

template <class V, class K>
concept KeyComparable = (std::same_as<V, bool> == std::same_as<K, bool>) &&
                        (raden::util::NonNarrowingTo<V, K> || (IntegerFieldValue<V> && IntegerFieldValue<K>));

}  // namespace detail

/**
 * @brief 値が 0 以上であること。欠損は検査しない。
 */
struct NonNegative {
    static constexpr detail::ConditionScope kScope = detail::ConditionScope::Value;

    std::string Id() const { return "non_negative"; }

    std::vector<std::pair<std::string, std::string>> Params() const { return {}; }

    /** @brief 仕様の出力に載せる条件の文を返す。 */
    std::string Describe() const { return "0 以上"; }

    template <class V>
        requires std::is_arithmetic_v<V> && (!std::same_as<V, bool>)
    bool operator()(const V& value) const {
        return value >= V{};
    }
};

/**
 * @brief 値が 0 より大きいこと。欠損は検査しない。
 */
struct Positive {
    static constexpr detail::ConditionScope kScope = detail::ConditionScope::Value;

    std::string Id() const { return "positive"; }

    std::vector<std::pair<std::string, std::string>> Params() const { return {}; }

    /** @brief 仕様の出力に載せる条件の文を返す。 */
    std::string Describe() const { return "0 より大きい"; }

    template <class V>
        requires std::is_arithmetic_v<V> && (!std::same_as<V, bool>)
    bool operator()(const V& value) const {
        return value > V{};
    }
};

/**
 * @brief 値が閉区間 `[lo, hi]` に入ること。欠損は検査しない。
 */
template <class B>
struct Between {
    static constexpr detail::ConditionScope kScope = detail::ConditionScope::Value;

    B lo;
    B hi;

    std::string Id() const { return "between"; }

    std::vector<std::pair<std::string, std::string>> Params() const {
        return {{"lo", detail::DescribeValue(lo).value_or("")}, {"hi", detail::DescribeValue(hi).value_or("")}};
    }

    /** @brief 仕様の出力に載せる条件の文を返す。 */
    std::string Describe() const {
        return detail::DescribeValue(lo).value_or("") + " 以上 " + detail::DescribeValue(hi).value_or("") + " 以下";
    }

    /**
     * @brief 条件を満たすかを判定する。整数どうしは符号の混在でも数学の値で比べる。
     */
    template <class V>
        requires std::totally_ordered_with<V, B> && (std::same_as<V, bool> == std::same_as<B, bool>)
    bool operator()(const V& value) const {
        if constexpr (detail::IntegerFieldValue<V> && detail::IntegerFieldValue<B>) {
            return std::cmp_less_equal(lo, value) && std::cmp_less_equal(value, hi);
        } else {
            return lo <= value && value <= hi;
        }
    }
};

template <class B>
Between(B, B) -> Between<B>;

/**
 * @brief 文字列が空でないこと。欠損は検査しない。
 */
struct NotEmpty {
    static constexpr detail::ConditionScope kScope = detail::ConditionScope::Value;

    std::string Id() const { return "not_empty"; }

    std::vector<std::pair<std::string, std::string>> Params() const { return {}; }

    /** @brief 仕様の出力に載せる条件の文を返す。 */
    std::string Describe() const { return "空でない"; }

    bool operator()(const std::string& value) const { return !value.empty(); }
};

/**
 * @brief 値が与えた集合のいずれかであること。欠損は検査しない。
 *
 * キー集合は構築時にコピーして保持する。
 */
template <ScalarFieldValue K>
class OneOf {
   public:
    static constexpr detail::ConditionScope kScope = detail::ConditionScope::Value;

    OneOf(std::initializer_list<K> values) : keys_(values.begin(), values.end()) {
        std::vector<std::string> texts;
        for (const K& value : values) {
            texts.push_back(detail::DescribeValue(value).value_or(""));
        }
        params_.emplace_back("values", raden::util::detail::JoinDisplayList(texts, texts.size()));
        description_ = "次のいずれか: ";
        for (std::size_t i = 0; i < texts.size(); ++i) {
            description_ += (i == 0 ? "" : ", ") + texts[i];
        }
    }

    /**
     * @brief 親表のキー列から集合を作る。キーが欠損の親は集合に入れない。
     */
    template <std::ranges::input_range R, Record P, class M>
        requires std::ranges::input_range<const R> && std::same_as<std::ranges::range_value_t<R>, P> &&
                 std::same_as<raden::util::UnwrapOptionalT<M>, K>
    OneOf(const R& parents, M P::* key) {
        for (const P& parent : parents) {
            const M& value = parent.*key;
            if constexpr (raden::util::IsOptionalV<M>) {
                if (value) keys_.insert(*value);
            } else {
                keys_.insert(value);
            }
        }
        params_.emplace_back("key", std::string(detail::FieldNames<P>()[detail::FieldIndexOf(key)]));
        description_ = std::string(raden::util::detail::TypeDisplayName<P>()) + " の " +
                       std::string(detail::FieldNames<P>()[detail::FieldIndexOf(key)]) + " にある値";
    }

    std::string Id() const { return "one_of"; }

    /** @brief パラメータ (列挙なら `values`、親表なら `key`) を返す。 */
    std::vector<std::pair<std::string, std::string>> Params() const { return params_; }

    /**
     * @brief 仕様の出力に載せる条件の文を返す。
     * @return 値の列挙から作ったなら `次のいずれか: <値>, <値>, ...`
     *         (渡した順に全ての値を、重複もそのまま、`detail::DescribeValue` の表記で並べる)。
     *         親表のキー列から作ったなら `<親の型の表示名> の <メンバ名> にある値`
     *         (型の表示名は `util::detail::TypeDisplayName`)。
     */
    std::string Describe() const { return description_; }

    /**
     * @brief 条件を満たすかを判定する。要素の型のほうが狭い整数では、その範囲外の値を含まれないと判定する。
     */
    template <class V>
        requires detail::KeyComparable<V, K>
    bool operator()(const V& value) const {
        if constexpr (std::same_as<V, K>) {
            return keys_.contains(value);
        } else if constexpr (raden::util::NonNarrowingTo<V, K>) {
            return keys_.contains(K{value});
        } else {
            return std::in_range<K>(value) && keys_.contains(static_cast<K>(value));
        }
    }

   private:
    std::unordered_set<K> keys_;
    std::vector<std::pair<std::string, std::string>> params_;
    std::string description_;
};

OneOf(std::initializer_list<const char*>) -> OneOf<std::string>;

template <std::ranges::input_range R, class P, class M>
OneOf(const R&, M P::*) -> OneOf<raden::util::UnwrapOptionalT<M>>;

/**
 * @brief 列の中で値が重複しないこと。欠損は検査しない。
 *
 * 最初の出現は採用し、2 件目以降を違反とする。先行する規則で Error になった行の値も出現として数える。
 * 変換できない値が残った行と除外した行は数えない。
 */
struct Unique {
    static constexpr detail::ConditionScope kScope = detail::ConditionScope::Column;

    std::string Id() const { return "unique"; }

    std::vector<std::pair<std::string, std::string>> Params() const { return {}; }

    /** @brief 仕様の出力に載せる条件の文を返す。 */
    std::string Describe() const { return "列の中で重複しない"; }
};

/**
 * @brief 外部キーの条件: 列の値が辞書にあること。欠損は検査しない。
 *
 * 辞書に無い値は `one_of` の Error として報告し、その行は表に含めない。
 */
template <raden::util::StrongIdType K>
class RefersTo {
   public:
    static constexpr detail::ConditionScope kScope = detail::ConditionScope::Value;

    /**
     * @brief 参照先の辞書を設定する。
     * @param dict 正本の変数で、本オブジェクトより長く生存すること。
     */
    explicit RefersTo(const Dict<K>& dict) : dict_(&dict) {}

    explicit RefersTo(const Dict<K>&&) = delete;

    std::string Id() const { return "one_of"; }

    std::vector<std::pair<std::string, std::string>> Params() const { return {}; }

    /** @brief 仕様の出力に載せる条件の文を返す。 */
    std::string Describe() const {
        return "辞書 " + std::string(raden::util::detail::TypeDisplayName<K>()) + " にある";
    }

    bool operator()(const std::string& value) const { return dict_->Contains(value); }

   private:
    const Dict<K>* dict_;
};

/**
 * @brief 外部データのテキストを型として読めること。
 *
 * すべてのメンバに暗黙にかかる。`Fallback` には値・`(const T&) -> M` の関数のほか、変換に失敗した
 * 元のテキストから値を決める `(const FieldText&) -> std::optional<M>` の関数を渡せる
 * (`std::nullopt` は置き換えられず Error)。読み込み済みの行を検証する場合 (`Bind`) は評価されず、
 * この関数も呼ばれない。規則は 1 つのメンバに 1 つまで宣言できる。
 */
struct Readable {
    static constexpr detail::ConditionScope kScope = detail::ConditionScope::Read;

    std::string Id() const { return "readable"; }

    std::vector<std::pair<std::string, std::string>> Params() const { return {}; }

    /** @brief 仕様の出力に載せる条件の文を返す。 */
    std::string Describe() const { return "型として読める"; }
};

namespace detail {

template <class C, class M>
concept FieldCondition =
    requires(const C& condition) {
        { C::kScope } -> std::convertible_to<ConditionScope>;
        { condition.Id() } -> std::convertible_to<std::string>;
        { condition.Params() } -> std::convertible_to<std::vector<std::pair<std::string, std::string>>>;
    } && (C::kScope != ConditionScope::Value || std::predicate<const C&, const raden::util::UnwrapOptionalT<M>&>) &&
    (C::kScope != ConditionScope::Column || requires(const raden::util::UnwrapOptionalT<M>& value) {
        { std::hash<raden::util::UnwrapOptionalT<M>>{}(value) } -> std::convertible_to<std::size_t>;
    });

template <class C>
std::string DescribeCondition(const C& condition) {
    if constexpr (requires {
                      { condition.Describe() } -> std::convertible_to<std::string>;
                  }) {
        return condition.Describe();
    } else {
        std::string text = condition.Id();
        const std::vector<std::pair<std::string, std::string>> params = condition.Params();
        for (std::size_t i = 0; i < params.size(); ++i) {
            text += (i == 0 ? " (" : ", ") + params[i].first + "=" + params[i].second;
        }
        return params.empty() ? text : text + ")";
    }
}

struct NoPendingRule {
    static constexpr bool kIsPending = false;
    static constexpr bool kIsRow = false;
    static constexpr bool kHasDisposition = false;
    static constexpr bool kQuiet = false;
    template <bool, bool>
    using With = NoPendingRule;
};

template <class T, class M, class C, bool kDispositionSet, bool kQuietSet>
struct PendingFieldRule {
    static constexpr bool kIsPending = true;
    static constexpr bool kIsRow = false;
    static constexpr bool kHasDisposition = kDispositionSet;
    static constexpr bool kQuiet = kQuietSet;
    using Member = M;
    using Condition = C;
    template <bool kNextDisposition, bool kNextQuiet>
    using With = PendingFieldRule<T, M, C, kNextDisposition, kNextQuiet>;

    M T::* member;
};

template <bool kDispositionSet, bool kQuietSet>
struct PendingRowRule {
    static constexpr bool kIsPending = true;
    static constexpr bool kIsRow = true;
    static constexpr bool kHasDisposition = kDispositionSet;
    static constexpr bool kQuiet = kQuietSet;
    template <bool kNextDisposition, bool kNextQuiet>
    using With = PendingRowRule<kNextDisposition, kNextQuiet>;
};

template <class P>
concept DispositionUnset = P::kIsPending && !P::kHasDisposition;

template <class P, class T, class V>
concept RowFallback = P::kIsRow && std::invocable<V&, T&> && std::is_void_v<std::invoke_result_t<V&, T&>>;

template <class P, class T, class V>
concept FieldFallback = (!P::kIsRow) && (!std::same_as<typename P::Condition, Unique>) &&
                        ((std::invocable<V&, const T&> &&
                          raden::util::NonNarrowingTo<std::invoke_result_t<V&, const T&>, typename P::Member>) ||
                         (!std::invocable<V&, const T&> && !std::invocable<V&, const FieldText&> &&
                          raden::util::NonNarrowingTo<V, typename P::Member>));

template <class P, class T, class V>
concept TextFallback =
    (!P::kIsRow) && std::same_as<typename P::Condition, Readable> && (!std::invocable<V&, const T&>) &&
    std::invocable<V&, const FieldText&> &&
    raden::util::IsOptionalV<std::remove_cvref_t<std::invoke_result_t<V&, const FieldText&>>> &&
    raden::util::NonNarrowingTo<
        raden::util::UnwrapOptionalT<std::remove_cvref_t<std::invoke_result_t<V&, const FieldText&>>>,
        typename P::Member>;

template <class P, class T, class V>
concept FallbackAllowed =
    DispositionUnset<P> && (RowFallback<P, T, V> || FieldFallback<P, T, V> || TextFallback<P, T, V>);

template <class P>
concept QuietlyAllowed = P::kIsPending && P::kHasDisposition && !P::kQuiet;

template <Record T>
struct RuleEntry {
    ConditionScope scope = ConditionScope::Value;
    std::string id;
    std::optional<std::size_t> field;
    std::vector<std::pair<std::string, std::string>> params;
    Disposition disposition = Disposition::Error;
    bool quiet = false;
    std::function<bool(const T&)> holds;
    std::function<std::function<bool(const T&)>()> start_column;
    std::function<std::optional<std::string>(const T&)> describe;
    std::function<bool(T&, const FieldText&)> fallback;
    std::string condition_text;
    std::string fallback_text;
    std::string note;
    std::source_location location;
};

template <Record T, class M>
class UniqueTracker {
   public:
    explicit UniqueTracker(M T::* member) : member_(member) {}

    bool operator()(const T& record) {
        const M& value = record.*member_;
        if constexpr (raden::util::IsOptionalV<M>) {
            return !value || seen_.insert(*value).second;
        } else {
            return seen_.insert(value).second;
        }
    }

   private:
    M T::* member_;
    std::unordered_set<raden::util::UnwrapOptionalT<M>> seen_;
};

enum class RowState : std::uint8_t {
    Accepted,
    Rejected,
    Unreadable,
    Dropped,
};

template <Record T, raden::util::StrongIdType K>
struct KeyDecl {
    std::vector<std::string_view> fields;
    std::function<std::optional<K>(const T&)> resolve;
    std::function<std::string(const T&)> text;
    std::function<std::string(K)> original_text;
    std::function<std::size_t()> size;
    bool issues = false;
    std::source_location location;
};

template <Record T, std::size_t N>
KeyText<N> KeyOf(const T& record, const std::array<std::string T::*, N>& members) {
    if constexpr (N == 1) {
        return record.*members[0];
    } else {
        KeyText<N> key;
        for (std::size_t i = 0; i < N; ++i) {
            key[i] = record.*members[i];
        }
        return key;
    }
}

template <std::size_t N>
std::string JoinKey(const KeyText<N>& key) {
    if constexpr (N == 1) {
        return key;
    } else {
        std::string text;
        for (std::size_t i = 0; i < N; ++i) {
            text += (i == 0 ? "" : ",") + key[i];
        }
        return text;
    }
}

template <Record T, std::size_t N, raden::util::StrongIdType K>
KeyDecl<T, K> MakeKeyDecl(std::array<std::string T::*, N> members,
                          const raden::util::IdRemapper<KeyText<N>, K>& dict,
                          raden::util::IdRemapper<KeyText<N>, K>* issue, const std::source_location location) {
    KeyDecl<T, K> decl;
    for (std::string T::* member : members) {
        decl.fields.push_back(FieldNames<T>()[FieldIndexOf(member)]);
    }
    decl.resolve = [members, dict = &dict, issue](const T& record) -> std::optional<K> {
        const KeyText<N> key = KeyOf(record, members);
        return issue != nullptr ? std::optional<K>(issue->Register(key)) : dict->Find(key);
    };
    decl.text = [members](const T& record) { return JoinKey<N>(KeyOf(record, members)); };
    decl.original_text = [dict = &dict](const K key) { return JoinKey<N>(dict->ToOriginal(key)); };
    decl.size = [dict = &dict] { return dict->size(); };
    decl.issues = issue != nullptr;
    decl.location = location;
    return decl;
}

template <Record T>
struct AbsentDecl {
    std::size_t field;
    std::function<void(T&)> fill;
    std::optional<FieldText> replaced;
    std::source_location location;
};

inline constexpr std::size_t kMaxKeyCount = 2;

inline constexpr Disposition kUnreadableDisposition = Disposition::Error;

inline constexpr Disposition kUnresolvedKeyDisposition = Disposition::Error;

inline constexpr Disposition kDuplicateKeyDisposition = Disposition::Error;

}  // namespace detail

class SchemaDocument;

/**
 * @brief 行の並びの形の宣言: 各列の条件と違反時の処置。
 *
 * 規則は `Field(メンバ, 条件)` (1 列) と `Row(述語, ID)` (1 行・項目間) で追加し、
 * 直後に `Fallback` / `DropRow` / `Id` / `Quietly` で違反時の扱いを指定する。処置を指定しない規則の
 * 違反は Error になる。
 *
 * 評価では、まず読めないメンバを `Readable` の規則で扱い、次に他の規則を登録順に全行へ
 * 適用する。置き換えた値は後の規則にも反映される。Error の行は後続の規則でも評価するが、
 * 読めないメンバのある行と除外した行は評価しない。
 * 1 行の中の読めないメンバは全てを違反として報告する (報告の順はメンバの宣言順、置き換えの順は
 * `Readable` の規則の登録順)。
 */
template <Record T, class Pending = detail::NoPendingRule, raden::util::StrongIdType... Keys>
class Schema {
    template <Record, class, raden::util::StrongIdType...>
    friend class Schema;
    friend class SchemaDocument;

   public:
    Schema() = default;

    /**
     * @brief 組み立て中の状態が異なる `Schema` から規則を引き継ぐ。
     */
    template <class OtherPending>
        requires(!std::same_as<OtherPending, Pending> && std::same_as<Pending, detail::NoPendingRule>)
    Schema(Schema<T, OtherPending, Keys...> other)
        : entries_(std::move(other.entries_)), keys_(other.keys_), absents_(std::move(other.absents_)) {}

    /**
     * @brief 列を既存の辞書のキーとして宣言する。
     *
     * `Bind` で、列の値を辞書で解決し (無ければ `one_of` の Error)、同じキー (の組) の 2 行目以降は
     * `unique` の Error として報告する。1 回で 1 次元、2 回で 2 次元の表になる。2 次元では、`unique` の
     * 違反の `fields` は両方のキーの列 (複合キーは全部品) を宣言順に並べたもの。組み立て中の状態 (直前の
     * 規則への `Fallback` 等) は捨てる。
     * @param dict 正本の変数で、`Bind` の結果の表より長く生存すること。
     * @param location 仕様の出力が載せる。
     */
    template <raden::util::StrongIdType K>
        requires(sizeof...(Keys) < detail::kMaxKeyCount)
    [[nodiscard]] Schema<T, detail::NoPendingRule, Keys..., K> Key(
        std::string T::* member, const Dict<K>& dict,
        const std::source_location location = std::source_location::current()) && {
        return WithKey(detail::MakeKeyDecl<T, 1, K>({member}, dict, nullptr, location));
    }

    template <raden::util::StrongIdType K>
        requires(sizeof...(Keys) < detail::kMaxKeyCount)
    Schema<T, detail::NoPendingRule, Keys..., K> Key(
        std::string T::*, const Dict<K>&&, std::source_location = std::source_location::current()) && = delete;

    /**
     * @brief N 列 (N ≥ 2) の組を既存の辞書のキーとして宣言する (複合キー)。
     *
     * 組の値で解決し (無ければ `one_of` の Error)、同じ組の 2 行目以降は `unique` の Error。違反の
     * `fields` は全部品、`actual` は部品を "," で連結した表記 (部品に "," を含む値では表記だけが曖昧に
     * なる。同一性は組の値で決まる)。他は 1 列の `Key` と同じ。
     * @param dict 正本の変数で、`Bind` の結果の表より長く生存すること。
     * @param location 仕様の出力が載せる。
     */
    template <raden::util::StrongIdType K, std::size_t N>
        requires(sizeof...(Keys) < detail::kMaxKeyCount && N >= 2)
    [[nodiscard]] Schema<T, detail::NoPendingRule, Keys..., K> Key(
        std::string T::* const (&members)[N], const raden::util::IdRemapper<std::array<std::string, N>, K>& dict,
        const std::source_location location = std::source_location::current()) && {
        return WithKey(detail::MakeKeyDecl<T, N, K>(std::to_array(members), dict, nullptr, location));
    }

    template <raden::util::StrongIdType K, std::size_t N>
        requires(sizeof...(Keys) < detail::kMaxKeyCount && N >= 2)
    Schema<T, detail::NoPendingRule, Keys..., K> Key(
        std::string T::* const (&)[N], const raden::util::IdRemapper<std::array<std::string, N>, K>&&,
        std::source_location = std::source_location::current()) && = delete;

    /**
     * @brief N 列 (N ≥ 2) の組を辞書へ発行するキーとして宣言する (複合キー)。
     *
     * `Bind` が組の値で行の順に密に採番する。他は既存の辞書で解決する複合キーの `Key` と同じ。
     * @param location 仕様の出力が載せる。
     */
    template <raden::util::StrongIdType K, std::size_t N>
        requires(sizeof...(Keys) < detail::kMaxKeyCount && N >= 2)
    [[nodiscard]] Schema<T, detail::NoPendingRule, Keys..., K> Key(
        std::string T::* const (&members)[N], Issue<K, N> issue,
        const std::source_location location = std::source_location::current()) && {
        return WithKey(detail::MakeKeyDecl<T, N, K>(std::to_array(members), issue.dict, &issue.dict, location));
    }

    /**
     * @brief 列を辞書へ発行するキーとして宣言する。
     *
     * `Bind` が行の順に密に採番する (同じキーの 2 行目以降は `unique` の Error で採番しない)。
     * 他は既存の辞書で解決する `Key` と同じ。
     * @param location 仕様の出力が載せる。
     */
    template <raden::util::StrongIdType K>
        requires(sizeof...(Keys) < detail::kMaxKeyCount)
    [[nodiscard]] Schema<T, detail::NoPendingRule, Keys..., K> Key(
        std::string T::* member, Issue<K> issue,
        const std::source_location location = std::source_location::current()) && {
        return WithKey(detail::MakeKeyDecl<T, 1, K>({member}, issue.dict, &issue.dict, location));
    }

    /**
     * @brief 宣言したキーを宣言順に返す。
     */
    const std::tuple<detail::KeyDecl<T, Keys>...>& KeyDecls() const noexcept { return keys_; }

    /**
     * @brief メンバに対応する列が外部データに無いとき、全ての行をその値で埋めると宣言する。
     *
     * io 層の `ReadCsv` / `ReadDb` が列の対応付けで使う。埋めたときは、出どころごと・メンバごとに `present` の
     * Replaced (警告) を 1 件報告する (行は無し、元の値は欠損)。列があれば宣言は使わず、列はあるが空欄のセル
     * は宣言で埋めない。宣言の無いメンバの列が無いことは、読み込みそのものの失敗になる。
     * 組み立て中の状態 (直前の規則への `Fallback` 等) は捨てる。
     * @param location 仕様の出力が載せる。
     * @throws raden::util::Exception 同じメンバに既に `Absent` を宣言している場合。
     */
    template <FieldValue M, class V>
        requires raden::util::NonNarrowingTo<V, M>
    [[nodiscard]] Schema<T, detail::NoPendingRule, Keys...> Absent(
        M T::* member, Or<V> fill, const std::source_location location = std::source_location::current()) && {
        detail::AbsentDecl<T> decl{.field = detail::FieldIndexOf(member),
                                   .fill = [member, value = fill.value](T& record) { record.*member = value; },
                                   .replaced = detail::DescribeValue(M(fill.value)),
                                   .location = location};
        return WithAbsent(std::move(decl));
    }

    /**
     * @brief `std::optional` のメンバに対応する列が外部データに無いとき、全ての行を `std::nullopt` にすると宣言する。
     *
     * 報告はしない。他は `Or` を渡す `Absent` と同じ。
     * @param location 仕様の出力が載せる。
     * @throws raden::util::Exception 同じメンバに既に `Absent` を宣言している場合。
     */
    template <FieldValue M>
        requires raden::util::IsOptionalV<M>
    [[nodiscard]] Schema<T, detail::NoPendingRule, Keys...> Absent(
        M T::* member, Sparse, const std::source_location location = std::source_location::current()) && {
        detail::AbsentDecl<T> decl{.field = detail::FieldIndexOf(member),
                                   .fill = [member](T& record) { (record.*member).reset(); },
                                   .replaced = std::nullopt,
                                   .location = location};
        return WithAbsent(std::move(decl));
    }

    /**
     * @brief 列が無いときの埋め方の宣言を宣言順に返す。
     */
    std::span<const detail::AbsentDecl<T>> AbsentDecls() const noexcept { return absents_; }

    /**
     * @brief 1 列の値に対する規則を追加する。
     * @param condition 欠損 (`std::nullopt`) は検査しない。
     * @param location 仕様の出力が載せる。
     * @return 仕様の出力の条件の文は、条件が `Describe()` を持てばその戻り値、持たなければ `<ID>` (パラメータが
     *         あれば `<ID> (<名>=<値>, ...)`)。
     * @throws raden::util::Exception 条件が `Readable` で、同じメンバに既に `Readable` の規則を宣言している場合。
     */
    template <FieldValue M, class C>
        requires detail::FieldCondition<C, M>
    [[nodiscard]] Schema<T, detail::PendingFieldRule<T, M, C, false, false>, Keys...> Field(
        M T::* member, C condition, const std::source_location location = std::source_location::current()) && {
        if constexpr (C::kScope == detail::ConditionScope::Read) {
            if (FindReadableRule(detail::FieldIndexOf(member)) != nullptr) {
                throw raden::util::Exception("型として読める規則 (Readable) が重複しています。field:" +
                                                 std::string(detail::FieldNames<T>()[detail::FieldIndexOf(member)]));
            }
        }
        detail::RuleEntry<T> entry;
        entry.scope = C::kScope;
        entry.id = condition.Id();
        entry.field = detail::FieldIndexOf(member);
        entry.params = condition.Params();
        entry.describe = MakeDescribe(member);
        entry.condition_text = detail::DescribeCondition(condition);
        entry.location = location;
        if constexpr (C::kScope == detail::ConditionScope::Value) {
            entry.holds = MakeValueHolds(member, std::move(condition));
        } else if constexpr (C::kScope == detail::ConditionScope::Column) {
            entry.start_column = MakeColumnStarter(member);
        }
        return Append(std::move(entry), detail::PendingFieldRule<T, M, C, false, false>{.member = member});
    }

    /**
     * @brief 1 列の値に対する、利用者定義の条件の規則を追加する。
     * @param predicate メンバの値を欠損も含めてそのまま受け取る。
     * @param location 仕様の出力が載せる。
     * @return 仕様の出力の条件の文は `利用者定義の条件`。
     */
    template <FieldValue M, std::predicate<const M&> F>
    [[nodiscard]] Schema<T, detail::PendingFieldRule<T, M, void, false, false>, Keys...> Field(
        M T::* member, F predicate, std::string id,
        const std::source_location location = std::source_location::current()) && {
        detail::RuleEntry<T> entry;
        entry.id = std::move(id);
        entry.field = detail::FieldIndexOf(member);
        entry.describe = MakeDescribe(member);
        entry.condition_text = kUserConditionText;
        entry.location = location;
        entry.holds = [member, predicate = std::move(predicate)](const T& record) {
            return static_cast<bool>(predicate(record.*member));
        };
        return Append(std::move(entry), detail::PendingFieldRule<T, M, void, false, false>{.member = member});
    }

    /**
     * @brief 1 行の中の項目間の規則を追加する。
     * @param location 仕様の出力が載せる。
     * @return 仕様の出力の条件の文は `利用者定義の条件`。
     */
    template <std::predicate<const T&> F>
    [[nodiscard]] Schema<T, detail::PendingRowRule<false, false>, Keys...> Row(
        F predicate, std::string id, const std::source_location location = std::source_location::current()) && {
        detail::RuleEntry<T> entry;
        entry.id = std::move(id);
        entry.describe = [](const T& record) { return std::optional<std::string>(detail::DescribeRecord(record)); };
        entry.condition_text = kUserConditionText;
        entry.location = location;
        entry.holds = [predicate = std::move(predicate)](const T& record) {
            return static_cast<bool>(predicate(record));
        };
        return Append(std::move(entry), detail::PendingRowRule<false, false>{});
    }

    /**
     * @brief 直前の規則に違反した値を置き換えて続行する (処置 Replaced)。
     *
     * 置き換えた後も同じ規則に違反する場合は Error になる。
     * `Readable` の規則で、元のテキストを受ける関数が `std::nullopt` を返した値は置き換えられず Error のまま、
     * 違反は置き換えた値 (`Violation::replaced`) を持たない。その行は後続の規則で評価しない。
     * `Readable` の規則の `(const T&)` の関数が同じ行の他の読めないメンバを読むと、`Readable` の規則の
     * 登録順で先に置き換えたメンバはその値、それ以外は値初期化の値が見える (メンバの宣言順に依らない)。
     * @return 仕様の出力の置き換えの表記は、値なら `'<値>'` (値は `detail::DescribeValue` の表記。欠損なら
     *         `欠損`)、`(const T&)` の関数なら `関数で決めた値`、元のテキストを受ける関数なら
     *         `元のテキストから関数で決めた値`、`Row` の規則の関数なら `関数で直した行`。
     */
    template <class V>
        requires detail::FallbackAllowed<Pending, T, V>
    [[nodiscard]] Schema<T, typename Pending::template With<true, false>, Keys...> Fallback(V replacement) && {
        entries_.back().disposition = Disposition::Replaced;
        entries_.back().fallback_text = FallbackText(replacement);
        entries_.back().fallback = MakeFallback(std::move(replacement));
        return Advance<typename Pending::template With<true, false>>();
    }

    /**
     * @brief 直前の規則に違反した行を除いて続行する (処置 Dropped)。
     */
    [[nodiscard]] Schema<T, typename Pending::template With<true, false>, Keys...> DropRow() &&
        requires detail::DispositionUnset<Pending>
    {
        entries_.back().disposition = Disposition::Dropped;
        return Advance<typename Pending::template With<true, false>>();
    }

    /**
     * @brief 直前の規則の Replaced / Dropped を一覧に記録せず、件数だけを数える。
     *
     * 置き換えても違反が残った Error は記録する。
     */
    [[nodiscard]] Schema<T, typename Pending::template With<true, true>, Keys...> Quietly() &&
        requires detail::QuietlyAllowed<Pending>
    {
        entries_.back().quiet = true;
        return Advance<typename Pending::template With<true, true>>();
    }

    /**
     * @brief 直前の規則に、仕様の出力に載せる人向けの説明を添える。
     * @param note もう一度呼ぶと置き換える。
     */
    [[nodiscard]] Schema Note(std::string note) &&
        requires Pending::kIsPending
    {
        entries_.back().note = std::move(note);
        return std::move(*this);
    }

    /**
     * @brief 直前の規則の ID を指定する (客先指定のエラーコード等)。
     */
    [[nodiscard]] Schema Id(std::string id) &&
        requires(Pending::kIsPending) {
            entries_.back().id = std::move(id);
            return std::move(*this);
        }

        /**
         * @brief 外部データから変換した行に規則を当て、採用した行を返す。
         *
         * 違反は sink に積む (出どころは sink が付ける)。
         * @return 入力の順。Error・Dropped の行は含まない。
         * @post `Readable` の規則を除けば、採用した行と積んだ違反は、読んだ行へ同じ形の宣言で `Bind` した結果と同じ
         *       になる。
         */
        std::vector<T> CheckDecoded(std::vector<detail::DecodedRow<T>> decoded, const Sink& sink) const {
        std::vector<detail::RowState> states(decoded.size(), detail::RowState::Accepted);
        Evaluate(decoded, states, sink);
        std::vector<T> accepted;
        for (std::size_t row = 0; row < decoded.size(); ++row) {
            if (states[row] == detail::RowState::Accepted) {
                accepted.push_back(std::move(decoded[row].record));
            }
        }
        return accepted;
    }

    /**
     * @brief 行に規則を当て、行の状態を更新する。
     *
     * キーで Error になった行 (`Rejected`) も規則は評価する。
     * @param decoded 置き換えが反映される。
     */
    void Evaluate(std::vector<detail::DecodedRow<T>>& decoded, std::vector<detail::RowState>& states,
                  const Sink& sink) const {
        for (std::size_t row = 0; row < decoded.size(); ++row) {
            detail::DecodedRow<T>& decoded_row = decoded[row];
            const std::vector<detail::FieldFailure>& failures = decoded_row.failures;
            std::vector<const detail::RuleEntry<T>*> rules;
            for (const detail::FieldFailure& failure : failures) {
                rules.push_back(FindReadableRule(failure.field));
                detail::ResetField(decoded_row.record, failure.field);
            }

            const auto registration_index = [&](std::size_t i) {
                return rules[i] == nullptr ? entries_.size() : static_cast<std::size_t>(rules[i] - entries_.data());
            };
            std::vector<std::size_t> order(failures.size());
            std::iota(order.begin(), order.end(), std::size_t{0});
            std::ranges::stable_sort(order, {}, registration_index);
            std::vector<std::optional<FieldText>> replaced(failures.size());
            for (const std::size_t i : order) {
                const detail::RuleEntry<T>* rule = rules[i];
                if (rule != nullptr && rule->disposition == Disposition::Replaced &&
                    rule->fallback(decoded_row.record, failures[i].text)) {
                    replaced[i].emplace(rule->describe(decoded_row.record));
                }
            }

            for (std::size_t i = 0; i < failures.size(); ++i) {
                Violation violation = MakeViolation(decoded_row, row, rules[i], failures[i].field);
                violation.actual = failures[i].text;
                if (violation.disposition == Disposition::Replaced) {
                    if (replaced[i]) {
                        violation.replaced = std::move(replaced[i]);
                    } else {
                        violation.disposition = Disposition::Error;
                    }
                }
                if (!violation.replaced && states[row] != detail::RowState::Dropped) {
                    states[row] = violation.disposition == Disposition::Dropped ? detail::RowState::Dropped
                                                                                : detail::RowState::Unreadable;
                }
                const bool quiet = rules[i] != nullptr && rules[i]->quiet;
                sink.Add(std::move(violation), quiet);
            }
        }

        for (const detail::RuleEntry<T>& rule : entries_) {
            if (EvaluationStage(rule) == kReadStage) {
                continue;
            }
            std::function<bool(const T&)> holds =
                rule.scope == detail::ConditionScope::Column ? rule.start_column() : rule.holds;
            for (std::size_t row = 0; row < decoded.size(); ++row) {
                const bool evaluated =
                    states[row] == detail::RowState::Accepted || states[row] == detail::RowState::Rejected;
                T& record = decoded[row].record;
                if (!evaluated || holds(record)) {
                    continue;
                }
                Violation violation = MakeViolation(decoded[row], row, &rule, rule.field);
                violation.actual = rule.describe(record);
                if (violation.disposition == Disposition::Replaced) {
                    rule.fallback(record, std::nullopt);
                    violation.replaced.emplace(rule.describe(record));
                    if (!holds(record)) {
                        violation.disposition = Disposition::Error;
                    }
                }
                if (violation.disposition == Disposition::Error) {
                    states[row] = detail::RowState::Rejected;
                } else if (violation.disposition == Disposition::Dropped) {
                    states[row] = detail::RowState::Dropped;
                }
                sink.Add(std::move(violation), rule.quiet);
            }
        }
    }

   private:
    static constexpr int kReadStage = 0;

    static constexpr int EvaluationStage(const detail::RuleEntry<T>& rule) noexcept {
        return rule.scope == detail::ConditionScope::Read ? kReadStage : kReadStage + 1;
    }

    static constexpr std::string_view kUserConditionText = "利用者定義の条件";

    template <class V>
    static std::string FallbackText(V& replacement) {
        if constexpr (Pending::kIsRow) {
            return "関数で直した行";
        } else if constexpr (std::invocable<V&, const T&>) {
            return "関数で決めた値";
        } else if constexpr (std::invocable<V&, const FieldText&>) {
            return "元のテキストから関数で決めた値";
        } else {
            using M = typename Pending::Member;
            const std::optional<std::string> text = detail::DescribeValue(M(replacement));
            return text ? "'" + *text + "'" : std::string("欠損");
        }
    }

    Schema(std::vector<detail::RuleEntry<T>> entries, std::tuple<detail::KeyDecl<T, Keys>...> keys, Pending pending,
           std::vector<detail::AbsentDecl<T>> absents)
        : entries_(std::move(entries)), keys_(keys), absents_(std::move(absents)), pending_(pending) {}

    template <raden::util::StrongIdType K>
    Schema<T, detail::NoPendingRule, Keys..., K> WithKey(detail::KeyDecl<T, K> decl) {
        return Schema<T, detail::NoPendingRule, Keys..., K>(std::move(entries_),
                                                            std::tuple_cat(keys_, std::make_tuple(decl)),
                                                            detail::NoPendingRule{}, std::move(absents_));
    }

    Schema<T, detail::NoPendingRule, Keys...> WithAbsent(detail::AbsentDecl<T> decl) {
        for (const detail::AbsentDecl<T>& existing : absents_) {
            if (existing.field == decl.field) {
                throw raden::util::Exception("列が無いときの宣言 (Absent) が重複しています。field:" +
                                                 std::string(detail::FieldNames<T>()[decl.field]));
            }
        }
        absents_.push_back(std::move(decl));
        return Schema<T, detail::NoPendingRule, Keys...>(std::move(entries_), keys_, detail::NoPendingRule{},
                                                         std::move(absents_));
    }

    template <class Next>
    Schema<T, Next, Keys...> Append(detail::RuleEntry<T> entry, Next next) {
        entries_.push_back(std::move(entry));
        return Schema<T, Next, Keys...>(std::move(entries_), keys_, next, std::move(absents_));
    }

    template <class Next>
    Schema<T, Next, Keys...> Advance() {
        if constexpr (Pending::kIsRow) {
            return Schema<T, Next, Keys...>(std::move(entries_), keys_, Next{}, std::move(absents_));
        } else {
            return Schema<T, Next, Keys...>(std::move(entries_), keys_, Next{.member = pending_.member},
                                            std::move(absents_));
        }
    }

    template <class M>
    static std::function<std::optional<std::string>(const T&)> MakeDescribe(M T::* member) {
        return [member](const T& record) { return detail::DescribeValue(record.*member); };
    }

    template <class M, class C>
    static std::function<bool(const T&)> MakeValueHolds(M T::* member, C condition) {
        return [member, condition = std::move(condition)](const T& record) {
            const M& value = record.*member;
            if constexpr (raden::util::IsOptionalV<M>) {
                return !value || static_cast<bool>(condition(*value));
            } else {
                return static_cast<bool>(condition(value));
            }
        };
    }

    template <class M>
    static std::function<std::function<bool(const T&)>()> MakeColumnStarter(M T::* member) {
        return [member] { return std::function<bool(const T&)>(detail::UniqueTracker<T, M>(member)); };
    }

    template <class V>
    std::function<bool(T&, const FieldText&)> MakeFallback(V replacement) const {
        if constexpr (Pending::kIsRow) {
            return [replacement = std::move(replacement)](T& record, const FieldText&) mutable {
                replacement(record);
                return true;
            };
        } else {
            using M = typename Pending::Member;
            M T::* member = pending_.member;
            if constexpr (std::invocable<V&, const T&>) {
                return [member, replacement = std::move(replacement)](T& record, const FieldText&) mutable {
                    record.*member = replacement(std::as_const(record));
                    return true;
                };
            } else if constexpr (std::invocable<V&, const FieldText&>) {
                return [member, replacement = std::move(replacement)](T& record, const FieldText& text) mutable {
                    auto value = replacement(text);
                    if (!value) {
                        return false;
                    }
                    record.*member = std::move(*value);
                    return true;
                };
            } else {
                return [member, replacement = std::move(replacement)](T& record, const FieldText&) {
                    record.*member = replacement;
                    return true;
                };
            }
        }
    }

    const detail::RuleEntry<T>* FindReadableRule(std::size_t field) const {
        for (const detail::RuleEntry<T>& rule : entries_) {
            if (rule.scope == detail::ConditionScope::Read && rule.field == field) {
                return &rule;
            }
        }
        return nullptr;
    }

    static Violation MakeViolation(const detail::DecodedRow<T>& decoded, std::size_t row,
                                   const detail::RuleEntry<T>* rule, std::optional<std::size_t> field) {
        Violation violation{
            .row = row,
            .source_line = decoded.source_line,
            .rule_id = rule != nullptr ? rule->id : Readable{}.Id(),
            .fields = {},
            .actual = std::nullopt,
            .replaced = std::nullopt,
            .disposition = rule != nullptr ? rule->disposition : detail::kUnreadableDisposition,
            .params = rule != nullptr ? rule->params : std::vector<std::pair<std::string, std::string>>{}};
        if (field) {
            violation.fields.emplace_back(detail::FieldNames<T>()[*field]);
        }
        return violation;
    }

    std::vector<detail::RuleEntry<T>> entries_;
    [[no_unique_address]] std::tuple<detail::KeyDecl<T, Keys>...> keys_{};
    std::vector<detail::AbsentDecl<T>> absents_;
    [[no_unique_address]] Pending pending_{};
};

}  // namespace raden::data

#endif  // RADEN_DATA_SCHEMA_H
