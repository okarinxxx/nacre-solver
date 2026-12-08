#ifndef RADEN_CBLS_WORK_REF_H
#define RADEN_CBLS_WORK_REF_H

#include <tuple>

#include "raden/cbls/work.h"
#include "raden/cbls/work_handle.h"

namespace raden {
namespace testing {
class TestAccessor;
}
namespace cbls {

class NodeDefManager;
namespace detail {
class WorkRefUtility;
}

/**
 * @brief Work 変数への読み書き可能なランタイム参照。
 * @invariant Work 変数 ID は構築時に確定し、以後変わらない。
 */
template <class T>
class WorkRef {
   public:
    const WorkId& GetWorkId() const noexcept { return work_id_; }

   private:
    explicit WorkRef(const WorkId& work_id) : work_id_(work_id) {}

    friend class detail::WorkRefUtility;
    friend class ::raden::testing::TestAccessor;

    WorkId work_id_;
};

namespace detail {
class WorkRefUtility {
   private:
    friend class ::raden::cbls::NodeDefManager;
    friend class ::raden::testing::TestAccessor;

    template <class T>
    static WorkRef<T> TransformHandleToRef(const WorkHandle<T>& work_handle) {
        return WorkRef<T>(work_handle.GetWorkId());
    }

    template <class... H>
    static auto TransformHandleToRef(const std::tuple<H...>& handles) {
        return std::apply([](const auto&... elems) { return std::make_tuple(TransformHandleToRef(elems)...); },
                          handles);
    }
};
}  // namespace detail

}  // namespace cbls
}  // namespace raden

#endif  // RADEN_CBLS_WORK_REF_H
