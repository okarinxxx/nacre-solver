#ifndef NACRE_AUDIT_CHECKER_H
#define NACRE_AUDIT_CHECKER_H

#include <algorithm>
#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include "nacre/audit/detail/describe.h"
#include "nacre/audit/detail/evaluate.h"
#include "nacre/audit/detail/interval_sweep.h"
#include "nacre/audit/detail/node.h"
#include "nacre/audit/detail/occurrence.h"
#include "nacre/audit/detail/rule_check.h"
#include "nacre/audit/expr.h"
#include "nacre/audit/input.h"
#include "nacre/audit/result.h"
#include "nacre/audit/rule.h"
#include "nacre/util/exception.h"
#include "nacre/util/func.h"
#include "nacre/util/id_remapper.h"
#include "nacre/util/interval.h"
#include "nacre/util/strong_id.h"
#include "nacre/util/type_id.h"

namespace nacre::audit {

/**
 * @brief 解の検算器。キー型ごとの定義域と制約を持ち、`Check` で呼んだ時点の入力の値を読んで全制約を判定する。
 */
class Checker {
   public:
    /**
     * @brief キー型 K の定義域を、キーの件数で登録する。キーは違反の文で `<名前> #<密な添字>` (例: `機械 #3`) と描く。
     * @param size 密な添字は `[0, size)`。
     * @throws nacre::util::Exception K の定義域が登録済みの場合。
     */
    template <util::StrongIdType K>
    void AddDomain(std::string name, std::size_t size) {
        auto key_name = [label = name](std::size_t index) { return DenseKeyName(label, index); };
        RegisterDomain(util::TypeIdOf<K>(), std::move(name), [size] { return size; }, std::move(key_name), {});
    }

    /**
     * @brief キー型 K の定義域を、辞書で登録する。キーの件数は `Check` の時点の辞書の大きさ。キーは文や束縛の表示名で
     *        辞書の元のキーの文字列 (`util::ToString`) と描く。辞書の大きさの外の添字は `<名前> #<密な添字>` と描く。
     * @param dict 検算を終えるまで生きていること。元のキーが `std::string` なら、`KeyOf<K>` が名前を引く辞書になる。
     * @throws nacre::util::Exception K の定義域が登録済みの場合。
     */
    template <util::StrongIdType K, class O>
    void AddDomain(std::string name, const util::IdRemapper<O, K>& dict) {
        auto key_name = [&dict, label = name](std::size_t index) {
            if (index < dict.size()) {
                return util::ToString(dict.ToOriginal(K::FromIndex(index)));
            }
            return DenseKeyName(label, index);
        };
        std::function<std::optional<std::size_t>(const std::string&)> find_name;
        if constexpr (std::same_as<O, std::string>) {
            find_name = [&dict](const std::string& original) -> std::optional<std::size_t> {
                const std::optional<K> found = dict.Find(original);
                return found.has_value() ? std::optional<std::size_t>(found->ToIndex()) : std::nullopt;
            };
        }
        RegisterDomain(
            util::TypeIdOf<K>(), std::move(name), [&dict] { return dict.size(); }, std::move(key_name),
            std::move(find_name));
    }

    template <util::StrongIdType K, class O>
    void AddDomain(std::string name, const util::IdRemapper<O, K>&& dict) = delete;

    /**
     * @brief 制約を足す。
     * @param name 一意でなくてよい。
     * @throws nacre::util::Exception 制約の定義の誤り (それを囲む `ForAll` か集約 (`Sum`・`Max`・`Min`・`Count`) で
     *         量化されていない添字・同じ添字か同じ表示名の添字の入れ子の量化 (`ForAll` と集約を跨いでも)・式に現れる
     *         キー型の定義域の登録漏れ・`KeyOf` のキー型の定義域が、元のキーが `std::string` の辞書でない登録) の場合。
     *         足した制約は残らない。添字は、それを束縛する `ForAll` か集約の絞り込みと本体の中でだけ使え、範囲の端の
     *         式の中では外側の添字だけを使える。出現を数える組み込み (`AllDifferent`・`ExactlyOnce`・`AtLeastOnce`) の
     *         範囲は集約と同じく量化として入り、その添字は範囲の絞り込みと被演算子の中でだけ使える。区間の組み込み
     *         (`NoOverlap`・`Cumulative`) も同じで、`Cumulative` の容量だけは外側の添字しか使えない。
     *         式に現れるキー型は、定義域を回る添字・入力の各次元の添字・キーの値を持つ入力 (並びの要素を含む)・キーの
     *         定数とキーの値の式のキー型を指す (量化しないキー型でも、値として現れれば定義域が要る)。整数の位置の添字は
     *         定義域が要らない。
     */
    void Add(std::string name, Rule rule) {
        const std::shared_ptr<const detail::RuleNode>& node = detail::RuleAccess::NodeOf(rule);
        detail::CheckRuleDefinition(
            *node, [this](util::TypeId key_type) { return domains_.contains(key_type); },
            [this](util::TypeId key_type) {
                const auto found = domains_.find(key_type);
                return found != domains_.end() && static_cast<bool>(found->second.find_name);
            });
        constraints_.push_back(Constraint{std::move(name), node});
    }

    /**
     * @brief 全制約を、呼んだ時点の入力の値で検算する。悪い解でも送出せず、評価できない束縛の組は違反として返す。
     *        束縛は外側の `ForAll` から、範囲の元の順 (定義域はキーの昇順、並びは並びの順、整数の範囲は昇順、
     *        出力の行の表は先頭から) に回す。
     *        絞り込みで偽になった束縛の組は飛ばし、検査件数に数えない。同じ定義と同じ入力の値からは同じ結果を返す。
     *        範囲の端や絞り込みが評価できない束縛は、その時点までの束縛で「評価できない」違反 1 件 (検査件数にも 1)
     *        になる。集約の中は、評価できなかった要素で止まる。
     *        出現を数える組み込みの違反は、判定した要素 (2 回以上現れた値・0 回か 2 回以上のキー・b に無い値) ごとに
     *        1 件で、`bindings` は外側の `ForAll` の束縛。評価できない違反の `bindings` は、組み込みの範囲の添字までを
     *        含む。
     *        区間の組み込みの違反は、重なる組 (`NoOverlap`) か、需要の和が容量を超える時間帯 (`Cumulative`) ごとに
     *        1 件で、`bindings` は外側の `ForAll` の束縛。端が逆か非有限の区間は、その区間の束縛までの束縛で
     *        「評価できない」違反 1 件になり、残りの区間を判定する。
     *        評価できない束縛の組の理由は、子を左から評価して最初に評価できなかった部分式の理由である (左の子が評価
     *        できなければ右の子は評価しない)。
     *        結果には、条件の文 (`ConstraintResult::condition`。キーの定数の表示名はこの時点の辞書による) と、
     *        違反ごとの判定の文・途中の値 (`Violation::judgment`・`Violation::intermediates`) を、式から描いて載せる。
     * @complexity 評価は全ての束縛の組の式の大きさの和で、集約の本体は範囲の大きさの分だけ評価し
     *             (`ForAll(i, Sum(j, …))` なら |I|·|J| 回)、`PositionOf` は評価 1 回ごとに並びの長さの分が加わる。
     *             `Matches` は表ごとに 1 回の `Check` で行数に線形の索引を 1 度作り、`KeyOf` は評価 1 回ごとに辞書の
     *             引きが加わる。
     *             違反の束縛ごとに、その束縛の評価を記録付きでもう 1 度行い、式の大きさと記録した読みの数に線形の
     *             描画が加わる。
     */
    [[nodiscard]] Result Check() const {
        Result result;
        result.constraints.reserve(constraints_.size());
        const detail::Namer namer{
            .domain_name = [this](util::TypeId key_type) { return domains_.at(key_type).name; },
            .key_name = [this](util::TypeId key_type, std::size_t index) { return KeyName(key_type, index); }};
        detail::Describer describer(namer);
        detail::Evaluator evaluator(
            [this](util::TypeId key_type) { return domains_.at(key_type).size(); },
            [this](util::TypeId key_type, const std::string& name) { return domains_.at(key_type).find_name(name); });
        detail::Trace trace;
        for (std::size_t ordinal = 0; ordinal < constraints_.size(); ++ordinal) {
            const detail::RuleNode& rule = *constraints_[ordinal].rule;
            ConstraintResult constraint{.ordinal = ordinal,
                                        .name = constraints_[ordinal].name,
                                        .condition = describer.Condition(rule),
                                        .checked = 0,
                                        .violations = {}};
            CheckConstraint(rule, evaluator, trace, describer, constraint);
            result.constraints.push_back(std::move(constraint));
        }
        return result;
    }

   private:
    struct Domain {
        std::string name;
        std::function<std::size_t()> size;
        std::function<std::string(std::size_t)> key_name;
        std::function<std::optional<std::size_t>(const std::string&)> find_name;
    };

    struct Constraint {
        std::string name;
        std::shared_ptr<const detail::RuleNode> rule;
    };

    static std::string DenseKeyName(const std::string& domain_name, std::size_t index) {
        return domain_name + " #" +
               (index == std::numeric_limits<std::size_t>::max() ? "Undefined" : std::to_string(index));
    }

    void RegisterDomain(util::TypeId key_type, std::string name, std::function<std::size_t()> size,
                        std::function<std::string(std::size_t)> key_name,
                        std::function<std::optional<std::size_t>(const std::string&)> find_name) {
        if (domains_.contains(key_type)) {
            throw util::Exception("audit::Checker::AddDomain: 定義域 '" + name + "' のキー型は、定義域 '" +
                                  domains_.at(key_type).name +
                                  "' として登録済みです。キー型ごとに 1 回だけ登録してください。");
        }
        domains_.emplace(key_type, Domain{std::move(name), std::move(size), std::move(key_name), std::move(find_name)});
    }

    std::string KeyName(util::TypeId key_type, std::size_t index) const {
        return domains_.at(key_type).key_name(index);
    }

    struct Level {
        const detail::BinderSpec* spec;
        detail::Cursor cursor;
    };

    class ConstraintCheck {
       public:
        ConstraintCheck(const Checker& checker, detail::Evaluator& evaluator, detail::Trace& trace,
                        detail::Describer& describer, ConstraintResult& out)
            : checker_(checker), evaluator_(evaluator), trace_(trace), describer_(describer), out_(out) {}

        void Run(const detail::RuleNode& rule) {
            std::vector<const detail::BinderSpec*> specs;
            const detail::RuleNode* current = &rule;
            while (current->kind == detail::RuleKind::ForAll) {
                specs.push_back(current->binder.get());
                current = current->body.get();
            }
            const detail::RuleNode& leaf = *current;
            if (specs.empty()) {
                CheckLeaf(leaf);
                return;
            }
            if (!Open(*specs[0])) {
                return;
            }
            while (!levels_.empty()) {
                const std::size_t depth = levels_.size() - 1;
                detail::Cursor& cursor = levels_[depth].cursor;
                if (cursor.Done()) {
                    levels_.pop_back();
                    env_.pop_back();
                    continue;
                }
                env_[depth].value = cursor.Take();
                if (!PassesFilters(*specs[depth])) {
                    continue;
                }
                if (depth + 1 == specs.size()) {
                    CheckLeaf(leaf);
                } else {
                    Open(*specs[depth + 1]);
                }
            }
        }

       private:
        void CheckLeaf(const detail::RuleNode& leaf) {
            switch (leaf.kind) {
                case detail::RuleKind::Predicate:
                    CheckPredicate(*leaf.predicate);
                    return;
                case detail::RuleKind::AllDifferent:
                case detail::RuleKind::ExactlyOnce:
                case detail::RuleKind::AtLeastOnce:
                    CheckOccurrences(leaf);
                    return;
                case detail::RuleKind::Subset:
                    CheckSubset(leaf);
                    return;
                case detail::RuleKind::NoOverlap:
                    if (leaf.operands[detail::kIntervalSpan]->kind == detail::ValueKind::IntInterval) {
                        JudgeNoOverlap<std::int64_t>(leaf);
                    } else {
                        JudgeNoOverlap<double>(leaf);
                    }
                    return;
                case detail::RuleKind::Cumulative:
                    CheckCumulative(leaf);
                    return;
                case detail::RuleKind::ForAll:
                    break;
            }
            detail::ThrowInternalInconsistency("ConstraintCheck の葉の種類");
        }

        template <class Visit>
        bool ForEachBinding(const detail::BinderSpec& spec, Visit&& visit) {
            const std::size_t outer_depth = levels_.size();
            if (!Open(spec)) {
                return false;
            }
            while (levels_.size() > outer_depth) {
                detail::Cursor& cursor = levels_.back().cursor;
                if (cursor.Done()) {
                    levels_.pop_back();
                    env_.pop_back();
                    continue;
                }
                env_.back().value = cursor.Take();
                if (PassesFilters(spec)) {
                    visit();
                }
            }
            return true;
        }

        void CheckOccurrences(const detail::RuleNode& leaf) {
            const detail::BinderSpec& spec = *leaf.binder;
            const detail::Node& operand = *leaf.operands[0];
            const bool by_key = leaf.kind != detail::RuleKind::AllDifferent;
            const bool group = operand.kind == detail::ValueKind::List;
            const std::size_t domain_size = by_key ? checker_.domains_.at(operand.key_type).size() : 0;
            detail::OccurrenceTally tally(domain_size);
            const bool opened = ForEachBinding(spec, [&] {
                const detail::Evaluated evaluated = evaluator_.Evaluate(operand, env_);
                if (const auto* failure = std::get_if<detail::Unevaluable>(&evaluated)) {
                    Report(operand, failure->reason);
                    return;
                }
                const detail::Value& value = std::get<detail::Value>(evaluated);
                if (!group) {
                    Collect(tally, operand, by_key, domain_size, value, std::nullopt);
                    return;
                }
                const detail::ListValue list = std::get<detail::ListValue>(value);
                const std::size_t size = detail::ListSize(list);
                for (std::size_t position = 0; position < size; ++position) {
                    Collect(tally, operand, by_key, domain_size, detail::ListElement(list, position), position);
                }
            });
            if (opened) {
                JudgeOccurrences(leaf, tally, domain_size);
            }
        }

        void Collect(detail::OccurrenceTally& tally, const detail::Node& operand, bool by_key, std::size_t domain_size,
                     const detail::Value& element, std::optional<std::size_t> position) {
            detail::Occurrence occurrence{env_.back().value, position.value_or(0)};
            if (!by_key) {
                tally.Add(tally.GroupOf(element), std::move(occurrence));
                return;
            }
            const std::size_t key = std::get<detail::KeyValue>(element).index;
            if (key >= domain_size) {
                ReportOutOfRange(operand, element, domain_size, position);
                return;
            }
            tally.Add(key, std::move(occurrence));
        }

        void ReportOutOfRange(const detail::Node& operand, const detail::Value& element, std::size_t domain_size,
                              std::optional<std::size_t> position) {
            ++out_.checked;
            static_cast<void>(evaluator_.Evaluate(operand, env_, &trace_));
            const std::string name = describer_.OccurrenceName(
                operand, std::span<const detail::Bound>(env_).first(env_.size() - 1), env_.back(), position);
            out_.violations.emplace_back(BindingsOf(), UnevaluableReason::OutOfRange,
                                         "評価できない: " + name + " = " + describer_.Format(element) + " は " +
                                             checker_.domains_.at(operand.key_type).name + " の範囲外 (要素数 " +
                                             std::to_string(domain_size) + ")",
                                         describer_.Intermediates(env_, trace_));
        }

        void JudgeOccurrences(const detail::RuleNode& leaf, detail::OccurrenceTally& tally, std::size_t domain_size) {
            const detail::BinderSpec& spec = *leaf.binder;
            const detail::Node& operand = *leaf.operands[0];
            const bool group = operand.kind == detail::ValueKind::List;
            const std::span<const detail::Bound> outer(env_);
            const auto duplicate = [&](std::size_t id, const detail::Value& value) {
                std::string text;
                for (const detail::OccurrenceTally::Entry& entry : tally.EntriesOf(id)) {
                    text += describer_.OccurrenceName(operand, outer,
                                                      detail::Bound{spec.index.get(), entry.occurrence.inner},
                                                      group ? std::optional(entry.occurrence.position) : std::nullopt) +
                            " = ";
                }
                out_.violations.emplace_back(
                    BindingsOf(), std::nullopt,
                    text + describer_.Format(value) + " → 違反 (" + std::to_string(tally.CountOf(id)) + " 回)",
                    std::vector<std::string>{});
            };
            if (leaf.kind == detail::RuleKind::AllDifferent) {
                tally.Arrange();
                out_.checked += tally.Groups();
                for (std::size_t id = 0; id < tally.Groups(); ++id) {
                    if (tally.CountOf(id) >= 2) {
                        duplicate(id, tally.ValueOfGroup(id));
                    }
                }
                return;
            }
            const bool exactly = leaf.kind == detail::RuleKind::ExactlyOnce;
            if (exactly) {
                tally.Arrange();
            }
            out_.checked += domain_size;
            std::optional<std::string> set_text;
            for (std::size_t key = 0; key < domain_size; ++key) {
                const std::size_t count = tally.CountOf(key);
                const detail::Value value = detail::KeyValue{operand.key_type, key};
                if (count == 0) {
                    if (!set_text.has_value()) {
                        set_text = describer_.OccurrenceSet(leaf, outer);
                    }
                    out_.violations.emplace_back(BindingsOf(), std::nullopt,
                                                 describer_.Format(value) + " ∉ " + *set_text + " → 違反 (0 回)",
                                                 std::vector<std::string>{});
                } else if (exactly && count >= 2) {
                    duplicate(key, value);
                }
            }
        }

        void CheckSubset(const detail::RuleNode& leaf) {
            const detail::Node& lhs = *leaf.operands[0];
            const detail::Node& rhs = *leaf.operands[1];
            const detail::Evaluated lhs_evaluated = evaluator_.Evaluate(lhs, env_);
            if (const auto* failure = std::get_if<detail::Unevaluable>(&lhs_evaluated)) {
                Report(lhs, failure->reason);
                return;
            }
            const detail::Evaluated rhs_evaluated = evaluator_.Evaluate(rhs, env_);
            if (const auto* failure = std::get_if<detail::Unevaluable>(&rhs_evaluated)) {
                Report(rhs, failure->reason);
                return;
            }
            const detail::ListValue lhs_list = std::get<detail::ListValue>(std::get<detail::Value>(lhs_evaluated));
            const detail::ListValue rhs_list = std::get<detail::ListValue>(std::get<detail::Value>(rhs_evaluated));
            std::unordered_set<detail::Value, detail::ValueHash> members;
            for (std::size_t position = 0; position < detail::ListSize(rhs_list); ++position) {
                members.insert(detail::ListElement(rhs_list, position));
            }
            detail::OccurrenceTally tally;
            for (std::size_t position = 0; position < detail::ListSize(lhs_list); ++position) {
                const detail::Value element = detail::ListElement(lhs_list, position);
                tally.Add(tally.GroupOf(element), detail::Occurrence{detail::Value{}, position});
            }
            tally.Arrange();
            out_.checked += tally.Groups();
            const std::string lhs_text = describer_.Symbolic(lhs, env_);
            const std::string rhs_text = describer_.Symbolic(rhs, env_);
            bool first = true;
            for (std::size_t id = 0; id < tally.Groups(); ++id) {
                const detail::Value& value = tally.ValueOfGroup(id);
                if (members.contains(value)) {
                    continue;
                }
                std::string text;
                for (const detail::OccurrenceTally::Entry& entry : tally.EntriesOf(id)) {
                    text += lhs_text + "[" + std::to_string(entry.occurrence.position) + "] = ";
                }
                std::vector<std::string> intermediates;
                if (first) {
                    intermediates = {lhs_text + " = " + describer_.Format(detail::Value{lhs_list}),
                                     rhs_text + " = " + describer_.Format(detail::Value{rhs_list})};
                    first = false;
                }
                out_.violations.emplace_back(BindingsOf(), std::nullopt,
                                             text + describer_.Format(value) + " ∉ " + rhs_text + " → 違反",
                                             std::move(intermediates));
            }
        }

        template <class V, class D>
        struct Items {
            std::vector<util::Interval<V>> spans;
            std::vector<D> demands;
            std::vector<detail::Value> inner;
        };

        template <class V, class D>
        bool CollectItems(const detail::RuleNode& leaf, Items<V, D>& items) {
            const detail::Node& span_node = *leaf.operands[detail::kIntervalSpan];
            const detail::Node* demand_node =
                leaf.kind == detail::RuleKind::Cumulative ? leaf.operands[detail::kCumulativeDemand].get() : nullptr;
            return ForEachBinding(*leaf.binder, [&] {
                const detail::Evaluated span = evaluator_.Evaluate(span_node, env_);
                if (const auto* failure = std::get_if<detail::Unevaluable>(&span)) {
                    Report(span_node, failure->reason);
                    return;
                }
                if (demand_node != nullptr) {
                    const detail::Evaluated demand = evaluator_.Evaluate(*demand_node, env_);
                    if (const auto* failure = std::get_if<detail::Unevaluable>(&demand)) {
                        Report(*demand_node, failure->reason);
                        return;
                    }
                    items.demands.push_back(std::get<D>(std::get<detail::Value>(demand)));
                }
                items.spans.push_back(std::get<util::Interval<V>>(std::get<detail::Value>(span)));
                items.inner.push_back(env_.back().value);
            });
        }

        template <class V, class D>
        class ItemNames {
           public:
            ItemNames(ConstraintCheck& check, const detail::RuleNode& leaf, const Items<V, D>& items)
                : check_(check),
                  leaf_(leaf),
                  items_(items),
                  span_names_(items.inner.size()),
                  demand_names_(items.inner.size()) {}

            const std::string& Span(std::size_t item) { return Name(span_names_, detail::kIntervalSpan, item); }

            const std::string& Demand(std::size_t item) { return Name(demand_names_, detail::kCumulativeDemand, item); }

           private:
            const std::string& Name(std::vector<std::optional<std::string>>& cache, std::size_t operand,
                                    std::size_t item) {
                if (!cache[item].has_value()) {
                    cache[item] = check_.describer_.OccurrenceName(
                        *leaf_.operands[operand], std::span<const detail::Bound>(check_.env_),
                        detail::Bound{leaf_.binder->index.get(), items_.inner[item]}, std::nullopt);
                }
                return *cache[item];
            }

            ConstraintCheck& check_;
            const detail::RuleNode& leaf_;
            const Items<V, D>& items_;
            std::vector<std::optional<std::string>> span_names_;
            std::vector<std::optional<std::string>> demand_names_;
        };

        template <class V>
        void JudgeNoOverlap(const detail::RuleNode& leaf) {
            Items<V, std::int64_t> items;
            if (!CollectItems(leaf, items)) {
                return;
            }
            out_.checked += items.spans.size();
            const std::vector<detail::OverlapPair<V>> pairs = detail::FindOverlaps<V>(items.spans);
            ItemNames<V, std::int64_t> names(*this, leaf, items);
            const auto shown = [&](std::size_t item) {
                return names.Span(item) + " = " + describer_.Format(detail::Value{items.spans[item]});
            };
            const std::vector<Binding> bindings = pairs.empty() ? std::vector<Binding>{} : BindingsOf();
            for (const detail::OverlapPair<V>& pair : pairs) {
                out_.violations.emplace_back(bindings, std::nullopt,
                                             shown(pair.first) + " と " + shown(pair.second) +
                                                 " が重なる → 違反 (重なり " +
                                                 describer_.Format(detail::Value{pair.overlap}) + ")",
                                             std::vector<std::string>{});
            }
        }

        void CheckCumulative(const detail::RuleNode& leaf) {
            const bool integer_span = leaf.operands[detail::kIntervalSpan]->kind == detail::ValueKind::IntInterval;
            const bool integer_demand = leaf.operands[detail::kCumulativeDemand]->kind == detail::ValueKind::Int;
            if (integer_span && integer_demand) {
                JudgeCumulative<std::int64_t, std::int64_t>(leaf);
            } else if (integer_span) {
                JudgeCumulative<std::int64_t, double>(leaf);
            } else if (integer_demand) {
                JudgeCumulative<double, std::int64_t>(leaf);
            } else {
                JudgeCumulative<double, double>(leaf);
            }
        }

        template <class V, class D>
        void JudgeCumulative(const detail::RuleNode& leaf) {
            const detail::Node& capacity_node = *leaf.operands[detail::kCumulativeCapacity];
            const detail::Evaluated capacity_evaluated = evaluator_.Evaluate(capacity_node, env_);
            if (const auto* failure = std::get_if<detail::Unevaluable>(&capacity_evaluated)) {
                Report(capacity_node, failure->reason);
                return;
            }
            const D capacity = std::get<D>(std::get<detail::Value>(capacity_evaluated));
            Items<V, D> items;
            if (!CollectItems(leaf, items)) {
                return;
            }
            out_.checked += items.spans.size();
            const detail::CumulativeOutcome<V, D> outcome =
                detail::FindOverloads<V, D>(items.spans, items.demands, capacity);
            if (outcome.overloads.empty() && !outcome.failure.has_value()) {
                return;
            }
            ItemNames<V, D> names(*this, leaf, items);
            const std::string capacity_text = describer_.Symbolic(capacity_node, env_);
            const std::vector<Binding> bindings = BindingsOf();
            for (const detail::Overload<V, D>& overload : outcome.overloads) {
                std::string terms;
                std::vector<std::string> intermediates;
                for (const std::size_t item : overload.active) {
                    terms += (terms.empty() ? "" : " + ") + names.Demand(item);
                    intermediates.push_back(names.Span(item) + " = " +
                                            describer_.Format(detail::Value{items.spans[item]}));
                    intermediates.push_back(names.Demand(item) + " = " +
                                            describer_.Format(detail::Value{items.demands[item]}));
                }
                std::string judgment = describer_.ComparisonJudgment(
                    "時刻 " + describer_.Format(detail::Value{overload.time}) + " の " + terms + " ≤ " + capacity_text,
                    detail::Op::LessEq, detail::Value{overload.load}, detail::Value{capacity});
                out_.violations.emplace_back(bindings, std::nullopt, std::move(judgment), std::move(intermediates));
            }
            if (outcome.failure.has_value()) {
                const auto& [time, reason] = *outcome.failure;
                out_.violations.emplace_back(bindings, reason,
                                             "評価できない: 時刻 " + describer_.Format(detail::Value{time}) + " の " +
                                                 describer_.OccurrenceSet(leaf, env_, detail::kCumulativeDemand) +
                                                 " の和 " +
                                                 (reason == UnevaluableReason::Overflow ? "で桁あふれ" : "が非有限"),
                                             std::vector<std::string>{});
            }
        }

        bool Open(const detail::BinderSpec& spec) {
            std::array<detail::Value, 2> bounds;
            for (std::size_t position = 0; position < spec.bounds.size(); ++position) {
                const detail::Node& bound = *spec.bounds[position];
                const detail::Evaluated evaluated = evaluator_.Evaluate(bound, env_);
                if (const auto* failure = std::get_if<detail::Unevaluable>(&evaluated)) {
                    Report(bound, failure->reason);
                    return false;
                }
                bounds[position] = std::get<detail::Value>(evaluated);
            }
            levels_.emplace_back(
                &spec,
                detail::Cursor::Open(spec, std::span<const detail::Value>(bounds).first(spec.bounds.size()),
                                     [this](util::TypeId key_type) { return checker_.domains_.at(key_type).size(); }));
            env_.emplace_back(spec.index.get(), detail::Value{});
            return true;
        }

        bool PassesFilters(const detail::BinderSpec& spec) {
            for (const auto& filter : spec.filters) {
                const detail::Evaluated evaluated = evaluator_.Evaluate(*filter, env_);
                if (const auto* failure = std::get_if<detail::Unevaluable>(&evaluated)) {
                    Report(*filter, failure->reason);
                    return false;
                }
                if (!std::get<bool>(std::get<detail::Value>(evaluated))) {
                    return false;
                }
            }
            return true;
        }

        void CheckPredicate(const detail::Node& predicate) {
            const detail::Evaluated evaluated = evaluator_.Evaluate(predicate, env_);
            const auto* unevaluable = std::get_if<detail::Unevaluable>(&evaluated);
            if (unevaluable == nullptr && std::get<bool>(std::get<detail::Value>(evaluated))) {
                ++out_.checked;
                return;
            }
            Report(predicate, unevaluable != nullptr ? std::optional(unevaluable->reason) : std::nullopt);
        }

        void Report(const detail::Node& expression, std::optional<UnevaluableReason> reason) {
            ++out_.checked;
            const detail::Evaluated traced = evaluator_.Evaluate(expression, env_, &trace_);
            out_.violations.emplace_back(BindingsOf(), reason, describer_.Judgment(expression, traced, env_, trace_),
                                         describer_.Intermediates(env_, trace_));
        }

        std::vector<Binding> BindingsOf() {
            std::vector<Binding> bindings;
            bindings.reserve(env_.size());
            for (std::size_t depth = 0; depth < env_.size(); ++depth) {
                const detail::BinderSpec& spec = *levels_[depth].spec;
                const detail::Value& value = env_[depth].value;
                switch (spec.source) {
                    case detail::BinderSource::Domain: {
                        const auto& key = std::get<detail::KeyValue>(value);
                        bindings.emplace_back(spec.index->name,
                                              DomainKey{checker_.domains_.at(spec.index->key_type).name, key.index,
                                                        checker_.KeyName(key.type, key.index)});
                        break;
                    }
                    case detail::BinderSource::List: {
                        const auto& key = std::get<detail::KeyValue>(value);
                        bindings.emplace_back(
                            spec.index->name,
                            ListItem{
                                describer_.Symbolic(*spec.bounds[0], std::span<const detail::Bound>(env_).first(depth)),
                                key.index, checker_.KeyName(key.type, key.index)});
                        break;
                    }
                    case detail::BinderSource::Rows: {
                        const auto position = std::get<std::int64_t>(value);
                        std::string label;
                        for (const detail::RowLabel& column : spec.rows->labels) {
                            label += (label.empty() ? "" : ", ") + column.field + " = " +
                                     describer_.Format(column.read(static_cast<std::size_t>(position)));
                        }
                        bindings.emplace_back(spec.index->name,
                                              RowPosition{spec.rows->name, position, std::move(label)});
                        break;
                    }
                    case detail::BinderSource::Range:
                        bindings.emplace_back(spec.index->name, IntegerPosition{levels_[depth].cursor.Begin(),
                                                                                levels_[depth].cursor.End(),
                                                                                std::get<std::int64_t>(value)});
                        break;
                }
            }
            return bindings;
        }

        const Checker& checker_;
        detail::Evaluator& evaluator_;
        detail::Trace& trace_;
        detail::Describer& describer_;
        ConstraintResult& out_;
        std::vector<Level> levels_;
        std::vector<detail::Bound> env_;
    };

    void CheckConstraint(const detail::RuleNode& rule, detail::Evaluator& evaluator, detail::Trace& trace,
                         detail::Describer& describer, ConstraintResult& out) const {
        ConstraintCheck(*this, evaluator, trace, describer, out).Run(rule);
    }

    std::map<util::TypeId, Domain> domains_;
    std::vector<Constraint> constraints_;
};

}  // namespace nacre::audit

#endif  // NACRE_AUDIT_CHECKER_H
