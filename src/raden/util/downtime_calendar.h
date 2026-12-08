#ifndef RADEN_UTIL_DOWNTIME_CALENDAR_H
#define RADEN_UTIL_DOWNTIME_CALENDAR_H

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <iterator>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

#include "raden/definition.h"
#include "raden/util/exception.h"
#include "raden/util/interval.h"

namespace raden::util {

namespace detail {

template <class X>
constexpr X MaxValue() noexcept {
    if constexpr (std::integral<X>) {
        return std::numeric_limits<X>::max();
    } else {
        return X::max();
    }
}

template <class X>
constexpr X MinValue() noexcept {
    if constexpr (std::integral<X>) {
        return std::numeric_limits<X>::min();
    } else {
        return X::min();
    }
}

template <class T>
using DurationOf = decltype(std::declval<T>() - std::declval<T>());

}  // namespace detail

/**
 * @brief 休止カレンダーの端点として使える型。整数型のほか `std::chrono` の時点型が満たす。
 */
template <class T>
concept DowntimeTimePoint =
    std::totally_ordered<T> && std::totally_ordered<detail::DurationOf<T>> &&
    std::default_initializable<detail::DurationOf<T>> && requires(T t, detail::DurationOf<T> d) {
        { t + d } -> std::convertible_to<T>;
        { t - d } -> std::convertible_to<T>;
        { d + d } -> std::convertible_to<detail::DurationOf<T>>;
        { d - d } -> std::convertible_to<detail::DurationOf<T>>;
    };

/**
 * @brief 休止区間の集合を保持し、タスクの実行時刻を補正する。
 *
 * 休止は、稼働の期間 (Horizon) の外側と、期間の内側にある端のある区間の集まりからなる。端のある区間は半開区間
 * `[start, end)` として保持され、常に次の正準形に保たれる。
 *
 * 1. `start` 昇順にソート済み
 * 2. 各区間は `start < end` (空区間は保持しない)
 * 3. 重なりと接触は併合済み。よって連続する 2 区間は `w[i].end < w[i+1].start` を満たす
 * 4. 稼働の期間の外側と重なるか接する区間は、外側へ併合済み
 *
 * 補正は回避 (Avoid) と跨ぎ (Span) の 2 方針を提供し、それぞれに前方版と後方版がある。
 * 前方版は与えられた開始時刻を起点に後ろへ、後方版は与えられた終了時刻を起点に前へ動かす。
 * 所要時間は入力区間の幅 `end - start` として与える。補正の結果が無いか端点型で表せない場合は `std::nullopt` を返す。
 */
template <DowntimeTimePoint T>
class DowntimeCalendar {
   public:
    using TimePoint = T;
    using Duration = detail::DurationOf<T>;
    using Window = Interval<T>;

    /**
     * @brief 稼働の期間。`open` より前と `close` 以降はすべて休止とする。値の無い側は休止を持たない。
     *
     * `close <= open` なら全域が休止になる。
     */
    struct Horizon {
        std::optional<T> open;
        std::optional<T> close;
    };

    DowntimeCalendar() = default;

    /**
     * @brief 端のある休止区間の一覧と稼働の期間から構築する。
     * @param windows 順序は問わない。空区間 (`start == end`) は無視される。
     * @throws Exception 端点が逆転している (`start > end`) 区間が含まれる場合、または併合後に、区間の幅か幅の総和が
     *         差分型で表現できない場合。
     */
    explicit DowntimeCalendar(std::vector<Window> windows, Horizon horizon = {}) : horizon_(horizon) {
        for (const Window& window : windows) ValidateWindow(window);
        std::erase_if(windows, [](const Window& window) { return !(window.start < window.end); });
        std::sort(windows.begin(), windows.end(),
                  [](const Window& lhs, const Window& rhs) { return lhs.start < rhs.start; });

        std::vector<Window> merged;
        merged.reserve(windows.size());
        for (const Window& window : windows) {
            if (!merged.empty() && window.start <= merged.back().end) {
                if (merged.back().end < window.end) merged.back().end = window.end;
            } else {
                merged.push_back(window);
            }
        }

        auto first = merged.begin();
        auto last = merged.end();
        if (horizon_.open) {
            for (; first != last && !(*horizon_.open < first->start); ++first) {
                horizon_.open = std::max(*horizon_.open, first->end);
            }
        }
        if (horizon_.close) {
            for (; first != last && !(std::prev(last)->end < *horizon_.close); --last) {
                horizon_.close = std::min(*horizon_.close, std::prev(last)->start);
            }
        }
        windows_.assign(first, last);
        RebuildIndex();
    }

    /**
     * @brief 端のある休止区間の正準形。稼働の期間の外側の休止は含まない。
     */
    const std::vector<Window>& windows() const noexcept { return windows_; }

    /**
     * @brief 稼働の期間。期間の外側と重なるか接していた区間を併合した後の値。
     */
    const Horizon& horizon() const noexcept { return horizon_; }

    bool contains(T t) const noexcept {
        if (BeforeOpen(t) || !BeforeClose(t)) return true;
        const std::size_t index = FindFirstEndAfter(t);
        return index < windows_.size() && !(t < windows_[index].start);
    }

    /**
     * @brief 休止を回避できる最早の位置へタスクを平行移動する (回避モード)。
     *
     * 幅 `d = end - start` を保ったまま、`[s, s + d)` がどの休止とも重ならない最早の `s >= start` を求める。
     * 端点で接触するだけの位置は許容される。幅が 0 のタスクは休止の内部にあっても移動しない。
     *
     * @return 移動後のタスク。稼働の期間の終わりまでに収まる位置が無いか、移動後の終端が端点型で表せない場合は
     *   `std::nullopt`。
     * @throws Exception Debug ビルドで端点が逆転している、または幅が差分型で表現できない場合。
     * @complexity 通常 O(log n)。休止区間の空きが極端に不均一な場合のみ、収まる空きを
     *   探して前進する分だけ増える。
     */
    [[nodiscard]] std::optional<Window> AvoidForward(const Window& task) const noexcept(!raden::kIsDebug) {
        DebugCheckTask(task);
        const Duration duration = task.end - task.start;
        if (duration == Duration{}) return task;

        T start = BeforeOpen(task.start) ? *horizon_.open : task.start;
        std::optional<T> end = CheckedAdd(start, duration);
        std::size_t index = FindFirstEndAfter(start);
        while (end && index < windows_.size() && windows_[index].start < *end) {
            start = windows_[index].end;
            ++index;
            if (index < windows_.size() && max_internal_gap_ < duration) {
                start = windows_.back().end;
                index = windows_.size();
            }
            end = CheckedAdd(start, duration);
        }
        if (!end || !EndsByClose(*end)) return std::nullopt;
        return Window{start, *end};
    }

    /**
     * @brief 休止を跨いでタスクの実質終端を求める (跨ぎモード)。
     *
     * 開始時刻が休止中であればその休止の終端まで送る。そのうえで、幅 `d = end - start`
     * を稼働時間とみなし、途中に挟まる休止の分だけ終端を後ろへ延ばす。
     *
     * 幅が 0 のタスクは休止の内部にあっても移動しない。
     *
     * @return 補正後のタスク。稼働の期間の終わりまでに稼働時間を使い切れないか、終端が端点型で表せない場合は
     *   `std::nullopt`。
     * @throws Exception Debug ビルドで端点が逆転している、または幅が差分型で表現できない場合。
     * @complexity O(log n)。
     */
    [[nodiscard]] std::optional<Window> SpanForward(const Window& task) const noexcept(!raden::kIsDebug) {
        DebugCheckTask(task);
        const Duration duration = task.end - task.start;
        if (duration == Duration{}) return task;

        T start = BeforeOpen(task.start) ? *horizon_.open : task.start;
        std::size_t index = FindFirstEndAfter(start);
        if (index < windows_.size() && !(start < windows_[index].start)) {
            start = windows_[index].end;
            ++index;
        }

        const std::optional<T> direct_end = CheckedAdd(start, duration);
        if (!direct_end || !EndsByClose(*direct_end)) return std::nullopt;
        if (index >= windows_.size() || !(windows_[index].start < *direct_end)) return Window{start, *direct_end};

        std::size_t lo = index;
        std::size_t hi = windows_.size();
        while (lo < hi) {
            const std::size_t mid = lo + (hi - lo) / 2;
            const Duration skipped = cum_downtime_[mid] - cum_downtime_[index];
            if (windows_[mid].start - skipped < *direct_end) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        const std::optional<T> end = CheckedAdd(*direct_end, cum_downtime_[lo] - cum_downtime_[index]);
        if (!end || !EndsByClose(*end)) return std::nullopt;
        return Window{start, *end};
    }

    /**
     * @brief 休止を回避できる最遅の位置へタスクを平行移動する (回避モード・後方)。
     *
     * 幅 `d = end - start` を保ったまま、`[e - d, e)` がどの休止とも重ならない最遅の `e <= end` を求める。
     * 端点で接触するだけの位置は許容される。幅が 0 のタスクは休止の内部にあっても移動しない。
     *
     * @return 移動後のタスク。稼働の期間の始まりから後に収まる位置が無いか、移動後の開始が端点型で表せない場合は
     *   `std::nullopt`。
     * @throws Exception Debug ビルドで端点が逆転している、または幅が差分型で表現できない場合。
     * @complexity 通常 O(log n)。休止区間の空きが極端に不均一な場合のみ、収まる空きを
     *   探して後退する分だけ増える。
     */
    [[nodiscard]] std::optional<Window> AvoidBackward(const Window& task) const noexcept(!raden::kIsDebug) {
        DebugCheckTask(task);
        const Duration duration = task.end - task.start;
        if (duration == Duration{}) return task;

        T end = BeforeClose(task.end) ? task.end : *horizon_.close;
        std::optional<T> start = CheckedSub(end, duration);
        std::size_t count = CountStartBefore(end);
        while (start && count > 0 && *start < windows_[count - 1].end) {
            end = windows_[count - 1].start;
            --count;
            if (count > 0 && max_internal_gap_ < duration) {
                end = windows_.front().start;
                count = 0;
            }
            start = CheckedSub(end, duration);
        }
        if (!start || !StartsFromOpen(*start)) return std::nullopt;
        return Window{*start, end};
    }

    /**
     * @brief 休止を跨いでタスクの実質開始時刻を求める (跨ぎモード・後方)。
     *
     * 終了時刻が休止中であればその休止の開始まで戻す。そのうえで、幅 `d = end - start`
     * を稼働時間とみなし、途中に挟まる休止の分だけ開始を前へ延ばす。
     *
     * 幅が 0 のタスクは休止の内部にあっても移動しない。
     *
     * @return 補正後のタスク。稼働の期間の始まりから後で稼働時間を使い切れないか、開始が端点型で表せない場合は
     *   `std::nullopt`。
     * @throws Exception Debug ビルドで端点が逆転している、または幅が差分型で表現できない場合。
     * @complexity O(log n)。
     */
    [[nodiscard]] std::optional<Window> SpanBackward(const Window& task) const noexcept(!raden::kIsDebug) {
        DebugCheckTask(task);
        const Duration duration = task.end - task.start;
        if (duration == Duration{}) return task;

        T end = BeforeClose(task.end) ? task.end : *horizon_.close;
        std::size_t count = CountStartBefore(end);
        if (count > 0 && !(windows_[count - 1].end < end)) {
            end = windows_[count - 1].start;
            --count;
        }

        const std::optional<T> direct_start = CheckedSub(end, duration);
        if (!direct_start || !StartsFromOpen(*direct_start)) return std::nullopt;
        if (count == 0 || !(*direct_start < windows_[count - 1].end)) return Window{*direct_start, end};

        std::size_t lo = 0;
        std::size_t hi = count;
        while (lo < hi) {
            const std::size_t mid = lo + (hi - lo) / 2;
            const Duration skipped = cum_downtime_[count] - cum_downtime_[mid + 1];
            if (windows_[mid].end + skipped <= *direct_start) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        const std::optional<T> start = CheckedSub(*direct_start, cum_downtime_[count] - cum_downtime_[lo]);
        if (!start || !StartsFromOpen(*start)) return std::nullopt;
        return Window{*start, end};
    }

   private:
    bool BeforeOpen(T t) const noexcept { return horizon_.open && t < *horizon_.open; }

    bool BeforeClose(T t) const noexcept { return !horizon_.close || t < *horizon_.close; }

    bool StartsFromOpen(T start) const noexcept { return !BeforeOpen(start); }

    bool EndsByClose(T end) const noexcept { return !horizon_.close || !(*horizon_.close < end); }

    std::size_t FindFirstEndAfter(T t) const noexcept {
        const auto it = std::partition_point(windows_.begin(), windows_.end(),
                                             [t](const Window& window) { return !(t < window.end); });
        return static_cast<std::size_t>(it - windows_.begin());
    }

    std::size_t CountStartBefore(T t) const noexcept {
        const auto it = std::partition_point(windows_.begin(), windows_.end(),
                                             [t](const Window& window) { return window.start < t; });
        return static_cast<std::size_t>(it - windows_.begin());
    }

    void RebuildIndex() {
        cum_downtime_.assign(windows_.size() + 1, Duration{});
        max_internal_gap_ = Duration{};
        for (std::size_t i = 0; i < windows_.size(); ++i) {
            cum_downtime_[i + 1] = cum_downtime_[i] + Width(windows_[i], cum_downtime_[i]);
            if (i + 1 < windows_.size()) {
                const Duration gap = WidthFits(windows_[i].end, windows_[i + 1].start)
                                         ? windows_[i + 1].start - windows_[i].end
                                         : detail::MaxValue<Duration>();
                if (max_internal_gap_ < gap) max_internal_gap_ = gap;
            }
        }
    }

    static Duration Width(const Window& window, const Duration cum) {
        if (!WidthFits(window.start, window.end)) [[unlikely]] {
            throw Exception("休止区間の幅が差分型で表現できる範囲を超えています。");
        }
        const Duration width = window.end - window.start;
        if (!(cum <= detail::MaxValue<Duration>() - width)) [[unlikely]] {
            throw Exception("休止区間の幅の総和が差分型で表現できる範囲を超えています。");
        }
        return width;
    }

    static constexpr bool WidthFits(T start, T end) noexcept {
        const std::optional<T> limit = CheckedAdd(start, detail::MaxValue<Duration>());
        return !limit || !(*limit < end);
    }

    static constexpr std::optional<T> CheckedAdd(T t, Duration d) noexcept {
        if (detail::MaxValue<T>() - d < t) return std::nullopt;
        return t + d;
    }

    static constexpr std::optional<T> CheckedSub(T t, Duration d) noexcept {
        if (t < detail::MinValue<T>() + d) return std::nullopt;
        return t - d;
    }

    static void ValidateWindow(const Window& window) {
        if (!(window.start <= window.end)) [[unlikely]] {
            throw Exception("休止区間の端点が逆転しています。start が end より後にあります。");
        }
    }

    static void DebugCheckTask(const Window& task) noexcept(!raden::kIsDebug) {
        if constexpr (raden::kIsDebug) {
            if (!(task.start <= task.end)) [[unlikely]] {
                throw Exception("タスクの端点が逆転しています。start が end より後にあります。");
            }
            if (!WidthFits(task.start, task.end)) [[unlikely]] {
                throw Exception("タスクの幅が差分型で表現できる範囲を超えています。");
            }
        }
    }

    Horizon horizon_;
    std::vector<Window> windows_;
    std::vector<Duration> cum_downtime_{Duration{}};
    Duration max_internal_gap_{};
};

}  // namespace raden::util

#endif  // RADEN_UTIL_DOWNTIME_CALENDAR_H
