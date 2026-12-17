// Text codec for entity values: what MQTT payloads, UI input and logs use.
//
// Formats: bool "ON"/"OFF" (decodes on/off/true/false/1/0, any case), integers in
// decimal, floats with up to 7 significant digits, Text<N> verbatim, enums by name.
// Decoding is strict: surrounding whitespace is allowed, anything else that is not
// part of the value makes the decode fail, and out-of-range numbers are rejected.
#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <type_traits>

#include "enum_names.h"
#include "text.h"

namespace mplc {
namespace codec {

bool decodeBool(const char* s, bool& out);
bool decodeSigned(const char* s, int64_t& out);
bool decodeUnsigned(const char* s, uint64_t& out);
bool decodeFloat(const char* s, double& out);
bool decodeEnum(const char* s, const char* const* names, size_t count, size_t& index);

bool encodeBool(bool v, char* buf, size_t len);
bool encodeSigned(int64_t v, char* buf, size_t len);
bool encodeUnsigned(uint64_t v, char* buf, size_t len);
bool encodeFloat(double v, char* buf, size_t len);
bool encodeString(const char* s, char* buf, size_t len);

/// True for value types the codec can convert to and from text.
template <class T>
constexpr bool hasCodec() {
    if constexpr (std::is_enum<T>::value) {
        return EnumNames<T>::defined;
    } else {
        return std::is_arithmetic<T>::value || IsText<T>::value;
    }
}

/// Parses s into out. On failure out is unchanged and false is returned.
template <class T>
bool decode(const char* s, T& out) {
    if (!s) return false;
    if constexpr (std::is_same<T, bool>::value) {
        return decodeBool(s, out);
    } else if constexpr (std::is_enum<T>::value) {
        if constexpr (EnumNames<T>::defined) {
            size_t index = 0;
            if (!decodeEnum(s, EnumNames<T>::names, EnumNames<T>::count, index)) return false;
            out = static_cast<T>(index);
            return true;
        } else {
            return false;
        }
    } else if constexpr (std::is_integral<T>::value && std::is_signed<T>::value) {
        int64_t v = 0;
        if (!decodeSigned(s, v)) return false;
        if (v < static_cast<int64_t>(std::numeric_limits<T>::min()) ||
            v > static_cast<int64_t>(std::numeric_limits<T>::max())) {
            return false;
        }
        out = static_cast<T>(v);
        return true;
    } else if constexpr (std::is_integral<T>::value) {
        uint64_t v = 0;
        if (!decodeUnsigned(s, v)) return false;
        if (v > static_cast<uint64_t>(std::numeric_limits<T>::max())) return false;
        out = static_cast<T>(v);
        return true;
    } else if constexpr (std::is_floating_point<T>::value) {
        double v = 0;
        if (!decodeFloat(s, v)) return false;
        const double limit = static_cast<double>(std::numeric_limits<T>::max());
        if (v > limit || v < -limit) return false;
        out = static_cast<T>(v);
        return true;
    } else if constexpr (IsText<T>::value) {
        T tmp;
        if (!tmp.assign(s)) return false;  // too long: reject instead of truncating
        out = tmp;
        return true;
    } else {
        return false;
    }
}

/// Writes v as NUL-terminated text into buf. Returns false if it does not fit.
template <class T>
bool encode(const T& v, char* buf, size_t len) {
    if (!buf || len == 0) return false;
    if constexpr (std::is_same<T, bool>::value) {
        return encodeBool(v, buf, len);
    } else if constexpr (std::is_enum<T>::value) {
        if constexpr (EnumNames<T>::defined) {
            const size_t index = static_cast<size_t>(v);
            if (index >= EnumNames<T>::count) return false;
            return encodeString(EnumNames<T>::names[index], buf, len);
        } else {
            return false;
        }
    } else if constexpr (std::is_integral<T>::value && std::is_signed<T>::value) {
        return encodeSigned(v, buf, len);
    } else if constexpr (std::is_integral<T>::value) {
        return encodeUnsigned(v, buf, len);
    } else if constexpr (std::is_floating_point<T>::value) {
        return encodeFloat(v, buf, len);
    } else if constexpr (IsText<T>::value) {
        return encodeString(v.c_str(), buf, len);
    } else {
        return false;
    }
}

}  // namespace codec
}  // namespace mplc
