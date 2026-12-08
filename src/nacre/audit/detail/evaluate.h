#ifndef NACRE_AUDIT_DETAIL_EVALUATE_H
#define NACRE_AUDIT_DETAIL_EVALUATE_H

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "nacre/audit/detail/interval_sweep.h"
#include "nacre/audit/detail/node.h"
#include "nacre/audit/result.h"
#include "nacre/util/exception.h"
#include "nacre/util/near_equal.h"
#include "nacre/util/type_id.h"

namespace nacre::audit::detail {

struct Unevaluable {
    UnevaluableReason reason;

    bool operator==(const Unevaluable&) const = default;
};

using Evaluated = std::variant<Value, Unevaluable>;

struct Bound {
    const IndexVar* var;
    Value value;
};

[[noreturn]] inline void ThrowInternalInconsistency(const char* where) {
    throw util::Exception(std::string("audit: 評価器の内部の不整合 (") + where +
                          ")。型と定義の検査が塞ぐはずの状態に届きました。ライブラリの不具合です。");
}

using DomainSize = std::function<std::size_t(util::TypeId)>;

using KeyLookup = std::function<std::optional<std::size_t>(util::TypeId, const std::string&)>;

inline std::size_t ListSize(const ListValue& list) {
    std::size_t row = 0;
    if (list.row.has_value()) {
        row = *list.row;
        return list.source->extent(std::span<const std::size_t>(&row, 1));
    }
    return list.source->extent({});
}

inline Value ListElement(const ListValue& list, std::size_t position) {
    std::array<std::size_t, 2> indices{};
    std::size_t count = 0;
    if (list.row.has_value()) {
        indices[count++] = *list.row;
    }
    indices[count++] = position;
    return list.source->read(std::span<const std::size_t>(indices).first(count));
}

class Cursor {
   public:
    static Cursor Open(const BinderSpec& spec, std::span<const Value> bounds, const DomainSize& domain_size) {
        Cursor cursor;
        cursor.source_ = spec.source;
        switch (spec.source) {
            case BinderSource::Domain:
                cursor.key_type_ = spec.index->key_type;
                cursor.end_ = static_cast<std::int64_t>(domain_size(cursor.key_type_));
                break;
            case BinderSource::List:
                cursor.list_ = std::get<ListValue>(bounds[0]);
                cursor.end_ = static_cast<std::int64_t>(ListSize(cursor.list_));
                break;
            case BinderSource::Range:
                cursor.begin_ = std::get<std::int64_t>(bounds[0]);
                cursor.next_ = cursor.begin_;
                cursor.end_ = std::get<std::int64_t>(bounds[1]);
                break;
            case BinderSource::Rows:
                cursor.end_ = static_cast<std::int64_t>(spec.rows->size());
                break;
        }
        return cursor;
    }

    [[nodiscard]] bool Done() const noexcept { return next_ >= end_; }

    [[nodiscard]] std::int64_t Begin() const noexcept { return begin_; }

    [[nodiscard]] std::int64_t End() const noexcept { return end_; }

    Value Take() {
        const std::int64_t position = next_++;
        switch (source_) {
            case BinderSource::Domain:
                return KeyValue{key_type_, static_cast<std::size_t>(position)};
            case BinderSource::List:
                return ListElement(list_, static_cast<std::size_t>(position));
            case BinderSource::Range:
            case BinderSource::Rows:
                return position;
        }
        ThrowInternalInconsistency("Cursor の範囲の元");
    }

   private:
    BinderSource source_ = BinderSource::Domain;
    util::TypeId key_type_ = nullptr;
    ListValue list_{nullptr, std::nullopt};
    std::int64_t begin_ = 0;
    std::int64_t next_ = 0;
    std::int64_t end_ = 0;
};

inline Evaluated FiniteReal(double value) {
    if (!std::isfinite(value)) {
        return Unevaluable{UnevaluableReason::NonFinite};
    }
    return Value{value};
}

inline Evaluated IntToReal(std::int64_t value) {
    if (!util::ExactlyRepresentableAs<double>(value)) {
        return Unevaluable{UnevaluableReason::PrecisionLoss};
    }
    return Value{static_cast<double>(value)};
}

inline Evaluated DivideRounded(std::int64_t lhs, std::int64_t rhs, Round round) {
    switch (util::DivFault(lhs, rhs)) {
        case util::DivisionFault::kNone:
            break;
        case util::DivisionFault::kZeroDivisor:
            return Unevaluable{UnevaluableReason::DivisionByZero};
        case util::DivisionFault::kOverflow:
            return Unevaluable{UnevaluableReason::Overflow};
    }
    const std::int64_t quotient = lhs / rhs;
    const bool exact = quotient * rhs == lhs;
    const bool negative = (lhs < 0) != (rhs < 0);
    switch (round) {
        case Round::TowardZero:
            return Value{quotient};
        case Round::Floor:
            return Value{!exact && negative ? quotient - 1 : quotient};
        case Round::Ceil:
            return Value{!exact && !negative ? quotient + 1 : quotient};
    }
    ThrowInternalInconsistency("DivideRounded の丸めの向き");
}

inline Evaluated Arithmetic(Op op, const Value& lhs, const Value& rhs) {
    if (const auto* a = std::get_if<std::int64_t>(&lhs)) {
        const std::int64_t b = std::get<std::int64_t>(rhs);
        switch (op) {
            case Op::Add:
                return util::AddOverflows(*a, b) ? Evaluated{Unevaluable{UnevaluableReason::Overflow}} : Value{*a + b};
            case Op::Subtract:
                return util::SubOverflows(*a, b) ? Evaluated{Unevaluable{UnevaluableReason::Overflow}} : Value{*a - b};
            case Op::Multiply:
                return util::MulOverflows(*a, b) ? Evaluated{Unevaluable{UnevaluableReason::Overflow}} : Value{*a * b};
            case Op::Constant:
            case Op::Index:
            case Op::Read:
            case Op::Negate:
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
                break;
        }
        ThrowInternalInconsistency("Arithmetic の int64 の演算");
    }
    const double a = std::get<double>(lhs);
    const double b = std::get<double>(rhs);
    switch (op) {
        case Op::Add:
            return FiniteReal(a + b);
        case Op::Subtract:
            return FiniteReal(a - b);
        case Op::Multiply:
            return FiniteReal(a * b);
        case Op::DivReal:
            if (b == 0.0) {
                return Unevaluable{UnevaluableReason::DivisionByZero};
            }
            return FiniteReal(a / b);
        case Op::Constant:
        case Op::Index:
        case Op::Read:
        case Op::Negate:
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
            break;
    }
    ThrowInternalInconsistency("Arithmetic の double の演算");
}

inline bool Compare(Op op, const Value& lhs, const Value& rhs) {
    if (const auto* a = std::get_if<double>(&lhs)) {
        const double b = std::get<double>(rhs);
        const bool close = util::NearEqual(*a, b);
        switch (op) {
            case Op::Equal:
                return close;
            case Op::NotEqual:
                return !close;
            case Op::Less:
                return *a < b && !close;
            case Op::LessEq:
                return *a < b || close;
            case Op::Greater:
                return b < *a && !close;
            case Op::GreaterEq:
                return b < *a || close;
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
                break;
        }
        ThrowInternalInconsistency("Compare の double の比較");
    }
    if (op == Op::Equal) {
        return lhs == rhs;
    }
    if (op == Op::NotEqual) {
        return lhs != rhs;
    }
    const std::int64_t a = std::get<std::int64_t>(lhs);
    const std::int64_t b = std::get<std::int64_t>(rhs);
    switch (op) {
        case Op::Less:
            return a < b;
        case Op::LessEq:
            return a <= b;
        case Op::Greater:
            return a > b;
        case Op::GreaterEq:
            return a >= b;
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
            break;
    }
    ThrowInternalInconsistency("Compare の int64 の比較");
}

inline std::size_t HashValue(const Value& value) noexcept {
    if (const auto* integer = std::get_if<std::int64_t>(&value)) {
        return std::hash<std::int64_t>{}(*integer);
    }
    if (const auto* flag = std::get_if<bool>(&value)) {
        return std::hash<bool>{}(*flag);
    }
    if (const auto* text = std::get_if<std::string>(&value)) {
        return std::hash<std::string>{}(*text);
    }
    if (const auto* key = std::get_if<KeyValue>(&value)) {
        return std::hash<util::TypeId>{}(key->type) * 31 + std::hash<std::size_t>{}(key->index);
    }
    return 0;
}

inline Value EndpointOf(bool start, const Value& span) {
    if (const auto* integers = std::get_if<util::Interval<std::int64_t>>(&span)) {
        return start ? integers->start : integers->end;
    }
    const auto& reals = std::get<util::Interval<double>>(span);
    return start ? reals.start : reals.end;
}

inline Evaluated MakeInterval(const Value& start, const Value& end) {
    if (const auto* integer = std::get_if<std::int64_t>(&start)) {
        const util::Interval<std::int64_t> span{*integer, std::get<std::int64_t>(end)};
        if (IsReversed(span)) {
            return Unevaluable{UnevaluableReason::ReversedInterval};
        }
        return Value{span};
    }
    const util::Interval<double> span{std::get<double>(start), std::get<double>(end)};
    if (IsReversed(span)) {
        return Unevaluable{UnevaluableReason::ReversedInterval};
    }
    return Value{span};
}

inline std::optional<UnevaluableReason> ReadIntervalFault(const Value& value) {
    if (const auto* integers = std::get_if<util::Interval<std::int64_t>>(&value)) {
        return IsReversed(*integers) ? std::optional(UnevaluableReason::ReversedInterval) : std::nullopt;
    }
    if (const auto* reals = std::get_if<util::Interval<double>>(&value)) {
        if (!std::isfinite(reals->start) || !std::isfinite(reals->end)) {
            return UnevaluableReason::NonFinite;
        }
        return IsReversed(*reals) ? std::optional(UnevaluableReason::ReversedInterval) : std::nullopt;
    }
    return std::nullopt;
}

struct ValuesHash {
    std::size_t operator()(const std::vector<Value>& values) const noexcept {
        std::size_t seed = values.size();
        for (const Value& value : values) {
            seed ^= HashValue(value) + 0x9e3779b97f4a7c15ULL + (seed << 6) + (seed >> 2);
        }
        return seed;
    }
};

class TableIndex {
   public:
    explicit TableIndex(const TableSource& source) {
        const std::size_t rows = source.rows();
        first_rows_.reserve(rows);
        std::vector<Value> key(source.columns);
        for (std::size_t row = 0; row < rows; ++row) {
            for (std::size_t column = 0; column < source.columns; ++column) {
                key[column] = source.cell(row, column);
            }
            first_rows_.emplace(key, row);
        }
    }

    [[nodiscard]] std::optional<std::size_t> Find(const std::vector<Value>& key) const {
        const auto found = first_rows_.find(key);
        if (found == first_rows_.end()) {
            return std::nullopt;
        }
        return found->second;
    }

   private:
    std::unordered_map<std::vector<Value>, std::size_t, ValuesHash> first_rows_;
};

struct Trace {
    std::unordered_map<const Node*, Value> values;
    std::unordered_map<const Node*, std::size_t> matched_rows;
    std::vector<const Node*> reads;
    const Node* failed_at = nullptr;
};

class Evaluator {
   public:
    explicit Evaluator(DomainSize domain_size, KeyLookup key_lookup = {})
        : domain_size_(std::move(domain_size)), key_lookup_(std::move(key_lookup)) {}

    Evaluated Evaluate(const Node& root, std::span<const Bound> env, Trace* trace = nullptr) {
        frames_.clear();
        values_.clear();
        indices_.clear();
        locals_.clear();
        aggregates_.clear();
        if (trace != nullptr) {
            trace->values.clear();
            trace->matched_rows.clear();
            trace->reads.clear();
            trace->failed_at = nullptr;
        }
        frames_.emplace_back(&root, std::size_t{0});
        while (!frames_.empty()) {
            if (const std::optional<Unevaluable> failure = Step(env, trace)) {
                return *failure;
            }
        }
        return std::move(values_.back());
    }

   private:
    struct Frame {
        const Node* node;
        std::size_t stage;
    };

    struct AggregateState {
        Cursor cursor;
        std::size_t step = 0;
        std::int64_t integer = 0;
        double real = 0.0;
        std::int64_t count = 0;
        std::optional<Value> best;
    };

    void Produce(const Node& node, Value value, Trace* trace) {
        frames_.pop_back();
        if (trace != nullptr) {
            trace->values.insert_or_assign(&node, value);
        }
        values_.push_back(std::move(value));
    }

    void Finish(const Node& node, Trace* trace) {
        frames_.pop_back();
        if (trace != nullptr) {
            trace->values.insert_or_assign(&node, values_.back());
        }
    }

    static std::optional<Unevaluable> Fail(const Node& node, UnevaluableReason reason, Trace* trace) {
        if (trace != nullptr) {
            trace->failed_at = &node;
        }
        return Unevaluable{reason};
    }

    std::optional<Unevaluable> Settle(const Node& node, Evaluated evaluated, Trace* trace) {
        if (const auto* failure = std::get_if<Unevaluable>(&evaluated)) {
            return Fail(node, failure->reason, trace);
        }
        Produce(node, std::move(std::get<Value>(evaluated)), trace);
        return std::nullopt;
    }

    void Descend(const Node& child) { frames_.emplace_back(&child, std::size_t{0}); }

    const TableIndex& IndexOf(const TableSource& source) {
        const auto found = table_indexes_.find(&source);
        if (found != table_indexes_.end()) {
            return found->second;
        }
        return table_indexes_.emplace(&source, TableIndex(source)).first->second;
    }

    Value Pop() {
        Value value = std::move(values_.back());
        values_.pop_back();
        return value;
    }

    void RecordRead(const Node& node, Trace* trace) const {
        if (trace != nullptr && aggregates_.empty()) {
            trace->reads.push_back(&node);
        }
    }

    const Value& LookUp(const Node& index, std::span<const Bound> env) const {
        for (auto it = locals_.rbegin(); it != locals_.rend(); ++it) {
            if (it->var == index.index.get()) {
                return it->value;
            }
        }
        for (const Bound& bound : env) {
            if (bound.var == index.index.get()) {
                return bound.value;
            }
        }
        ThrowInternalInconsistency("Evaluate の束縛の無い添字");
    }

    std::optional<Unevaluable> Step(std::span<const Bound> env, Trace* trace) {
        Frame& frame = frames_.back();
        const Node& node = *frame.node;
        const std::size_t stage = frame.stage;
        switch (node.op) {
            case Op::Constant:
                Produce(node, node.constant, trace);
                return std::nullopt;
            case Op::Index:
                Produce(node, LookUp(node, env), trace);
                return std::nullopt;
            case Op::Read:
                return StepRead(node, stage, trace);
            case Op::Negate: {
                if (stage == 0) {
                    frame.stage = 1;
                    Descend(*node.children[0]);
                    return std::nullopt;
                }
                const Value operand = Pop();
                if (const auto* integer = std::get_if<std::int64_t>(&operand)) {
                    if (util::SubOverflows(std::int64_t{0}, *integer)) {
                        return Fail(node, UnevaluableReason::Overflow, trace);
                    }
                    Produce(node, Value{-*integer}, trace);
                    return std::nullopt;
                }
                return Settle(node, FiniteReal(-std::get<double>(operand)), trace);
            }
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
            case Op::GreaterEq: {
                if (stage < 2) {
                    frame.stage = stage + 1;
                    Descend(*node.children[stage]);
                    return std::nullopt;
                }
                const Value b = Pop();
                const Value a = Pop();
                if (node.op == Op::DivInt) {
                    return Settle(node, DivideRounded(std::get<std::int64_t>(a), std::get<std::int64_t>(b), node.round),
                                  trace);
                }
                if (node.kind == ValueKind::Bool) {
                    Produce(node, Value{Compare(node.op, a, b)}, trace);
                    return std::nullopt;
                }
                return Settle(node, Arithmetic(node.op, a, b), trace);
            }
            case Op::Max:
            case Op::Min: {
                if (stage < 2) {
                    frame.stage = stage + 1;
                    Descend(*node.children[stage]);
                    return std::nullopt;
                }
                const Value b = Pop();
                const Value a = Pop();
                Produce(node, Preferred(node.op == Op::Max, a, b) ? a : b, trace);
                return std::nullopt;
            }
            case Op::And:
            case Op::Or: {
                if (stage == 0) {
                    frame.stage = 1;
                    Descend(*node.children[0]);
                    return std::nullopt;
                }
                if (stage == 1) {
                    const bool left = std::get<bool>(values_.back());
                    if (node.op == Op::And ? !left : left) {
                        Finish(node, trace);
                        return std::nullopt;
                    }
                    values_.pop_back();
                    frame.stage = 2;
                    Descend(*node.children[1]);
                    return std::nullopt;
                }
                Finish(node, trace);
                return std::nullopt;
            }
            case Op::Not: {
                if (stage == 0) {
                    frame.stage = 1;
                    Descend(*node.children[0]);
                    return std::nullopt;
                }
                const Value operand = Pop();
                Produce(node, Value{!std::get<bool>(operand)}, trace);
                return std::nullopt;
            }
            case Op::If: {
                if (stage == 0) {
                    frame.stage = 1;
                    Descend(*node.children[0]);
                    return std::nullopt;
                }
                if (stage == 1) {
                    const bool condition = std::get<bool>(Pop());
                    frame.stage = 2;
                    Descend(*node.children[condition ? 1 : 2]);
                    return std::nullopt;
                }
                Finish(node, trace);
                return std::nullopt;
            }
            case Op::ToReal: {
                if (stage == 0) {
                    frame.stage = 1;
                    Descend(*node.children[0]);
                    return std::nullopt;
                }
                const Value operand = Pop();
                return Settle(node, IntToReal(std::get<std::int64_t>(operand)), trace);
            }
            case Op::SumOver:
            case Op::MaxOver:
            case Op::MinOver:
            case Op::CountOver:
                return StepAggregate(node, frame, trace);
            case Op::Size: {
                if (stage == 0) {
                    frame.stage = 1;
                    Descend(*node.children[0]);
                    return std::nullopt;
                }
                const ListValue list = std::get<ListValue>(Pop());
                RecordRead(node, trace);
                Produce(node, Value{static_cast<std::int64_t>(ListSize(list))}, trace);
                return std::nullopt;
            }
            case Op::At: {
                if (stage < 2) {
                    frame.stage = stage + 1;
                    Descend(*node.children[stage]);
                    return std::nullopt;
                }
                const std::int64_t position = std::get<std::int64_t>(Pop());
                const ListValue list = std::get<ListValue>(Pop());
                if (position < 0 || static_cast<std::uint64_t>(position) >= ListSize(list)) {
                    return Fail(node, UnevaluableReason::OutOfRange, trace);
                }
                Produce(node, ListElement(list, static_cast<std::size_t>(position)), trace);
                return std::nullopt;
            }
            case Op::PositionOf: {
                if (stage < 2) {
                    frame.stage = stage + 1;
                    Descend(*node.children[stage]);
                    return std::nullopt;
                }
                const Value key = Pop();
                const ListValue list = std::get<ListValue>(Pop());
                const std::size_t size = ListSize(list);
                for (std::size_t position = 0; position < size; ++position) {
                    if (ListElement(list, position) == key) {
                        Produce(node, Value{static_cast<std::int64_t>(position)}, trace);
                        return std::nullopt;
                    }
                }
                Produce(node, Value{NoValue{}}, trace);
                return std::nullopt;
            }
            case Op::HasValue: {
                if (stage == 0) {
                    frame.stage = 1;
                    Descend(*node.children[0]);
                    return std::nullopt;
                }
                const Value operand = Pop();
                Produce(node, Value{!std::holds_alternative<NoValue>(operand)}, trace);
                return std::nullopt;
            }
            case Op::ValueOf: {
                if (stage == 0) {
                    frame.stage = 1;
                    Descend(*node.children[0]);
                    return std::nullopt;
                }
                if (std::holds_alternative<NoValue>(values_.back())) {
                    return Fail(node, UnevaluableReason::NoValue, trace);
                }
                Finish(node, trace);
                return std::nullopt;
            }
            case Op::ValueOr: {
                if (stage == 0) {
                    frame.stage = 1;
                    Descend(*node.children[0]);
                    return std::nullopt;
                }
                if (stage == 1) {
                    if (!std::holds_alternative<NoValue>(values_.back())) {
                        Finish(node, trace);
                        return std::nullopt;
                    }
                    values_.pop_back();
                    frame.stage = 2;
                    Descend(*node.children[1]);
                    return std::nullopt;
                }
                Finish(node, trace);
                return std::nullopt;
            }
            case Op::Start:
            case Op::End: {
                if (stage == 0) {
                    frame.stage = 1;
                    Descend(*node.children[0]);
                    return std::nullopt;
                }
                const Value operand = Pop();
                Produce(node, EndpointOf(node.op == Op::Start, operand), trace);
                return std::nullopt;
            }
            case Op::IntervalOf: {
                if (stage < 2) {
                    frame.stage = stage + 1;
                    Descend(*node.children[stage]);
                    return std::nullopt;
                }
                const Value end = Pop();
                const Value start = Pop();
                return Settle(node, MakeInterval(start, end), trace);
            }
            case Op::Matches: {
                const std::size_t count = node.children.size();
                if (stage < count) {
                    frame.stage = stage + 1;
                    Descend(*node.children[stage]);
                    return std::nullopt;
                }
                key_.resize(count);
                for (std::size_t k = count; k > 0; --k) {
                    key_[k - 1] = Pop();
                }
                const std::optional<std::size_t> row = IndexOf(*node.table).Find(key_);
                if (row.has_value() && trace != nullptr) {
                    trace->matched_rows.insert_or_assign(&node, *row);
                }
                Produce(node, Value{row.has_value()}, trace);
                return std::nullopt;
            }
            case Op::KeyOf: {
                if (stage == 0) {
                    frame.stage = 1;
                    Descend(*node.children[0]);
                    return std::nullopt;
                }
                if (!key_lookup_) {
                    ThrowInternalInconsistency("Evaluate の KeyOf の辞書");
                }
                const Value name = Pop();
                const std::optional<std::size_t> index = key_lookup_(node.key_type, std::get<std::string>(name));
                if (!index.has_value()) {
                    return Fail(node, UnevaluableReason::UnknownName, trace);
                }
                Produce(node, Value{KeyValue{node.key_type, *index}}, trace);
                return std::nullopt;
            }
        }
        ThrowInternalInconsistency("Evaluate の演算の種類");
    }

    static bool Preferred(bool larger, const Value& a, const Value& b) {
        if (const auto* x = std::get_if<std::int64_t>(&a)) {
            const std::int64_t y = std::get<std::int64_t>(b);
            return larger ? *x >= y : *x <= y;
        }
        const double x = std::get<double>(a);
        const double y = std::get<double>(b);
        return larger ? x >= y : x <= y;
    }

    std::optional<Unevaluable> StepAggregate(const Node& node, Frame& frame, Trace* trace) {
        const BinderSpec& spec = *node.binder;
        const std::size_t bound_count = spec.bounds.size();
        const std::size_t stage = frame.stage;
        if (stage < bound_count) {
            frame.stage = stage + 1;
            Descend(*spec.bounds[stage]);
            return std::nullopt;
        }
        if (stage == bound_count) {
            std::array<Value, 2> bounds;
            for (std::size_t k = bound_count; k > 0; --k) {
                bounds[k - 1] = Pop();
            }
            aggregates_.emplace_back(
                Cursor::Open(spec, std::span<const Value>(bounds).first(bound_count), domain_size_));
            locals_.emplace_back(spec.index.get(), Value{});
            frame.stage = bound_count + 1;
            return std::nullopt;
        }
        return DriveAggregate(node, trace);
    }

    std::optional<Unevaluable> DriveAggregate(const Node& node, Trace* trace) {
        const BinderSpec& spec = *node.binder;
        AggregateState& state = aggregates_.back();
        const std::size_t after_filters = 1 + 2 * spec.filters.size();
        for (;;) {
            const std::size_t step = state.step;
            if (step == 0) {
                if (state.cursor.Done()) {
                    CompleteAggregate(node, trace);
                    return std::nullopt;
                }
                locals_.back().value = state.cursor.Take();
                state.step = 1;
            } else if (step < after_filters) {
                if (step % 2 == 1) {
                    state.step = step + 1;
                    Descend(*spec.filters[(step - 1) / 2]);
                    return std::nullopt;
                }
                state.step = std::get<bool>(Pop()) ? step + 1 : 0;
            } else if (step == after_filters) {
                if (node.children.empty()) {
                    ++state.count;
                    state.step = 0;
                } else {
                    state.step = step + 1;
                    Descend(*node.children[0]);
                    return std::nullopt;
                }
            } else {
                if (const std::optional<UnevaluableReason> reason = Accumulate(node, state, Pop())) {
                    return Fail(node, *reason, trace);
                }
                state.step = 0;
            }
        }
    }

    static std::optional<UnevaluableReason> Accumulate(const Node& node, AggregateState& state, const Value& body) {
        switch (node.op) {
            case Op::SumOver:
                if (const auto* integer = std::get_if<std::int64_t>(&body)) {
                    if (util::AddOverflows(state.integer, *integer)) {
                        return UnevaluableReason::Overflow;
                    }
                    state.integer += *integer;
                    return std::nullopt;
                }
                state.real += std::get<double>(body);
                if (!std::isfinite(state.real)) {
                    return UnevaluableReason::NonFinite;
                }
                return std::nullopt;
            case Op::MaxOver:
            case Op::MinOver:
                if (!state.best.has_value() || !Preferred(node.op == Op::MaxOver, *state.best, body)) {
                    state.best = body;
                }
                return std::nullopt;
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
                break;
        }
        ThrowInternalInconsistency("Accumulate の集約の種類");
    }

    void CompleteAggregate(const Node& node, Trace* trace) {
        const AggregateState& state = aggregates_.back();
        Value result;
        switch (node.op) {
            case Op::SumOver:
                result = node.kind == ValueKind::Int ? Value{state.integer} : Value{state.real};
                break;
            case Op::MaxOver:
            case Op::MinOver:
                result = state.best.has_value() ? *state.best : Value{NoValue{}};
                break;
            case Op::CountOver:
                result = Value{state.count};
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
                ThrowInternalInconsistency("CompleteAggregate の集約の種類");
        }
        aggregates_.pop_back();
        locals_.pop_back();
        Produce(node, std::move(result), trace);
    }

    std::optional<Unevaluable> StepRead(const Node& node, std::size_t stage, Trace* trace) {
        const std::size_t dimensions = node.children.size();
        if (stage > 0) {
            const Value position = Pop();
            const std::span<const std::size_t> prefix = std::span<const std::size_t>(indices_).last(stage - 1);
            std::size_t index = 0;
            if (const auto* key = std::get_if<KeyValue>(&position)) {
                index = key->index;
            } else {
                const std::int64_t integer = std::get<std::int64_t>(position);
                if (integer < 0) {
                    return Fail(node, UnevaluableReason::OutOfRange, trace);
                }
                index = static_cast<std::size_t>(integer);
            }
            if (index >= node.input->extent(prefix)) {
                return Fail(node, UnevaluableReason::OutOfRange, trace);
            }
            indices_.push_back(index);
        }
        if (stage < dimensions) {
            frames_.back().stage = stage + 1;
            Descend(*node.children[stage]);
            return std::nullopt;
        }
        if (node.kind == ValueKind::List) {
            const ListValue list{node.input.get(), dimensions == 1 ? std::optional(indices_.back()) : std::nullopt};
            indices_.resize(indices_.size() - dimensions);
            Produce(node, Value{list}, trace);
            return std::nullopt;
        }
        const Value value = node.input->read(std::span<const std::size_t>(indices_).last(dimensions));
        indices_.resize(indices_.size() - dimensions);
        if (const auto* real = std::get_if<double>(&value)) {
            if (!std::isfinite(*real)) {
                return Fail(node, UnevaluableReason::NonFinite, trace);
            }
        }
        if (const std::optional<UnevaluableReason> fault = ReadIntervalFault(value)) {
            return Fail(node, *fault, trace);
        }
        RecordRead(node, trace);
        Produce(node, value, trace);
        return std::nullopt;
    }

    DomainSize domain_size_;
    KeyLookup key_lookup_;
    std::vector<Frame> frames_;
    std::vector<Value> values_;
    std::vector<std::size_t> indices_;
    std::vector<Bound> locals_;
    std::vector<AggregateState> aggregates_;
    std::vector<Value> key_;
    std::unordered_map<const TableSource*, TableIndex> table_indexes_;
};

}  // namespace nacre::audit::detail

#endif  // NACRE_AUDIT_DETAIL_EVALUATE_H
