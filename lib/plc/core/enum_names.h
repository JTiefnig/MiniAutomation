// Display names for enums used as entity values (Status<E>, Setpoint<E>).
//
//   enum class Mode { Off, Auto, Manual };
//   PLC_ENUM_NAMES(Mode, "off", "auto", "manual")   // at global scope
//
// Enumerators must be 0, 1, 2, ... in the order of the names.
#pragma once

#include <cstddef>

namespace mplc {

template <class E>
struct EnumNames {
    static constexpr bool defined = false;
};

}  // namespace mplc

#define PLC_ENUM_NAMES(EnumType, ...)                                              \
    namespace mplc {                                                                \
    template <>                                                                    \
    struct EnumNames<EnumType> {                                                   \
        static constexpr bool defined = true;                                      \
        static constexpr const char* names[] = {__VA_ARGS__};                      \
        static constexpr size_t count = sizeof(names) / sizeof(names[0]);          \
    };                                                                             \
    }
