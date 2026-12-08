#ifndef RADEN_AUDIT_DETAIL_RULE_CHECK_H
#define RADEN_AUDIT_DETAIL_RULE_CHECK_H

#include <cstddef>
#include <functional>
#include <map>
#include <ranges>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "raden/audit/detail/evaluate.h"
#include "raden/audit/detail/node.h"
#include "raden/util/exception.h"
#include "raden/util/type_id.h"

namespace raden::audit::detail {

inline void RequireDomain(util::TypeId key_type, const std::function<bool(util::TypeId)>& has_domain,
                          const std::string& where) {
    if (key_type != nullptr && !has_domain(key_type)) {
        throw util::Exception(
            "audit::Checker::Add: " + where +
            " のキー型の定義域が登録されていません。制約を足す前に Checker::AddDomain<キー型>(名前, 件数) か "
            "AddDomain(名前, 辞書) で登録してください。");
    }
}

class DefinitionChecker {
   public:
    DefinitionChecker(const std::function<bool(util::TypeId)>& has_domain,
                      const std::function<bool(util::TypeId)>& has_name_dictionary)
        : has_domain_(has_domain), has_name_dictionary_(has_name_dictionary) {
        scopes_.emplace_back(kRoot, nullptr);
    }

    void CheckRule(const RuleNode& rule) {
        std::size_t scope = kRoot;
        const RuleNode* current = &rule;
        while (current->kind == RuleKind::ForAll) {
            const BinderSpec& spec = *current->binder;
            for (const auto& bound : spec.bounds) {
                CheckExpression(*bound, scope);
            }
            scope = Enter(spec, scope, "ForAll の");
            for (const auto& filter : spec.filters) {
                CheckExpression(*filter, scope);
            }
            current = current->body.get();
        }
        CheckLeaf(*current, scope);
    }

   private:
    static constexpr std::size_t kRoot = 0;

    struct Scope {
        std::size_t parent;
        const IndexVar* var;
    };

    struct Item {
        const Node* node;
        std::size_t scope;
    };

    void CheckLeaf(const RuleNode& leaf, std::size_t scope) {
        switch (leaf.kind) {
            case RuleKind::Predicate:
                CheckExpression(*leaf.predicate, scope);
                return;
            case RuleKind::AllDifferent:
            case RuleKind::ExactlyOnce:
            case RuleKind::AtLeastOnce:
            case RuleKind::NoOverlap:
            case RuleKind::Cumulative: {
                const BinderSpec& spec = *leaf.binder;
                for (const auto& bound : spec.bounds) {
                    CheckExpression(*bound, scope);
                }
                const std::size_t inner = Enter(spec, scope, "組み込みの");
                for (const auto& filter : spec.filters) {
                    CheckExpression(*filter, inner);
                }
                for (std::size_t position = 0; position < leaf.operands.size(); ++position) {
                    const bool outer = leaf.kind == RuleKind::Cumulative && position == kCumulativeCapacity;
                    CheckExpression(*leaf.operands[position], outer ? scope : inner);
                }
                return;
            }
            case RuleKind::Subset:
                for (const auto& operand : leaf.operands) {
                    CheckExpression(*operand, scope);
                }
                return;
            case RuleKind::ForAll:
                break;
        }
        ThrowInternalInconsistency("DefinitionChecker の葉の種類");
    }

    bool IsBound(std::size_t scope, const IndexVar* var) const {
        for (std::size_t current = scope; current != kRoot; current = scopes_[current].parent) {
            if (scopes_[current].var == var) {
                return true;
            }
        }
        return false;
    }

    std::size_t Enter(const BinderSpec& spec, std::size_t scope, const std::string& owner) {
        const IndexVar* index = spec.index.get();
        for (std::size_t current = scope; current != kRoot; current = scopes_[current].parent) {
            const IndexVar* outer = scopes_[current].var;
            if (outer == index) {
                throw util::Exception(
                    "audit::Checker::Add: 添字 '" + index->name +
                    "' を入れ子の ForAll・集約で 2 回量化しています。内側には別の Index を作って使ってください。");
            }
            if (outer->name == index->name) {
                throw util::Exception("audit::Checker::Add: 入れ子の ForAll・集約の添字の名前 '" + index->name +
                                      "' が外側と重なっています。内側の Index に別の名前を付けてください。");
            }
        }
        if (spec.source == BinderSource::Domain) {
            RequireDomain(index->key_type, has_domain_, owner + "添字 '" + index->name + "'");
        }
        const auto [found, inserted] = scope_ids_.emplace(std::make_pair(scope, index), scopes_.size());
        if (inserted) {
            scopes_.emplace_back(scope, index);
        }
        return found->second;
    }

    void CheckExpression(const Node& root, std::size_t root_scope) {
        std::vector<Item> pending{Item{&root, root_scope}};
        while (!pending.empty()) {
            const Item item = pending.back();
            pending.pop_back();
            const Node& node = *item.node;
            if (!visited_.emplace(item.node, item.scope).second) {
                continue;
            }
            if (node.op == Op::Index && !IsBound(item.scope, node.index.get())) {
                throw util::Exception(
                    "audit::Checker::Add: 添字 '" + node.index->name +
                    "' が、それを囲む ForAll か集約 (Sum・Max・Min・Count) で量化されていません。ForAll(" +
                    node.index->name + ", 本体) の本体か、集約の範囲の絞り込みと本体の中で使ってください。");
            }
            if (node.op == Op::Read) {
                for (const util::TypeId key_type : node.input->key_types) {
                    RequireDomain(key_type, has_domain_, "入力 '" + node.input->name + "' の添字");
                }
            }
            RequireDomain(node.key_type, has_domain_, "キーの値の式");
            if (node.op == Op::KeyOf && !has_name_dictionary_(node.key_type)) {
                throw util::Exception(
                    "audit::Checker::Add: KeyOf のキー型の定義域が、元のキーが std::string の辞書で登録されていません。"
                    "KeyOf は文字列の名前を辞書で引くので、Checker::AddDomain(名前, IdRemapper<std::string, キー型>) で"
                    "登録してください (件数で登録した定義域と、元のキーが std::string "
                    "でない辞書の定義域には使えません)。");
            }
            std::size_t child_scope = item.scope;
            if (node.binder != nullptr) {
                child_scope = Enter(*node.binder, item.scope, "集約の");
            }
            for (const auto& child : node.children | std::views::reverse) {
                pending.emplace_back(child.get(), child_scope);
            }
            if (node.binder != nullptr) {
                for (const auto& filter : node.binder->filters | std::views::reverse) {
                    pending.emplace_back(filter.get(), child_scope);
                }
                for (const auto& bound : node.binder->bounds | std::views::reverse) {
                    pending.emplace_back(bound.get(), item.scope);
                }
            }
        }
    }

    const std::function<bool(util::TypeId)>& has_domain_;
    const std::function<bool(util::TypeId)>& has_name_dictionary_;
    std::vector<Scope> scopes_;
    std::map<std::pair<std::size_t, const IndexVar*>, std::size_t> scope_ids_;
    std::set<std::pair<const Node*, std::size_t>> visited_;
};

inline void CheckRuleDefinition(const RuleNode& rule, const std::function<bool(util::TypeId)>& has_domain,
                                const std::function<bool(util::TypeId)>& has_name_dictionary) {
    DefinitionChecker(has_domain, has_name_dictionary).CheckRule(rule);
}

}  // namespace raden::audit::detail

#endif  // RADEN_AUDIT_DETAIL_RULE_CHECK_H
