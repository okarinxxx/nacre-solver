#ifndef NACRE_AUDIT_DETAIL_DESCRIBE_H
#define NACRE_AUDIT_DETAIL_DESCRIBE_H

#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

#include "nacre/audit/detail/evaluate.h"
#include "nacre/audit/detail/node.h"
#include "nacre/audit/result.h"
#include "nacre/util/type_id.h"

namespace nacre::audit::detail {

struct Namer {
    std::function<std::string(util::TypeId)> domain_name;
    std::function<std::string(util::TypeId, std::size_t)> key_name;
};

enum class Precedence : std::uint8_t {
    Or,
    And,
    Compare,
    AddSub,
    MulDiv,
    Unary,
    Primary,
};

inline constexpr double kFixedLowerBound = 1e-5;
inline constexpr double kFixedUpperBound = 1e15;

inline std::string FormatReal(double value) {
    if (std::isnan(value)) {
        return "NaN";
    }
    if (std::isinf(value)) {
        return value < 0 ? "−∞" : "∞";
    }
    if (value == 0.0) {
        return "0";
    }
    const double magnitude = std::abs(value);
    const std::chars_format format = magnitude >= kFixedLowerBound && magnitude < kFixedUpperBound
                                         ? std::chars_format::fixed
                                         : std::chars_format::scientific;
    std::array<char, 64> buffer{};
    const auto converted = std::to_chars(buffer.data(), buffer.data() + buffer.size(), value, format);
    if (converted.ec != std::errc{}) {
        ThrowInternalInconsistency("FormatReal の変換");
    }
    std::string text(buffer.data(), converted.ptr);
    if (text.front() == '-') {
        text.replace(0, 1, "−");
    }
    return text;
}

inline std::string FormatValue(const Value& value, const Namer& namer) {
    if (const auto* integer = std::get_if<std::int64_t>(&value)) {
        return FormatInt(*integer);
    }
    if (const auto* real = std::get_if<double>(&value)) {
        return FormatReal(*real);
    }
    if (const auto* flag = std::get_if<bool>(&value)) {
        return *flag ? "真" : "偽";
    }
    if (const auto* list = std::get_if<ListValue>(&value)) {
        std::string text = "[";
        const std::size_t size = ListSize(*list);
        for (std::size_t position = 0; position < size; ++position) {
            const auto element = std::get<KeyValue>(ListElement(*list, position));
            text += (position > 0 ? ", " : "") + namer.key_name(element.type, element.index);
        }
        return text + "]";
    }
    if (const auto* text = std::get_if<std::string>(&value)) {
        return "\"" + *text + "\"";
    }
    if (const auto* span = std::get_if<util::Interval<std::int64_t>>(&value)) {
        return "[" + FormatInt(span->start) + ", " + FormatInt(span->end) + ")";
    }
    if (const auto* span = std::get_if<util::Interval<double>>(&value)) {
        return "[" + FormatReal(span->start) + ", " + FormatReal(span->end) + ")";
    }
    if (std::holds_alternative<NoValue>(value)) {
        return "値無し";
    }
    const auto& key = std::get<KeyValue>(value);
    return namer.key_name(key.type, key.index);
}

inline const Node& SkipToReal(const Node& node) {
    const Node* current = &node;
    while (current->op == Op::ToReal) {
        current = current->children[0].get();
    }
    return *current;
}

inline bool IsNegativeNumber(const Value& value) noexcept {
    if (const auto* integer = std::get_if<std::int64_t>(&value)) {
        return *integer < 0;
    }
    if (const auto* real = std::get_if<double>(&value)) {
        return *real < 0.0;
    }
    return false;
}

inline bool IsComparison(Op op) {
    switch (op) {
        case Op::Equal:
        case Op::NotEqual:
        case Op::Less:
        case Op::LessEq:
        case Op::Greater:
        case Op::GreaterEq:
            return true;
        case Op::Constant:
        case Op::Index:
        case Op::Read:
        case Op::Negate:
        case Op::Add:
        case Op::Subtract:
        case Op::Multiply:
        case Op::DivReal:
        case Op::DivInt:
        case Op::And:
        case Op::Or:
        case Op::Not:
        case Op::If:
        case Op::ToReal:
        case Op::Max:
        case Op::Min:
        case Op::SumOver:
        case Op::MaxOver:
        case Op::MinOver:
        case Op::CountOver:
        case Op::Size:
        case Op::At:
        case Op::PositionOf:
        case Op::HasValue:
        case Op::ValueOf:
        case Op::ValueOr:
        case Op::KeyOf:
        case Op::Matches:
        case Op::Start:
        case Op::End:
        case Op::IntervalOf:
            return false;
    }
    ThrowInternalInconsistency("IsComparison の演算の種類");
}

inline std::string_view SymbolOf(Op op) {
    switch (op) {
        case Op::Add:
            return "+";
        case Op::Subtract:
        case Op::Negate:
            return "−";
        case Op::Multiply:
            return "×";
        case Op::DivReal:
        case Op::DivInt:
            return "/";
        case Op::Equal:
            return "=";
        case Op::NotEqual:
            return "≠";
        case Op::Less:
            return "<";
        case Op::LessEq:
            return "≤";
        case Op::Greater:
            return ">";
        case Op::GreaterEq:
            return "≥";
        case Op::And:
            return "∧";
        case Op::Or:
            return "∨";
        case Op::Not:
            return "¬";
        case Op::Constant:
        case Op::Index:
        case Op::Read:
        case Op::If:
        case Op::ToReal:
        case Op::Max:
        case Op::Min:
        case Op::SumOver:
        case Op::MaxOver:
        case Op::MinOver:
        case Op::CountOver:
        case Op::Size:
        case Op::At:
        case Op::PositionOf:
        case Op::HasValue:
        case Op::ValueOf:
        case Op::ValueOr:
        case Op::KeyOf:
        case Op::Matches:
        case Op::Start:
        case Op::End:
        case Op::IntervalOf:
            return "";
    }
    ThrowInternalInconsistency("SymbolOf の演算の種類");
}

inline Precedence PrecedenceOf(const Node& original) {
    const Node& node = SkipToReal(original);
    switch (node.op) {
        case Op::Constant:
            return IsNegativeNumber(node.constant) ? Precedence::Unary : Precedence::Primary;
        case Op::Index:
        case Op::Read:
        case Op::DivInt:
        case Op::If:
        case Op::Max:
        case Op::Min:
        case Op::CountOver:
        case Op::Size:
        case Op::At:
        case Op::PositionOf:
        case Op::HasValue:
        case Op::ValueOf:
        case Op::ValueOr:
        case Op::KeyOf:
        case Op::Start:
        case Op::End:
        case Op::IntervalOf:
            return Precedence::Primary;
        case Op::Negate:
        case Op::SumOver:
        case Op::MaxOver:
        case Op::MinOver:
            return Precedence::Unary;
        case Op::Not:
            return node.children[0]->op == Op::Matches ? Precedence::Compare : Precedence::Unary;
        case Op::Multiply:
        case Op::DivReal:
            return Precedence::MulDiv;
        case Op::Add:
        case Op::Subtract:
            return Precedence::AddSub;
        case Op::Equal:
        case Op::NotEqual:
        case Op::Less:
        case Op::LessEq:
        case Op::Greater:
        case Op::GreaterEq:
        case Op::Matches:
            return Precedence::Compare;
        case Op::And:
            return Precedence::And;
        case Op::Or:
            return Precedence::Or;
        case Op::ToReal:
            break;
    }
    ThrowInternalInconsistency("PrecedenceOf の演算の種類");
}

inline const Node* MatchesOf(const Node& node) noexcept {
    if (node.op == Op::Matches) {
        return &node;
    }
    if (node.op == Op::Not && node.children[0]->op == Op::Matches) {
        return node.children[0].get();
    }
    return nullptr;
}

inline bool IsOpenAggregate(const Node& node) noexcept {
    const Op op = SkipToReal(node).op;
    return op == Op::SumOver || op == Op::MaxOver || op == Op::MinOver;
}

inline bool NeedsParentheses(Op parent, const Node& child, bool right_side) {
    const Precedence strength = PrecedenceOf(child);
    const bool open_aggregate = IsOpenAggregate(child);
    switch (parent) {
        case Op::Negate:
        case Op::Not:
            return strength <= Precedence::Unary;
        case Op::Equal:
        case Op::NotEqual:
        case Op::Less:
        case Op::LessEq:
        case Op::Greater:
        case Op::GreaterEq:
            return strength <= Precedence::Compare;
        case Op::Add:
            return open_aggregate || strength < Precedence::AddSub;
        case Op::Subtract:
            return open_aggregate || strength < Precedence::AddSub || (right_side && strength == Precedence::AddSub);
        case Op::Multiply:
            return open_aggregate || strength < Precedence::MulDiv;
        case Op::DivReal:
        case Op::DivInt:
            return open_aggregate || strength < Precedence::MulDiv || (right_side && strength == Precedence::MulDiv);
        case Op::And:
            return strength < Precedence::And;
        case Op::Or:
            return strength < Precedence::Or;
        case Op::Constant:
        case Op::Index:
        case Op::Read:
        case Op::If:
        case Op::ToReal:
        case Op::Max:
        case Op::Min:
        case Op::SumOver:
        case Op::MaxOver:
        case Op::MinOver:
        case Op::CountOver:
        case Op::Size:
        case Op::At:
        case Op::PositionOf:
        case Op::HasValue:
        case Op::ValueOf:
        case Op::ValueOr:
        case Op::KeyOf:
        case Op::Matches:
        case Op::Start:
        case Op::End:
        case Op::IntervalOf:
            return false;
    }
    ThrowInternalInconsistency("NeedsParentheses の演算の種類");
}

enum class Amount : std::uint8_t {
    None,
    Excess,
    Shortfall,
    Difference,
};

inline Amount AmountOf(Op op) {
    switch (op) {
        case Op::Less:
        case Op::LessEq:
            return Amount::Excess;
        case Op::Greater:
        case Op::GreaterEq:
            return Amount::Shortfall;
        case Op::Equal:
            return Amount::Difference;
        case Op::NotEqual:
        case Op::Constant:
        case Op::Index:
        case Op::Read:
        case Op::Negate:
        case Op::Add:
        case Op::Subtract:
        case Op::Multiply:
        case Op::DivReal:
        case Op::DivInt:
        case Op::And:
        case Op::Or:
        case Op::Not:
        case Op::If:
        case Op::ToReal:
        case Op::Max:
        case Op::Min:
        case Op::SumOver:
        case Op::MaxOver:
        case Op::MinOver:
        case Op::CountOver:
        case Op::Size:
        case Op::At:
        case Op::PositionOf:
        case Op::HasValue:
        case Op::ValueOf:
        case Op::ValueOr:
        case Op::KeyOf:
        case Op::Matches:
        case Op::Start:
        case Op::End:
        case Op::IntervalOf:
            return Amount::None;
    }
    ThrowInternalInconsistency("AmountOf の演算の種類");
}

inline std::string IntDifference(std::int64_t lhs, std::int64_t rhs) {
    const std::uint64_t unsigned_lhs = static_cast<std::uint64_t>(lhs);
    const std::uint64_t unsigned_rhs = static_cast<std::uint64_t>(rhs);
    if (lhs >= rhs) {
        return std::to_string(unsigned_lhs - unsigned_rhs);
    }
    return "−" + std::to_string(unsigned_rhs - unsigned_lhs);
}

inline std::optional<std::string> ViolationAmount(Op op, const Value& lhs, const Value& rhs) {
    const Amount amount = AmountOf(op);
    if (amount == Amount::None) {
        return std::nullopt;
    }
    const auto* int_lhs = std::get_if<std::int64_t>(&lhs);
    const auto* int_rhs = std::get_if<std::int64_t>(&rhs);
    const auto* real_lhs = std::get_if<double>(&lhs);
    const auto* real_rhs = std::get_if<double>(&rhs);
    const bool ints = int_lhs != nullptr && int_rhs != nullptr;
    const bool reals = real_lhs != nullptr && real_rhs != nullptr;
    if (!ints && !reals) {
        return std::nullopt;
    }
    const auto difference = [&](bool reversed) {
        if (ints) {
            return reversed ? IntDifference(*int_rhs, *int_lhs) : IntDifference(*int_lhs, *int_rhs);
        }
        return FormatReal(reversed ? *real_rhs - *real_lhs : *real_lhs - *real_rhs);
    };
    switch (amount) {
        case Amount::Excess:
            return "超過 " + difference(false);
        case Amount::Shortfall:
            return "不足 " + difference(true);
        case Amount::Difference:
            return "差 " + difference(false);
        case Amount::None:
            break;
    }
    ThrowInternalInconsistency("ViolationAmount の量の種類");
}

class Describer {
   public:
    explicit Describer(const Namer& namer) : namer_(namer) {}

    std::string Condition(const RuleNode& rule) {
        std::string text;
        const RuleNode* current = &rule;
        while (current->kind == RuleKind::ForAll) {
            const BinderSpec& spec = *current->binder;
            const std::string header = RenderBinder(spec, nullptr);
            text += spec.filters.empty() ? "∀" + header + ": " : "∀(" + header + "): ";
            current = current->body.get();
        }
        return text + LeafCondition(*current);
    }

    std::string Format(const Value& value) const { return FormatValue(value, namer_); }

    std::string OccurrenceSet(const RuleNode& leaf, std::span<const Bound> env, std::size_t operand = 0) {
        const Context context{env, nullptr};
        return SetText(leaf, &context, operand);
    }

    std::string OccurrenceName(const Node& operand, std::span<const Bound> outer, const Bound& inner,
                               std::optional<std::size_t> position) {
        std::vector<Bound> with_inner(outer.begin(), outer.end());
        with_inner.push_back(inner);
        std::string text = Symbolic(operand, with_inner);
        if (text == Symbolic(operand, outer)) {
            text = inner.var->name + " = " + FormatValue(inner.value, namer_);
            if (position.has_value()) {
                text = "(" + text + ")";
            }
        }
        if (position.has_value()) {
            text += "[" + std::to_string(*position) + "]";
        }
        return text;
    }

    std::string ComparisonJudgment(const std::string& symbolic, Op op, const Value& left, const Value& right) {
        const std::string substituted =
            FormatValue(left, namer_) + " " + std::string(SymbolOf(op)) + " " + FormatValue(right, namer_);
        std::string text = symbolic;
        if (substituted != symbolic) {
            text += " → " + substituted;
        }
        text += " → 違反";
        if (const std::optional<std::string> amount = ViolationAmount(op, left, right)) {
            text += " (" + *amount + ")";
        }
        return text;
    }

    std::string Symbolic(const Node& node, std::span<const Bound> env) {
        const Context context{env, nullptr};
        return Render(node, &context, false);
    }

    std::string Judgment(const Node& predicate, const Evaluated& result, std::span<const Bound> env,
                         const Trace& trace) {
        const Context context{env, &trace};
        if (const auto* failure = std::get_if<Unevaluable>(&result)) {
            return "評価できない: " + FailureText(*failure, context);
        }
        const Node& root = SkipToReal(predicate);
        if (const Node* matches = MatchesOf(root)) {
            return MembershipText(root.op == Op::Not, *matches, context);
        }
        if (!IsComparison(root.op)) {
            return Render(root, &context, false) + " → 違反";
        }
        return ComparisonJudgment(Render(root, &context, false), root.op, ValueOf(trace, *root.children[0]),
                                  ValueOf(trace, *root.children[1]));
    }

    std::vector<std::string> Intermediates(std::span<const Bound> env, const Trace& trace) {
        const Context context{env, &trace};
        std::vector<std::string> lines;
        std::unordered_set<std::string> seen;
        for (const Node* read : trace.reads) {
            const Node& shown = read->op == Op::Size ? *read->children[0] : *read;
            std::string line = Render(shown, &context, false) + " = " + FormatValue(ValueOf(trace, shown), namer_);
            if (seen.insert(line).second) {
                lines.push_back(std::move(line));
            }
        }
        return lines;
    }

   private:
    struct Context {
        std::span<const Bound> env;
        const Trace* trace;
    };

    enum class WorkKind : std::uint8_t {
        Literal,
        Expression,
        ReadArgument,
    };

    struct Work {
        WorkKind kind;
        const Node* node;
        std::string_view literal;
        bool parenthesize;
        const Context* context;
    };

    std::string SetText(const RuleNode& leaf, const Context* context, std::size_t operand_position = 0) {
        const Node& operand = *leaf.operands[operand_position];
        std::string body = Render(operand, context, false);
        if (operand.kind == ValueKind::List) {
            body += " の要素";
        }
        return "{" + body + " | " + RenderBinder(*leaf.binder, context) + "}";
    }

    std::string LeafCondition(const RuleNode& leaf) {
        switch (leaf.kind) {
            case RuleKind::Predicate:
                return Render(*leaf.predicate, nullptr, false);
            case RuleKind::AllDifferent:
                return SetText(leaf, nullptr) + " はすべて異なる";
            case RuleKind::ExactlyOnce:
                return SetText(leaf, nullptr) + " は " + namer_.domain_name(leaf.operands[0]->key_type) +
                       " の各キーをちょうど 1 回含む";
            case RuleKind::AtLeastOnce:
                return SetText(leaf, nullptr) + " は " + namer_.domain_name(leaf.operands[0]->key_type) +
                       " の各キーを 1 回以上含む";
            case RuleKind::Subset: {
                const std::string subset = Render(*leaf.operands[0], nullptr, false);
                return subset + " ⊆ " + Render(*leaf.operands[1], nullptr, false);
            }
            case RuleKind::NoOverlap:
                return SetText(leaf, nullptr) + " は互いに重ならない";
            case RuleKind::Cumulative: {
                const Node& demand = *leaf.operands[kCumulativeDemand];
                const Node& capacity = *leaf.operands[kCumulativeCapacity];
                const std::string set = SetText(leaf, nullptr);
                const std::string demand_text = Render(demand, nullptr, PrecedenceOf(demand) != Precedence::Primary);
                return set + " の各時刻で " + demand_text + " の和 ≤ " +
                       Render(capacity, nullptr, NeedsParentheses(Op::LessEq, capacity, true));
            }
            case RuleKind::ForAll:
                break;
        }
        ThrowInternalInconsistency("Describer の葉の種類");
    }

    static const Value& ValueOf(const Trace& trace, const Node& node) {
        const auto found = trace.values.find(&node);
        if (found == trace.values.end()) {
            ThrowInternalInconsistency("Describer の記録に無いノード");
        }
        return found->second;
    }

    std::string ComponentText(const Node& component, const Context& context, bool parenthesize) {
        std::string text = Render(component, &context, parenthesize);
        const std::string shown = FormatValue(ValueOf(*context.trace, component), namer_);
        if (text != shown) {
            text += " = " + shown;
        }
        return text;
    }

    std::string MembershipText(bool matched, const Node& matches, const Context& context) {
        const bool tuple = matches.children.size() > 1;
        std::string text = tuple ? "(" : "";
        for (std::size_t position = 0; position < matches.children.size(); ++position) {
            const Node& component = *matches.children[position];
            text += (position > 0 ? ", " : "") +
                    ComponentText(component, context, !tuple && NeedsParentheses(Op::Equal, component, false));
        }
        text += std::string(tuple ? ")" : "") + (matched ? " ∈ " : " ∉ ") + matches.table->name + " → 違反";
        if (matched) {
            const auto row = context.trace->matched_rows.find(&matches);
            if (row == context.trace->matched_rows.end()) {
                ThrowInternalInconsistency("Describer の一致した行の記録");
            }
            text += " (行 #" + std::to_string(row->second) + " に一致)";
        }
        return text;
    }

    std::string FailureText(const Unevaluable& failure, const Context& context) {
        const Trace& trace = *context.trace;
        if (trace.failed_at == nullptr) {
            ThrowInternalInconsistency("Describer の評価できない理由を作ったノードが無い");
        }
        const Node& node = *trace.failed_at;
        switch (failure.reason) {
            case UnevaluableReason::OutOfRange:
                return node.op == Op::At ? PositionOutOfRangeText(node, context) : OutOfRangeText(node, context);
            case UnevaluableReason::DivisionByZero:
                return Render(node, &context, false) + " で 0 による除算";
            case UnevaluableReason::Overflow:
                return Render(node, &context, false) + " で桁あふれ";
            case UnevaluableReason::NonFinite:
                if (node.op == Op::Read) {
                    return Render(node, &context, false) + " = " + FormatValue(RawRead(node, trace), namer_) +
                           " は非有限";
                }
                return Render(node, &context, false) + " が非有限";
            case UnevaluableReason::PrecisionLoss: {
                const Node& operand = *node.children[0];
                return Render(operand, &context, false) + " = " + FormatValue(ValueOf(trace, operand), namer_) +
                       " は実数で正確に表せない";
            }
            case UnevaluableReason::NoValue:
                return Render(*node.children[0], &context, false) + " は値無し";
            case UnevaluableReason::UnknownName:
                return Render(node, &context, false) + " = " + FormatValue(ValueOf(trace, *node.children[0]), namer_) +
                       " は " + namer_.domain_name(node.key_type) + " の辞書に無い名前";
            case UnevaluableReason::ReversedInterval: {
                const std::string text = Render(node, &context, false);
                const std::string shown =
                    FormatValue(node.op == Op::Read ? RawRead(node, trace) : ReversedValue(node, trace), namer_);
                return (text == shown ? text : text + " = " + shown) + " は端が逆";
            }
        }
        ThrowInternalInconsistency("Describer の評価できない理由の種類");
    }

    static Value RawRead(const Node& read, const Trace& trace) {
        std::vector<std::size_t> indices;
        for (const auto& argument : read.children) {
            const Value& position = ValueOf(trace, *argument);
            const auto* key = std::get_if<KeyValue>(&position);
            indices.push_back(key != nullptr ? key->index : static_cast<std::size_t>(std::get<std::int64_t>(position)));
        }
        return read.input->read(indices);
    }

    static Value ReversedValue(const Node& interval_of, const Trace& trace) {
        const Value& start = ValueOf(trace, *interval_of.children[0]);
        const Value& end = ValueOf(trace, *interval_of.children[1]);
        if (const auto* integer = std::get_if<std::int64_t>(&start)) {
            return util::Interval<std::int64_t>{*integer, std::get<std::int64_t>(end)};
        }
        return util::Interval<double>{std::get<double>(start), std::get<double>(end)};
    }

    std::string ShownWithValue(const Node& node, const Context& context) {
        const Node& unwrapped = SkipToReal(node);
        const std::string shown = FormatValue(ValueOf(*context.trace, unwrapped), namer_);
        if (unwrapped.op == Op::Constant) {
            return shown;
        }
        if (unwrapped.op == Op::Index) {
            return unwrapped.index->name + " = " + shown;
        }
        return Render(unwrapped, &context, false) + " = " + shown;
    }

    std::string PositionOutOfRangeText(const Node& at, const Context& context) {
        const Trace& trace = *context.trace;
        const Node& list = *at.children[0];
        const ListValue& value = std::get<ListValue>(ValueOf(trace, list));
        return ShownWithValue(*at.children[1], context) + " は " + Render(list, &context, false) +
               " の範囲外 (要素数 " + std::to_string(ListSize(value)) + ")";
    }

    std::string OutOfRangeText(const Node& read, const Context& context) {
        const Trace& trace = *context.trace;
        std::vector<std::size_t> prefix;
        const KeyValue* previous = nullptr;
        for (const auto& argument : read.children) {
            const Value& position = ValueOf(trace, *argument);
            const auto* key = std::get_if<KeyValue>(&position);
            const std::int64_t integer = key != nullptr ? 0 : std::get<std::int64_t>(position);
            const std::size_t extent = read.input->extent(prefix);
            const bool outside =
                key != nullptr ? key->index >= extent : integer < 0 || static_cast<std::uint64_t>(integer) >= extent;
            if (outside) {
                const std::string key_name = FormatValue(position, namer_);
                std::string text;
                const Node& unwrapped = SkipToReal(*argument);
                if (unwrapped.op == Op::Index) {
                    text = unwrapped.index->name + " = " + key_name;
                } else if (unwrapped.op == Op::Constant) {
                    text = key_name;
                } else {
                    text = Render(unwrapped, &context, false) + " = " + key_name;
                }
                text += " は " + read.input->name;
                if (previous != nullptr) {
                    text += "[" + namer_.key_name(previous->type, prefix.back()) + "]";
                }
                return text + " の範囲外 (要素数 " + std::to_string(extent) + ")";
            }
            prefix.push_back(key != nullptr ? key->index : static_cast<std::size_t>(integer));
            previous = key;
        }
        ThrowInternalInconsistency("Describer の範囲外の次元が無い");
    }

    std::string_view Own(std::string text) {
        owned_.push_back(std::move(text));
        return owned_.back();
    }

    void Push(WorkKind kind, const Node* node, std::string_view literal, bool parenthesize) {
        sequence_.emplace_back(kind, node, literal, parenthesize, context_);
    }

    void PushText(std::string_view literal) { Push(WorkKind::Literal, nullptr, literal, false); }

    void PushOperand(Op parent, const Node& child, bool right_side) {
        Push(WorkKind::Expression, &child, {}, NeedsParentheses(parent, child, right_side));
    }

    void PushExpression(const Node& node) { Push(WorkKind::Expression, &node, {}, false); }

    void PushArguments(const NodeChildren& arguments) {
        for (std::size_t position = 0; position < arguments.size(); ++position) {
            if (position > 0) {
                PushText(", ");
            }
            PushExpression(*arguments[position]);
        }
    }

    void PushBinder(const BinderSpec& spec) {
        PushText(Own(spec.index->name + " ∈ "));
        switch (spec.source) {
            case BinderSource::Domain:
                PushText(Own(namer_.domain_name(spec.index->key_type)));
                break;
            case BinderSource::List:
                PushExpression(*spec.bounds[0]);
                break;
            case BinderSource::Rows:
                PushText(spec.rows->name);
                break;
            case BinderSource::Range:
                PushText("[");
                PushExpression(*spec.bounds[0]);
                PushText(", ");
                PushExpression(*spec.bounds[1]);
                PushText(")");
                break;
        }
        for (std::size_t position = 0; position < spec.filters.size(); ++position) {
            PushText(position == 0 ? " : " : " ∧ ");
            PushOperand(Op::And, *spec.filters[position], false);
        }
    }

    void FlushSequence() {
        for (auto it = sequence_.rbegin(); it != sequence_.rend(); ++it) {
            work_.push_back(*it);
        }
        sequence_.clear();
    }

    void Reset(const Context* context) {
        work_.clear();
        sequence_.clear();
        owned_.clear();
        context_ = context;
        symbolic_ = Context{context != nullptr ? context->env : std::span<const Bound>{}, nullptr};
    }

    std::string RenderBinder(const BinderSpec& spec, const Context* context) {
        Reset(context);
        PushBinder(spec);
        FlushSequence();
        return Run();
    }

    std::string Render(const Node& root, const Context* context, bool parenthesize) {
        Reset(context);
        work_.emplace_back(WorkKind::Expression, &root, std::string_view{}, parenthesize, context);
        return Run();
    }

    std::string Run() {
        std::string out;
        while (!work_.empty()) {
            const Work item = work_.back();
            work_.pop_back();
            switch (item.kind) {
                case WorkKind::Literal:
                    out += item.literal;
                    break;
                case WorkKind::ReadArgument: {
                    if (item.context != nullptr && item.context->trace != nullptr) {
                        const auto found = item.context->trace->values.find(item.node);
                        if (found != item.context->trace->values.end()) {
                            out += FormatValue(found->second, namer_);
                            break;
                        }
                    }
                    Expand(*item.node, false, item.context, out);
                    break;
                }
                case WorkKind::Expression:
                    Expand(*item.node, item.parenthesize, item.context, out);
                    break;
            }
        }
        return out;
    }

    void Expand(const Node& original, bool parenthesize, const Context* context, std::string& out) {
        const Node& node = SkipToReal(original);
        context_ = context;
        if (parenthesize) {
            out += '(';
            work_.emplace_back(WorkKind::Literal, nullptr, std::string_view{")"}, false, context);
        }
        switch (node.op) {
            case Op::Constant:
                out += FormatValue(node.constant, namer_);
                return;
            case Op::Index:
                out += context == nullptr ? node.index->name : NameOfIndex(node, *context);
                return;
            case Op::Read:
                out += node.input->name;
                if (!node.children.empty()) {
                    out += '[';
                    for (std::size_t dimension = 0; dimension < node.children.size(); ++dimension) {
                        if (dimension > 0) {
                            PushText(", ");
                        }
                        Push(WorkKind::ReadArgument, node.children[dimension].get(), {}, false);
                    }
                    PushText("]");
                }
                if (!node.input->field.empty()) {
                    PushText(".");
                    PushText(node.input->field);
                }
                break;
            case Op::Negate:
                out += SymbolOf(node.op);
                PushOperand(node.op, *node.children[0], false);
                break;
            case Op::Not:
                if (node.children[0]->op == Op::Matches) {
                    ExpandMembership(*node.children[0], true, out);
                    break;
                }
                out += SymbolOf(node.op);
                PushOperand(node.op, *node.children[0], false);
                break;
            case Op::DivInt:
                out += node.round == Round::Floor ? "⌊" : node.round == Round::Ceil ? "⌈" : "trunc(";
                PushOperand(node.op, *node.children[0], false);
                PushText(" / ");
                PushOperand(node.op, *node.children[1], true);
                PushText(node.round == Round::Floor ? "⌋" : node.round == Round::Ceil ? "⌉" : ")");
                break;
            case Op::Add:
            case Op::Subtract:
            case Op::Multiply:
            case Op::DivReal:
            case Op::Equal:
            case Op::NotEqual:
            case Op::Less:
            case Op::LessEq:
            case Op::Greater:
            case Op::GreaterEq:
            case Op::And:
            case Op::Or:
                PushOperand(node.op, *node.children[0], false);
                PushText(" ");
                PushText(SymbolOf(node.op));
                PushText(" ");
                PushOperand(node.op, *node.children[1], true);
                break;
            case Op::If:
                out += "If(";
                PushArguments(node.children);
                PushText(")");
                break;
            case Op::ToReal:
                ThrowInternalInconsistency("Describer の ToReal が残っている");
            case Op::Max:
            case Op::Min:
                out += node.op == Op::Max ? "max(" : "min(";
                PushArguments(node.children);
                PushText(")");
                break;
            case Op::SumOver:
            case Op::MaxOver:
            case Op::MinOver:
            case Op::CountOver:
                ExpandAggregate(node, context, out);
                break;
            case Op::Size:
                out += "|";
                PushExpression(*node.children[0]);
                PushText("|");
                break;
            case Op::At:
                PushExpression(*node.children[0]);
                PushText("[");
                PushExpression(*node.children[1]);
                PushText("]");
                break;
            case Op::PositionOf:
                out += "PositionOf(";
                PushArguments(node.children);
                PushText(")");
                break;
            case Op::HasValue:
                out += "HasValue(";
                PushArguments(node.children);
                PushText(")");
                break;
            case Op::ValueOf:
                out += "ValueOf(";
                PushArguments(node.children);
                PushText(")");
                break;
            case Op::ValueOr:
                out += "ValueOr(";
                PushArguments(node.children);
                PushText(")");
                break;
            case Op::Matches:
                ExpandMembership(node, false, out);
                break;
            case Op::KeyOf:
                out += "KeyOf<" + namer_.domain_name(node.key_type) + ">(";
                PushArguments(node.children);
                PushText(")");
                break;
            case Op::Start:
                out += "始(";
                PushArguments(node.children);
                PushText(")");
                break;
            case Op::End:
                out += "終(";
                PushArguments(node.children);
                PushText(")");
                break;
            case Op::IntervalOf:
                out += "[";
                PushArguments(node.children);
                PushText(")");
                break;
        }
        FlushSequence();
    }

    void ExpandMembership(const Node& matches, bool negated, std::string& out) {
        const bool tuple = matches.children.size() > 1;
        if (tuple) {
            out += '(';
        }
        for (std::size_t position = 0; position < matches.children.size(); ++position) {
            if (position > 0) {
                PushText(", ");
            }
            if (tuple) {
                PushExpression(*matches.children[position]);
            } else {
                PushOperand(Op::Equal, *matches.children[position], false);
            }
        }
        PushText(tuple ? (negated ? ") ∉ " : ") ∈ ") : (negated ? " ∉ " : " ∈ "));
        PushText(matches.table->name);
    }

    void ExpandAggregate(const Node& node, const Context* context, std::string& out) {
        context_ = context != nullptr ? &symbolic_ : nullptr;
        switch (node.op) {
            case Op::SumOver:
                out += "Σ_{";
                break;
            case Op::MaxOver:
                out += "max_{";
                break;
            case Op::MinOver:
                out += "min_{";
                break;
            case Op::CountOver:
                out += "#{";
                break;
            case Op::Constant:
            case Op::Index:
            case Op::Read:
            case Op::Negate:
            case Op::Add:
            case Op::Subtract:
            case Op::Multiply:
            case Op::DivReal:
            case Op::DivInt:
            case Op::Equal:
            case Op::NotEqual:
            case Op::Less:
            case Op::LessEq:
            case Op::Greater:
            case Op::GreaterEq:
            case Op::And:
            case Op::Or:
            case Op::Not:
            case Op::If:
            case Op::ToReal:
            case Op::Max:
            case Op::Min:
            case Op::Size:
            case Op::At:
            case Op::PositionOf:
            case Op::HasValue:
            case Op::ValueOf:
            case Op::ValueOr:
            case Op::KeyOf:
            case Op::Matches:
            case Op::Start:
            case Op::End:
            case Op::IntervalOf:
                ThrowInternalInconsistency("ExpandAggregate の集約の種類");
        }
        PushBinder(*node.binder);
        if (node.op == Op::CountOver) {
            PushText("}");
            return;
        }
        PushText("} ");
        const Node& body = *node.children[0];
        Push(WorkKind::Expression, &body, {}, PrecedenceOf(body) != Precedence::Primary);
    }

    std::string NameOfIndex(const Node& index, const Context& context) const {
        for (const Bound& bound : context.env) {
            if (bound.var == index.index.get()) {
                return FormatValue(bound.value, namer_);
            }
        }
        if (context.trace != nullptr) {
            const auto found = context.trace->values.find(&index);
            if (found != context.trace->values.end()) {
                return FormatValue(found->second, namer_);
            }
        }
        return index.index->name;
    }

    const Namer& namer_;
    std::vector<Work> work_;
    std::vector<Work> sequence_;
    std::deque<std::string> owned_;
    const Context* context_ = nullptr;
    Context symbolic_{};
};

}  // namespace nacre::audit::detail

#endif  // NACRE_AUDIT_DETAIL_DESCRIBE_H
