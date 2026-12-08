#ifndef NACRE_CBLS_WORK_REF_H
#define NACRE_CBLS_WORK_REF_H

#include <tuple>

#include "nacre/cbls/work.h"
#include "nacre/cbls/work_handle.h"

namespace nacre {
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
    friend class ::nacre::testing::TestAccessor;

    WorkId work_id_;
};

namespace detail {
class WorkRefUtility {
   private:
    friend class ::nacre::cbls::NodeDefManager;
    friend class ::nacre::testing::TestAccessor;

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
}  // namespace nacre

#endif  // NACRE_CBLS_WORK_REF_H
