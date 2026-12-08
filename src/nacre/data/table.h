#ifndef NACRE_DATA_TABLE_H
#define NACRE_DATA_TABLE_H

#include <array>
#include <concepts>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "nacre/data/record.h"
#include "nacre/data/report.h"
#include "nacre/data/schema.h"
#include "nacre/util/id_remapper.h"
#include "nacre/util/id_vector.h"
#include "nacre/util/strong_id.h"
#include "nacre/util/traits.h"

namespace nacre::data {

namespace detail {

template <class M, class K>
struct Resolved;
template <class K>
struct Resolved<std::string, K> {
    using type = K;
};
template <class K>
struct Resolved<std::optional<std::string>, K> {
    using type = std::optional<K>;
};
template <class M, class K>
using ResolvedT = typename Resolved<M, K>::type;

template <class M>
concept KeyColumn = std::same_as<nacre::util::UnwrapOptionalT<M>, std::string>;

template <class F, class Row>
concept Projection = std::invocable<F, const Row&> && !std::is_member_pointer_v<F>;
template <class F, class Row>
using ProjectedT = std::remove_cvref_t<std::invoke_result_t<F, const Row&>>;

inline Violation MissingViolation(const std::vector<std::string_view>& fields, std::string key,
                                  std::optional<FieldText> replaced) {
    const Disposition disposition = replaced ? Disposition::Replaced : Disposition::Error;
    return Violation{.row = std::nullopt,
                     .source_line = std::nullopt,
                     .rule_id = "present",
                     .fields = std::vector<std::string>(fields.begin(), fields.end()),
                     .actual = std::move(key),
                     .replaced = std::move(replaced),
                     .disposition = disposition,
                     .params = {}};
}

inline Violation UnresolvedViolation(std::size_t row, const std::vector<std::string_view>& fields, std::string value) {
    return Violation{.row = row,
                     .source_line = std::nullopt,
                     .rule_id = "one_of",
                     .fields = std::vector<std::string>(fields.begin(), fields.end()),
                     .actual = std::move(value),
                     .replaced = std::nullopt,
                     .disposition = kUnresolvedKeyDisposition,
                     .params = {}};
}

template <Record T, nacre::util::StrongIdType K>
std::optional<K> ResolveKey(const KeyDecl<T, K>& decl, std::size_t row, const T& record, const Sink& sink) {
    const std::optional<K> key = decl.resolve(record);
    if (!key) {
        sink.Add(UnresolvedViolation(row, decl.fields, decl.text(record)));
    }
    return key;
}

template <Record Row, KeyColumn M, nacre::util::StrongIdType K2>
std::vector<ResolvedT<M, K2>> ResolveColumn(const std::vector<Row>& rows, const std::vector<std::size_t>& input_index,
                                            M Row::* member, const Dict<K2>& dict, const Sink& sink) {
    std::vector<ResolvedT<M, K2>> resolved(rows.size());
    const std::string_view field = FieldNames<Row>()[FieldIndexOf(member)];
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const M& value = rows[i].*member;
        if constexpr (nacre::util::IsOptionalV<M>) {
            if (!value) {
                continue;
            }
            const std::optional<K2> key = dict.Find(*value);
            if (!key) {
                sink.Add(UnresolvedViolation(input_index[i], {field}, *value));
            }
            resolved[i] = key;
        } else {
            const std::optional<K2> key = dict.Find(value);
            if (!key) {
                sink.Add(UnresolvedViolation(input_index[i], {field}, value));
                continue;
            }
            resolved[i] = *key;
        }
    }
    return resolved;
}

template <Record Row, KeyColumn M, nacre::util::StrongIdType K2, class F>
auto GroupRows(const std::vector<Row>& rows, const std::vector<std::size_t>& input_index, M Row::* member,
               const Dict<K2>& dict, const Sink& sink, F make) {
    using V = std::remove_cvref_t<std::invoke_result_t<F, std::size_t>>;
    nacre::util::IdVector<K2, std::vector<V>> groups(dict.size());
    const std::string_view field = FieldNames<Row>()[FieldIndexOf(member)];
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const std::string* text = nullptr;
        if constexpr (nacre::util::IsOptionalV<M>) {
            if (!(rows[i].*member)) {
                continue;
            }
            text = &*(rows[i].*member);
        } else {
            text = &(rows[i].*member);
        }
        const std::optional<K2> key = dict.Find(*text);
        if (!key) {
            sink.Add(UnresolvedViolation(input_index[i], {field}, *text));
            continue;
        }
        groups[*key].push_back(make(i));
    }
    return groups;
}

template <Record Row, std::size_t N, nacre::util::StrongIdType K2>
std::vector<std::optional<K2>> ResolveParts(const std::vector<Row>& rows, const std::vector<std::size_t>& input_index,
                                            const std::array<std::string Row::*, N>& members,
                                            const nacre::util::IdRemapper<KeyText<N>, K2>& dict, const Sink& sink) {
    std::vector<std::string_view> fields;
    for (std::string Row::* member : members) {
        fields.push_back(FieldNames<Row>()[FieldIndexOf(member)]);
    }
    std::vector<std::optional<K2>> resolved(rows.size());
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const KeyText<N> key = KeyOf(rows[i], members);
        resolved[i] = dict.Find(key);
        if (!resolved[i]) {
            sink.Add(UnresolvedViolation(input_index[i], fields, JoinKey<N>(key)));
        }
    }
    return resolved;
}

template <Record Row, std::size_t N, nacre::util::StrongIdType K2, class F>
auto GroupRowsBy(const std::vector<Row>& rows, const std::vector<std::size_t>& input_index,
                 const std::array<std::string Row::*, N>& members,
                 const nacre::util::IdRemapper<KeyText<N>, K2>& dict, const Sink& sink, F make) {
    using V = std::remove_cvref_t<std::invoke_result_t<F, std::size_t>>;
    nacre::util::IdVector<K2, std::vector<V>> groups(dict.size());
    const std::vector<std::optional<K2>> resolved = ResolveParts(rows, input_index, members, dict, sink);
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (resolved[i]) {
            groups[*resolved[i]].push_back(make(i));
        }
    }
    return groups;
}

}  // namespace detail

/**
 * @brief 行の並びを形の宣言に結び付けた表 (`Bind` の結果)。
 *
 * 採用した行を所有し、報告への受け口 (`Sink`。出どころを含む) と宣言した辞書を参照する。
 * @note 報告と辞書より先に破棄すること。報告より長く生きた表は報告の破棄時に abort になるが、
 *       辞書の寿命は検査しない。
 */
template <Record Row, nacre::util::StrongIdType... Keys>
class Table;

template <Record Row>
class Table<Row> {
   public:
    /**
     * @brief 採用した行と報告先を設定する。
     * @param rows 入力の順に並ぶ。
     * @param input_index rows の各行の入力での位置。
     */
    Table(std::vector<Row> rows, std::vector<std::size_t> input_index, const Sink& sink)
        : rows_(std::move(rows)), input_index_(std::move(input_index)), sink_(sink) {}

    /**
     * @brief 採用した行を入力の順に返す。
     * @return Error・Dropped の行は含まない。
     */
    const std::vector<Row>& Rows() const noexcept { return rows_; }

    /**
     * @brief 外部キーの列で行を束ねる (1:N)。
     *
     * 参照先のキーごとに、それを指す行を行の順に並べる。指す行の無いキーは空 (違反ではない)。
     * 辞書に無い値は `one_of` の Error で、その行はどの束にも入らない。`std::optional<std::string>` の
     * 列は、欠損の行をどの束にも入れず違反にしない。
     */
    template <detail::KeyColumn M, nacre::util::StrongIdType K2>
    nacre::util::IdVector<K2, std::vector<Row>> Groups(M Row::* member, const Dict<K2>& dict) const {
        return detail::GroupRows(rows_, input_index_, member, dict, sink_, [&](std::size_t i) { return rows_[i]; });
    }

    /**
     * @brief 外部キーの列で行を束ね、各行を射影した値の列にする。他は射影の無い `Groups` と同じ。
     */
    template <detail::KeyColumn M, nacre::util::StrongIdType K2, detail::Projection<Row> F>
    nacre::util::IdVector<K2, std::vector<detail::ProjectedT<F, Row>>> Groups(M Row::* member, const Dict<K2>& dict,
                                                                                  F projection) const {
        return detail::GroupRows(rows_, input_index_, member, dict, sink_,
                                 [&](std::size_t i) { return projection(rows_[i]); });
    }

    /**
     * @brief 複合の外部キー (N 列の組) で行を束ねる (1:N)。
     *
     * 組が辞書に無い行は `one_of` の Error (全部品、"," 連結の表記) で、どの束にも入らない。
     * 他は 1 列の `Groups` と同じ。
     */
    template <nacre::util::StrongIdType K2, std::size_t N>
        requires(N >= 2)
    nacre::util::IdVector<K2, std::vector<Row>> Groups(
        std::string Row::* const (&members)[N],
        const nacre::util::IdRemapper<std::array<std::string, N>, K2>& dict) const {
        return detail::GroupRowsBy(rows_, input_index_, std::to_array(members), dict, sink_,
                                   [&](std::size_t i) { return rows_[i]; });
    }

    /**
     * @brief 複合の外部キーで行を束ね、各行を射影した値の列にする。他は射影の無い `Groups` と同じ。
     */
    template <nacre::util::StrongIdType K2, std::size_t N, detail::Projection<Row> F>
        requires(N >= 2)
    nacre::util::IdVector<K2, std::vector<detail::ProjectedT<F, Row>>> Groups(
        std::string Row::* const (&members)[N], const nacre::util::IdRemapper<std::array<std::string, N>, K2>& dict,
        F projection) const {
        return detail::GroupRowsBy(rows_, input_index_, std::to_array(members), dict, sink_,
                                   [&](std::size_t i) { return projection(rows_[i]); });
    }

   private:
    std::vector<Row> rows_;
    std::vector<std::size_t> input_index_;
    Sink sink_;
};

template <Record Row, nacre::util::StrongIdType K>
class Table<Row, K> {
   public:
    /**
     * @brief 採用した行とキーの対応を設定する。
     * @param rows 入力の順に並ぶ。
     * @param input_index rows の各行の入力での位置。
     * @param row_of 値は rows の添字。
     * @param original_text 参照する辞書は本オブジェクトより長く生存すること。
     */
    Table(std::vector<Row> rows, std::vector<std::size_t> input_index,
          nacre::util::IdVector<K, std::optional<std::size_t>> row_of, std::function<std::string(K)> original_text,
          const Sink& sink)
        : rows_(std::move(rows)),
          input_index_(std::move(input_index)),
          row_of_(std::move(row_of)),
          original_text_(std::move(original_text)),
          sink_(sink) {}

    /**
     * @brief 採用した行を入力の順に返す。
     * @return Error・Dropped の行は含まない。
     */
    const std::vector<Row>& Rows() const noexcept { return rows_; }

    /**
     * @brief 列をキー順の表に取り出す。
     *
     * 行の無いキーは `present` の Error として報告し、値は値初期化の値になる。
     */
    template <class M>
    nacre::util::IdVector<K, M> Column(M Row::* member) const {
        return Gather<M>({FieldName(member)}, [&](std::size_t i) { return rows_[i].*member; }, std::nullopt, {});
    }

    /**
     * @brief 列をキー順の表に取り出し、行の無いキーを `fallback` で埋める。
     *
     * 埋めたキーは `present` の Replaced (警告) として報告する。
     */
    template <class M, class V>
        requires nacre::util::NonNarrowingTo<V, M>
    nacre::util::IdVector<K, M> Column(M Row::* member, Or<V> fallback) const {
        const M value{fallback.value};
        return Gather<M>(
            {FieldName(member)}, [&](std::size_t i) { return rows_[i].*member; }, value,
            std::optional<FieldText>(detail::DescribeValue(value)));
    }

    /**
     * @brief 列をキー順の表に取り出し、行の無いキーを `std::nullopt` にする (違反にしない)。
     */
    template <class M>
    nacre::util::IdVector<K, std::optional<M>> Column(M Row::* member, Sparse) const {
        return GatherSparse<M>([&](std::size_t i) { return rows_[i].*member; });
    }

    /**
     * @brief 外部キーの列を辞書で解決して取り出す。
     *
     * 辞書に無い値は `one_of` の Error として報告し、値初期化の値になる。`std::optional<std::string>`
     * の列は欠損を `std::nullopt` のまま通す (欠損は違反ではない)。行の無いキーは `present` の Error。
     */
    template <detail::KeyColumn M, nacre::util::StrongIdType K2>
    nacre::util::IdVector<K, detail::ResolvedT<M, K2>> Column(M Row::* member, const Dict<K2>& dict) const {
        const std::vector<detail::ResolvedT<M, K2>> resolved =
            detail::ResolveColumn(rows_, input_index_, member, dict, sink_);
        return Gather<detail::ResolvedT<M, K2>>({FieldName(member)}, [&](std::size_t i) { return resolved[i]; },
                                                std::nullopt, {});
    }

    /**
     * @brief 複合の外部キー (N 列の組) を辞書で解決して取り出す。
     *
     * 組が辞書に無い行は `one_of` の Error (全部品、"," 連結の表記) として報告し、値初期化の値になる。
     * 行の無いキーは `present` の Error。
     */
    template <nacre::util::StrongIdType K2, std::size_t N>
        requires(N >= 2)
    nacre::util::IdVector<K, K2> Column(
        std::string Row::* const (&members)[N],
        const nacre::util::IdRemapper<std::array<std::string, N>, K2>& dict) const {
        const std::array<std::string Row::*, N> parts = std::to_array(members);
        const std::vector<std::optional<K2>> resolved = detail::ResolveParts(rows_, input_index_, parts, dict, sink_);
        std::vector<std::string_view> fields;
        for (std::string Row::* member : parts) {
            fields.push_back(FieldName(member));
        }
        return Gather<K2>(std::move(fields), [&](std::size_t i) { return resolved[i].value_or(K2{}); }, std::nullopt,
                          {});
    }

    /**
     * @brief 行から計算した値をキー順の表に取り出す (計算で作る列)。
     *
     * 射影は採用した行 (宣言した条件を満たした行) だけに当たる。行の無いキーは `present` の Error。
     */
    template <detail::Projection<Row> F>
    nacre::util::IdVector<K, detail::ProjectedT<F, Row>> Column(F projection) const {
        return Gather<detail::ProjectedT<F, Row>>({}, [&](std::size_t i) { return projection(rows_[i]); }, std::nullopt,
                                                  {});
    }

    /**
     * @brief 外部キーの列で行を束ねる (1:N)。
     *
     * 参照先のキーごとに、それを指す行のキーを行の順に並べる。指す行の無いキーは空 (違反ではない)。
     * 辞書に無い値は `one_of` の Error で、その行はどの束にも入らない。`std::optional<std::string>` の
     * 列は、欠損の行をどの束にも入れず違反にしない。
     */
    template <detail::KeyColumn M, nacre::util::StrongIdType K2>
    nacre::util::IdVector<K2, std::vector<K>> Groups(M Row::* member, const Dict<K2>& dict) const {
        return detail::GroupRows(rows_, input_index_, member, dict, sink_,
                                 [&](std::size_t i) { return key_of_row_[i]; });
    }

    /**
     * @brief 外部キーの列で行を束ね、各行を射影した値の列にする。他は射影の無い `Groups` と同じ。
     */
    template <detail::KeyColumn M, nacre::util::StrongIdType K2, detail::Projection<Row> F>
    nacre::util::IdVector<K2, std::vector<detail::ProjectedT<F, Row>>> Groups(M Row::* member, const Dict<K2>& dict,
                                                                                  F projection) const {
        return detail::GroupRows(rows_, input_index_, member, dict, sink_,
                                 [&](std::size_t i) { return projection(rows_[i]); });
    }

    /**
     * @brief 複合の外部キー (N 列の組) で行を束ねる (1:N)。
     *
     * 組が辞書に無い行は `one_of` の Error (全部品、"," 連結の表記) で、どの束にも入らない。
     * 他は 1 列の `Groups` と同じ。
     */
    template <nacre::util::StrongIdType K2, std::size_t N>
        requires(N >= 2)
    nacre::util::IdVector<K2, std::vector<K>> Groups(
        std::string Row::* const (&members)[N],
        const nacre::util::IdRemapper<std::array<std::string, N>, K2>& dict) const {
        return detail::GroupRowsBy(rows_, input_index_, std::to_array(members), dict, sink_,
                                   [&](std::size_t i) { return key_of_row_[i]; });
    }

    /**
     * @brief 複合の外部キーで行を束ね、各行を射影した値の列にする。他は射影の無い `Groups` と同じ。
     */
    template <nacre::util::StrongIdType K2, std::size_t N, detail::Projection<Row> F>
        requires(N >= 2)
    nacre::util::IdVector<K2, std::vector<detail::ProjectedT<F, Row>>> Groups(
        std::string Row::* const (&members)[N], const nacre::util::IdRemapper<std::array<std::string, N>, K2>& dict,
        F projection) const {
        return detail::GroupRowsBy(rows_, input_index_, std::to_array(members), dict, sink_,
                                   [&](std::size_t i) { return projection(rows_[i]); });
    }

   private:
    template <class M>
    static std::string_view FieldName(M Row::* member) {
        return detail::FieldNames<Row>()[detail::FieldIndexOf(member)];
    }

    template <class V, class F>
    nacre::util::IdVector<K, V> Gather(std::vector<std::string_view> fields, F value_of, std::optional<V> fallback,
                                           std::optional<FieldText> replaced) const {
        nacre::util::IdVector<K, V> out(row_of_.size());
        for (const K key : row_of_.GetKeys()) {
            if (row_of_[key]) {
                out[key] = value_of(*row_of_[key]);
                continue;
            }
            sink_.Add(detail::MissingViolation(fields, original_text_(key), replaced));
            if (fallback) {
                out[key] = *fallback;
            }
        }
        return out;
    }

    template <class V, class F>
    nacre::util::IdVector<K, std::optional<V>> GatherSparse(F value_of) const {
        nacre::util::IdVector<K, std::optional<V>> out(row_of_.size());
        for (const K key : row_of_.GetKeys()) {
            if (row_of_[key]) {
                out[key] = value_of(*row_of_[key]);
            }
        }
        return out;
    }

    std::vector<K> KeysOfRows() const {
        std::vector<K> keys(rows_.size());
        for (const K key : row_of_.GetKeys()) {
            if (row_of_[key]) {
                keys[*row_of_[key]] = key;
            }
        }
        return keys;
    }

    std::vector<Row> rows_;
    std::vector<std::size_t> input_index_;
    nacre::util::IdVector<K, std::optional<std::size_t>> row_of_;
    std::vector<K> key_of_row_ = KeysOfRows();
    std::function<std::string(K)> original_text_;
    Sink sink_;
};

template <Record Row, nacre::util::StrongIdType K1, nacre::util::StrongIdType K2>
class Table<Row, K1, K2> {
   public:
    using CellIndex = nacre::util::IdVector<K1, nacre::util::IdVector<K2, std::optional<std::size_t>>>;

    /**
     * @brief 採用した行とセルの対応を設定する。
     * @param rows 入力の順に並ぶ。
     * @param cell_of 値は rows の添字。
     * @param original_text1 参照する辞書は本オブジェクトより長く生存すること。
     * @param original_text2 参照する辞書は本オブジェクトより長く生存すること。
     */
    Table(std::vector<Row> rows, CellIndex cell_of, std::function<std::string(K1)> original_text1,
          std::function<std::string(K2)> original_text2, std::size_t inner_size, const Sink& sink)
        : rows_(std::move(rows)),
          cell_of_(std::move(cell_of)),
          original_text1_(std::move(original_text1)),
          original_text2_(std::move(original_text2)),
          inner_size_(inner_size),
          sink_(sink) {}

    /**
     * @brief 採用した行を入力の順に返す。
     * @return Error・Dropped の行は含まない。
     */
    const std::vector<Row>& Rows() const noexcept { return rows_; }

    /**
     * @brief 列をキーの組ごとの入れ子の表に取り出す。
     *
     * セルの無い組は `present` の Error として報告し、値は値初期化の値になる。
     */
    template <class M>
    nacre::util::IdVector<K1, nacre::util::IdVector<K2, M>> Column(M Row::* member) const {
        return Gather<M>(member, std::nullopt, {});
    }

    /**
     * @brief 列を入れ子の表に取り出し、セルの無い組を `fallback` で埋める (`present` の Replaced として報告)。
     */
    template <class M, class V>
        requires nacre::util::NonNarrowingTo<V, M>
    nacre::util::IdVector<K1, nacre::util::IdVector<K2, M>> Column(M Row::* member, Or<V> fallback) const {
        const M value{fallback.value};
        return Gather<M>(member, value, std::optional<FieldText>(detail::DescribeValue(value)));
    }

    /**
     * @brief 列を入れ子の表に取り出し、セルの無い組を `std::nullopt` にする (違反にしない)。
     */
    template <class M>
    nacre::util::IdVector<K1, nacre::util::IdVector<K2, std::optional<M>>> Column(M Row::* member,
                                                                                          Sparse) const {
        nacre::util::IdVector<K1, nacre::util::IdVector<K2, std::optional<M>>> out(
            cell_of_.size(), nacre::util::IdVector<K2, std::optional<M>>(inner_size_));
        for (const K1 k1 : cell_of_.GetKeys()) {
            for (const K2 k2 : cell_of_[k1].GetKeys()) {
                if (cell_of_[k1][k2]) {
                    out[k1][k2] = rows_[*cell_of_[k1][k2]].*member;
                }
            }
        }
        return out;
    }

   private:
    template <class M>
    nacre::util::IdVector<K1, nacre::util::IdVector<K2, M>> Gather(M Row::* member, std::optional<M> fallback,
                                                                           std::optional<FieldText> replaced) const {
        const std::string_view field = detail::FieldNames<Row>()[detail::FieldIndexOf(member)];
        nacre::util::IdVector<K1, nacre::util::IdVector<K2, M>> out(
            cell_of_.size(), nacre::util::IdVector<K2, M>(inner_size_));
        for (const K1 k1 : cell_of_.GetKeys()) {
            for (const K2 k2 : cell_of_[k1].GetKeys()) {
                if (cell_of_[k1][k2]) {
                    out[k1][k2] = rows_[*cell_of_[k1][k2]].*member;
                    continue;
                }
                sink_.Add(detail::MissingViolation({field}, original_text1_(k1) + "," + original_text2_(k2), replaced));
                if (fallback) {
                    out[k1][k2] = *fallback;
                }
            }
        }
        return out;
    }

    std::vector<Row> rows_;
    CellIndex cell_of_;
    std::function<std::string(K1)> original_text1_;
    std::function<std::string(K2)> original_text2_;
    std::size_t inner_size_;
    Sink sink_;
};

namespace detail {

template <Record Row>
std::vector<DecodedRow<Row>> WrapRows(std::vector<Row> rows) {
    std::vector<DecodedRow<Row>> decoded;
    decoded.reserve(rows.size());
    for (Row& row : rows) {
        decoded.push_back(DecodedRow<Row>{.record = std::move(row), .source_line = std::nullopt, .failures = {}});
    }
    return decoded;
}

template <Record Row, class Pending, nacre::util::StrongIdType... Keys, std::size_t... I>
bool ResolveRowKeys(const Schema<Row, Pending, Keys...>& schema, std::size_t row, const Row& record,
                    std::tuple<Keys...>& keys, const Sink& sink, std::index_sequence<I...>) {
    bool resolved = true;
    (
        [&] {
            const auto key = ResolveKey(std::get<I>(schema.KeyDecls()), row, record, sink);
            if (key) {
                std::get<I>(keys) = *key;
            }
            resolved = resolved && key.has_value();
        }(),
        ...);
    return resolved;
}

template <nacre::util::StrongIdType... Keys>
    requires(sizeof...(Keys) == 1 || sizeof...(Keys) == 2)
bool MarkFirstSeen(std::vector<std::vector<bool>>& seen, const std::tuple<Keys...>& key) {
    std::size_t outer = 0;
    std::size_t inner = 0;
    if constexpr (sizeof...(Keys) == 1) {
        inner = std::get<0>(key).ToIndex();
    } else {
        outer = std::get<0>(key).ToIndex();
        inner = std::get<1>(key).ToIndex();
    }
    if (seen.size() <= outer) {
        seen.resize(outer + 1);
    }
    std::vector<bool>& flags = seen[outer];
    if (flags.size() <= inner) {
        flags.resize(inner + 1);
    }
    if (flags[inner]) {
        return false;
    }
    flags[inner] = true;
    return true;
}

template <Record Row, class Pending, nacre::util::StrongIdType... Keys>
std::vector<std::tuple<Keys...>> ResolveKeys(const Schema<Row, Pending, Keys...>& schema,
                                             const std::vector<DecodedRow<Row>>& decoded, std::vector<RowState>& states,
                                             const Sink& sink) {
    std::vector<std::tuple<Keys...>> keys(decoded.size());
    std::vector<std::vector<bool>> seen;
    for (std::size_t row = 0; row < decoded.size(); ++row) {
        if (!ResolveRowKeys(schema, row, decoded[row].record, keys[row], sink, std::index_sequence_for<Keys...>{})) {
            states[row] = RowState::Rejected;
            continue;
        }
        if (!MarkFirstSeen(seen, keys[row])) {
            std::vector<std::string> fields;
            std::string value;
            std::apply(
                [&](const auto&... decl) {
                    ((fields.insert(fields.end(), decl.fields.begin(), decl.fields.end()),
                      value += (value.empty() ? "" : ",") + decl.text(decoded[row].record)),
                     ...);
                },
                schema.KeyDecls());
            sink.Add(Violation{.row = row,
                               .source_line = std::nullopt,
                               .rule_id = "unique",
                               .fields = std::move(fields),
                               .actual = std::move(value),
                               .replaced = std::nullopt,
                               .disposition = kDuplicateKeyDisposition,
                               .params = {}});
            states[row] = RowState::Rejected;
            continue;
        }
    }
    return keys;
}

}  // namespace detail

/**
 * @brief 行の並びを形の宣言に結び付け、キーの無い表にする。
 *
 * `Field` / `Row` の条件を登録順に当て、違反を sink に積む (`Readable` は読み込み済みの行には
 * 評価されない)。
 */
template <Record Row, class Pending>
[[nodiscard]] Table<Row> Bind(std::vector<Row> rows, const Schema<Row, Pending>& schema, const Sink& sink) {
    std::vector<detail::DecodedRow<Row>> decoded = detail::WrapRows(std::move(rows));
    std::vector<detail::RowState> states(decoded.size(), detail::RowState::Accepted);
    schema.Evaluate(decoded, states, sink);
    std::vector<Row> accepted;
    std::vector<std::size_t> input_index;
    for (std::size_t row = 0; row < decoded.size(); ++row) {
        if (states[row] == detail::RowState::Accepted) {
            accepted.push_back(std::move(decoded[row].record));
            input_index.push_back(row);
        }
    }
    return Table<Row>(std::move(accepted), std::move(input_index), sink);
}

/**
 * @brief 行の並びを形の宣言に結び付け、1 次元の表にする。
 *
 * まず行の順にキーを解決・発行し (`one_of` / `unique` の Error)、次に `Field` / `Row` の条件を
 * 登録順に当てる (キーで Error になった行も評価する)。違反の記録順はキー → 条件。
 * 条件で除かれた行のキーも発行済みのまま残り、`Column` で `present` になる。
 * @throws nacre::util::Exception 発行する形 (`Issue(辞書)`) の辞書が凍結済みで、行が 1 行でもある場合
 *         (凍結は `DeclareKeySpace` に渡した後など)。
 */
template <Record Row, class Pending, nacre::util::StrongIdType K>
[[nodiscard]] Table<Row, K> Bind(std::vector<Row> rows, const Schema<Row, Pending, K>& schema, const Sink& sink) {
    std::vector<detail::DecodedRow<Row>> decoded = detail::WrapRows(std::move(rows));
    std::vector<detail::RowState> states(decoded.size(), detail::RowState::Accepted);
    const std::vector<std::tuple<K>> keys = detail::ResolveKeys(schema, decoded, states, sink);
    schema.Evaluate(decoded, states, sink);

    const detail::KeyDecl<Row, K>& decl = std::get<0>(schema.KeyDecls());
    nacre::util::IdVector<K, std::optional<std::size_t>> row_of(decl.size());
    std::vector<Row> accepted;
    std::vector<std::size_t> input_index;
    for (std::size_t row = 0; row < decoded.size(); ++row) {
        if (states[row] == detail::RowState::Accepted) {
            row_of[std::get<0>(keys[row])] = accepted.size();
            accepted.push_back(std::move(decoded[row].record));
            input_index.push_back(row);
        }
    }
    return Table<Row, K>(std::move(accepted), std::move(input_index), std::move(row_of), decl.original_text, sink);
}

/**
 * @brief 行の並びを形の宣言に結び付け、2 次元の表にする。
 *
 * 1 次元と同じ手順で、キーの組 (外側, 内側) ごとに 1 セルを対応付ける。2 つのキーは行ごとにそれぞれ
 * 解決・発行し、片方が辞書に無く (`one_of`) 行が除かれても、もう片方の発行するキーは発行済みのまま
 * 残る (条件で除かれた行と同じく、後の `Column` で `present` になる)。
 * @param schema 1 回目の `Key` が外側。
 * @throws nacre::util::Exception 発行する形 (`Issue(辞書)`) の辞書が凍結済みで、行が 1 行でもある場合
 *         (凍結は `DeclareKeySpace` に渡した後など)。
 */
template <Record Row, class Pending, nacre::util::StrongIdType K1, nacre::util::StrongIdType K2>
[[nodiscard]] Table<Row, K1, K2> Bind(std::vector<Row> rows, const Schema<Row, Pending, K1, K2>& schema,
                                      const Sink& sink) {
    std::vector<detail::DecodedRow<Row>> decoded = detail::WrapRows(std::move(rows));
    std::vector<detail::RowState> states(decoded.size(), detail::RowState::Accepted);
    const std::vector<std::tuple<K1, K2>> keys = detail::ResolveKeys(schema, decoded, states, sink);
    schema.Evaluate(decoded, states, sink);

    const detail::KeyDecl<Row, K1>& decl1 = std::get<0>(schema.KeyDecls());
    const detail::KeyDecl<Row, K2>& decl2 = std::get<1>(schema.KeyDecls());
    const std::size_t inner_size = decl2.size();
    typename Table<Row, K1, K2>::CellIndex cell_of(
        decl1.size(), nacre::util::IdVector<K2, std::optional<std::size_t>>(inner_size));
    std::vector<Row> accepted;
    for (std::size_t row = 0; row < decoded.size(); ++row) {
        if (states[row] == detail::RowState::Accepted) {
            cell_of[std::get<0>(keys[row])][std::get<1>(keys[row])] = accepted.size();
            accepted.push_back(std::move(decoded[row].record));
        }
    }
    return Table<Row, K1, K2>(std::move(accepted), std::move(cell_of), decl1.original_text, decl2.original_text,
                              inner_size, sink);
}

/**
 * @brief 行の並びに形の宣言を当て、宣言したキーの辞書を発行する (表は作らない)。
 *
 * キーの解決・発行 (`one_of` / `unique`)、`Field` / `Row` の条件、違反の記録順と出どころは、同じ宣言の
 * `Bind` と同じ。条件や他のキーの `one_of` で除かれた行のキーも発行済みのまま残る。発行するキー
 * (`Key(列, Issue(辞書))`) を持たない宣言 (キーが無い、または既存の辞書で解決するだけ) は、何も発行せず
 * 検査だけを行う。
 * @throws nacre::util::Exception 発行する形 (`Issue(辞書)`) の辞書が凍結済みで、行が 1 行でもある場合
 *         (凍結は `DeclareKeySpace` に渡した後など)。
 */
template <Record Row, class Pending, nacre::util::StrongIdType... Keys>
void IssueKeys(std::vector<Row> rows, const Schema<Row, Pending, Keys...>& schema, const Sink& sink) {
    static_cast<void>(Bind(std::move(rows), schema, sink));
}

/**
 * @brief 辞書の全キーを採番順 (= 発行した行の順) に返す。
 */
template <class O, nacre::util::StrongIdType K>
std::vector<K> AllKeys(const nacre::util::IdRemapper<O, K>& dict) {
    std::vector<K> keys;
    keys.reserve(dict.size());
    for (std::size_t i = 0; i < dict.size(); ++i) {
        keys.push_back(K::FromIndex(i));
    }
    return keys;
}

}  // namespace nacre::data

#endif  // NACRE_DATA_TABLE_H
