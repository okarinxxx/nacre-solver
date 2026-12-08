#ifndef NACRE_CBLS_DETAIL_COMPILE_PHASE_H
#define NACRE_CBLS_DETAIL_COMPILE_PHASE_H

#include <string>

#include "nacre/util/exception.h"

namespace nacre::cbls::detail {

inline void ThrowIfCompiled(const bool compiled, const char* func_name) {
    if (compiled) [[unlikely]] {
        throw nacre::util::Exception("モデルがコンパイル済みのため、関数を実行できません。" +
                                         std::string(func_name));
    }
}

inline void ThrowIfUncompiled(const bool compiled, const char* func_name) {
    if (!compiled) [[unlikely]] {
        throw nacre::util::Exception("モデルがコンパイルされていないため、関数を実行できません。" +
                                         std::string(func_name));
    }
}

}  // namespace nacre::cbls::detail

#endif  // NACRE_CBLS_DETAIL_COMPILE_PHASE_H
