#ifndef NACRE_DEFINITION_H
#define NACRE_DEFINITION_H

namespace nacre {

#ifdef NDEBUG
constexpr bool kIsDebug = false;
#else
constexpr bool kIsDebug = true;
#endif

}  // namespace nacre

#endif  // NACRE_DEFINITION_H
