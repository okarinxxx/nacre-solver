#ifndef RADEN_AUDIT_ROUND_H
#define RADEN_AUDIT_ROUND_H

#include <cstdint>

namespace raden::audit {

enum class Round : std::uint8_t {
    Floor,
    Ceil,
    TowardZero,
};

}  // namespace raden::audit

#endif  // RADEN_AUDIT_ROUND_H
