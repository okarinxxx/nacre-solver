#ifndef NACRE_AUDIT_DETAIL_NODE_H
#define NACRE_AUDIT_DETAIL_NODE_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include "nacre/audit/round.h"
#include "nacre/util/interval.h"
#include "nacre/util/type_id.h"

namespace nacre::audit::detail {

enum class ValueKind : std::uint8_t {
    Int,
    Real,
    Bool,
    Key,
    List,
    String,
    IntInterval,
    RealInterval,
    Optional,
};

struct KeyValue {
    util::TypeId type;
    std::size_t index;

    bool operator==(const KeyValue&) const = default;
};

struct InputSource;

struct ListValue {
    const InputSource* source;
    std::optional<std::size_t> row;

    bool operator==(const ListValue&) const = default;
};

struct NoValue {
    bool operator==(const NoValue&) const = default;
};

using Value = std::variant<std::int64_t, double, bool, KeyValue, ListValue, std::string, util::Interval<std::int64_t>,
                           util::Interval<double>, NoValue>;

static_assert(
    std::is_same_v<std::variant_alternative_t<static_cast<std::size_t>(ValueKind::Int), Value>, std::int64_t>);
static_assert(std::is_same_v<std::variant_alternative_t<static_cast<std::size_t>(ValueKind::Real), Value>, double>);
static_assert(std::is_same_v<std::variant_alternative_t<static_cast<std::size_t>(ValueKind::Bool), Value>, bool>);
static_assert(std::is_same_v<std::variant_alternative_t<static_cast<std::size_t>(ValueKind::Key), Value>, KeyValue>);
static_assert(std::is_same_v<std::variant_alternative_t<static_cast<std::size_t>(ValueKind::List), Value>, ListValue>);
static_assert(
    std::is_same_v<std::variant_alternative_t<static_cast<std::size_t>(ValueKind::String), Value>, std::string>);
static_assert(std::is_same_v<std::variant_alternative_t<static_cast<std::size_t>(ValueKind::IntInterval), Value>,
                             util::Interval<std::int64_t>>);
static_assert(std::is_same_v<std::variant_alternative_t<static_cast<std::size_t>(ValueKind::RealInterval), Value>,
                             util::Interval<double>>);
static_assert(std::variant_size_v<Value> == static_cast<std::size_t>(ValueKind::Optional) + 1);

enum class Op : std::uint8_t {
    Constant,
    Index,
    Read,
    Negate,
    Add,
    Subtract,
    Multiply,
    DivReal,
    DivInt,
    Equal,
    NotEqual,
    Less,
    LessEq,
    Greater,
    GreaterEq,
    And,
    Or,
    Not,
    If,
    ToReal,
    Max,
    Min,
    SumOver,
    MaxOver,
    MinOver,
    CountOver,
    Size,
    At,
    PositionOf,
    HasValue,
    ValueOf,
    ValueOr,
    Matches,
    KeyOf,
    Start,
    End,
    IntervalOf,
};

struct IndexVar {
    std::string name;
    util::TypeId key_type;
};

struct InputSource {
    std::string name;
    std::vector<util::TypeId> key_types;
    std::function<std::size_t(std::span<const std::size_t> prefix)> extent;
    std::function<Value(std::span<const std::size_t> indices)> read;
    std::string field;
};

struct RowLabel {
    std::string field;
    std::function<Value(std::size_t row)> read;
};

struct RowsSource {
    std::string name;
    std::function<std::size_t()> size;
    std::vector<RowLabel> labels;
};

struct TableSource {
    std::string name;
    std::size_t columns;
    std::function<std::size_t()> rows;
    std::function<Value(std::size_t row, std::size_t column)> cell;
};

enum class BinderSource : std::uint8_t {
    Domain,
    List,
    Range,
    Rows,
};

struct Node;

using NodeList = std::vector<std::shared_ptr<const Node>>;

class NodeChildren : public NodeList {
   public:
    using NodeList::NodeList;
    NodeChildren(NodeList&& nodes) : NodeList(std::move(nodes)) {}
    NodeChildren(const NodeChildren&) = default;
    NodeChildren(NodeChildren&&) = default;
    NodeChildren& operator=(const NodeChildren&) = default;
    NodeChildren& operator=(NodeChildren&&) = default;
    ~NodeChildren();
};

struct BinderSpec {
    std::shared_ptr<const IndexVar> index;
    BinderSource source;
    NodeChildren bounds;
    NodeChildren filters;
    std::shared_ptr<const RowsSource> rows;
};

struct Node {
    Op op;
    ValueKind kind;
    util::TypeId key_type = nullptr;
    NodeChildren children;
    Value constant{};
    std::shared_ptr<const IndexVar> index;
    std::shared_ptr<const InputSource> input;
    Round round = Round::TowardZero;
    std::shared_ptr<const BinderSpec> binder;
    std::shared_ptr<const TableSource> table;
};

inline NodeList*& PendingNodeReleases() noexcept {
    thread_local NodeList* pending = nullptr;
    return pending;
}

inline NodeChildren::~NodeChildren() {
    if (empty()) {
        return;
    }
    NodeList*& pending = PendingNodeReleases();
    if (pending != nullptr) {
        for (std::shared_ptr<const Node>& child : *this) {
            pending->push_back(std::move(child));
        }
        return;
    }
    NodeList queue = std::move(static_cast<NodeList&>(*this));
    pending = &queue;
    while (!queue.empty()) {
        const std::shared_ptr<const Node> next = std::move(queue.back());
        queue.pop_back();
    }
    pending = nullptr;
}

enum class RuleKind : std::uint8_t {
    Predicate,
    ForAll,
    AllDifferent,
    ExactlyOnce,
    AtLeastOnce,
    Subset,
    NoOverlap,
    Cumulative,
};

inline constexpr std::size_t kIntervalSpan = 0;
inline constexpr std::size_t kCumulativeDemand = 1;
inline constexpr std::size_t kCumulativeCapacity = 2;

struct RuleNode {
    RuleKind kind;
    std::shared_ptr<const Node> predicate;
    std::shared_ptr<const BinderSpec> binder;
    std::shared_ptr<const RuleNode> body;
    NodeChildren operands;
};

}  // namespace nacre::audit::detail

#endif  // NACRE_AUDIT_DETAIL_NODE_H
