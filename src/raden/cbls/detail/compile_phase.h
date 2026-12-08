#ifndef RADEN_CBLS_DETAIL_COMPILE_PHASE_H
#define RADEN_CBLS_DETAIL_COMPILE_PHASE_H

#include <string>

#include "raden/util/exception.h"

namespace raden::cbls::detail {

inline void ThrowIfCompiled(const bool compiled, const char* func_name) {
    if (compiled) [[unlikely]] {
        throw raden::util::Exception("モデルがコンパイル済みのため、関数を実行できません。" +
                                         std::string(func_name));
    }
}

inline void ThrowIfUncompiled(const bool compiled, const char* func_name) {
    if (!compiled) [[unlikely]] {
        throw raden::util::Exception("モデルがコンパイルされていないため、関数を実行できません。" +
                                         std::string(func_name));
    }
}

}  // namespace raden::cbls::detail

#endif  // RADEN_CBLS_DETAIL_COMPILE_PHASE_H
