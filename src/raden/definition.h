#ifndef RADEN_DEFINITION_H
#define RADEN_DEFINITION_H

namespace raden {

#ifdef NDEBUG
constexpr bool kIsDebug = false;
#else
constexpr bool kIsDebug = true;
#endif

}  // namespace raden

#endif  // RADEN_DEFINITION_H
