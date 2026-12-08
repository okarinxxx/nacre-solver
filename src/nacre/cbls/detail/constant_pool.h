#ifndef NACRE_CBLS_DETAIL_CONSTANT_POOL_H
#define NACRE_CBLS_DETAIL_CONSTANT_POOL_H

#include <concepts>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>

#include "nacre/util/exception.h"
#include "nacre/util/hash.h"
#include "nacre/util/strong_id.h"
#include "nacre/util/type_id.h"

namespace nacre::cbls {

struct ConstantTag {};

using ConstantId = nacre::util::StrongId<ConstantTag>;

template <class T>
struct InternedConstant {
    std::shared_ptr<const T> value;
    ConstantId id;
};

namespace detail {

struct ConstantName {
    std::string name;
    std::string description;
};

template <class T>
concept ContentInternable = nacre::util::ContentHashable<T> && std::equality_comparable<T>;

class ConstantPool {
   public:
    template <class T>
    InternedConstant<T> Intern(std::shared_ptr<const T> value) {
        if (!value) [[unlikely]] {
            throw nacre::util::Exception("空の共有定数は intern できません。");
        }
        const nacre::util::TypeId type_id = nacre::util::TypeIdOf<T>();
        if (const auto known = by_address_.find(value.get()); known != by_address_.end()) {
            if (known->second.type_id != type_id) [[unlikely]] {
                throw nacre::util::Exception("同一アドレスの共有定数が異なる型で intern 済みです。");
            }
            return InternedConstant<T>{std::move(value), known->second.id};
        }

        if constexpr (ContentInternable<T>) {
            const std::uint64_t content_hash = nacre::util::ContentHash(*value);
            const auto range = by_content_.equal_range(content_hash);
            for (auto it = range.first; it != range.second; ++it) {
                if (it->second.type_id != type_id) {
                    continue;
                }
                std::shared_ptr<const T> existing = std::static_pointer_cast<const T>(it->second.value);
                if (*existing == *value) {
                    return InternedConstant<T>{std::move(existing), it->second.id};
                }
            }
            const ConstantId id = ConstantId::FromIndex(next_index_++);
            by_content_.emplace(content_hash, Entry{type_id, id, value});
            by_address_.emplace(value.get(), Entry{type_id, id, value});
            return InternedConstant<T>{std::move(value), id};
        } else {
            const ConstantId id = ConstantId::FromIndex(next_index_++);
            by_address_.emplace(value.get(), Entry{type_id, id, value});
            return InternedConstant<T>{std::move(value), id};
        }
    }

    template <class T>
    InternedConstant<T> Intern(T value) {
        return Intern(std::make_shared<const T>(std::move(value)));
    }

    std::size_t size() const noexcept { return next_index_; }

    void SetName(const ConstantId id, std::string name, std::string description) {
        names_.insert_or_assign(id, ConstantName{std::move(name), std::move(description)});
    }

    const std::map<ConstantId, ConstantName>& Names() const noexcept { return names_; }

   private:
    struct Entry {
        nacre::util::TypeId type_id;
        ConstantId id;
        std::shared_ptr<const void> value;
    };

    std::unordered_multimap<std::uint64_t, Entry> by_content_;
    std::unordered_map<const void*, Entry> by_address_;
    std::map<ConstantId, ConstantName> names_;
    std::size_t next_index_ = 0;
};

}  // namespace detail

}  // namespace nacre::cbls

#endif  // NACRE_CBLS_DETAIL_CONSTANT_POOL_H
