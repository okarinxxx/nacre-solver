#ifndef RADEN_CBLS_DETAIL_CONST_ORDER_H
#define RADEN_CBLS_DETAIL_CONST_ORDER_H

#include <cstddef>
#include <vector>

#include "raden/cbls/detail/ordered_storage.h"
#include "raden/cbls/ordered_container.h"
#include "raden/cbls/sequence_op.h"
#include "raden/util/strong_id.h"

namespace raden::cbls::detail {

template <raden::util::StrongIdType T>
class ConstOrder : private OrderedStorage<T> {
    using Base = OrderedStorage<T>;

   public:
    using value_type = T;

    ConstOrder(const std::size_t key_space_size, const std::vector<T>& keys) : Base(key_space_size, keys) {}

    using Base::back;
    using Base::begin;
    using Base::contains;
    using Base::empty;
    using Base::end;
    using Base::front;
    using Base::GetMaxElemCount;
    using Base::GetPosition;
    using Base::IteratorAt;
    using Base::size;
    using Base::operator[];

    const SequenceOperations<T>& GetOperations() const noexcept { return operations_; }

    bool operator==(const ConstOrder& other) const noexcept {
        return static_cast<const Base&>(*this) == static_cast<const Base&>(other);
    }

   private:
    SequenceOperations<T> operations_{};
};

}  // namespace raden::cbls::detail

#endif  // RADEN_CBLS_DETAIL_CONST_ORDER_H
