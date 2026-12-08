#ifndef NACRE_AUDIT_ROUND_H
#define NACRE_AUDIT_ROUND_H

#include <cstdint>

namespace nacre::audit {

enum class Round : std::uint8_t {
    Floor,
    Ceil,
    TowardZero,
};

}  // namespace nacre::audit

#endif  // NACRE_AUDIT_ROUND_H
