#include "codec.h"

#include <cctype>
#include <cerrno>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace mplc {
namespace codec {
namespace {

bool isSpace(char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; }

/// Trimmed view [begin, end) of s.
void trim(const char* s, const char*& begin, const char*& end) {
    begin = s;
    while (*begin && isSpace(*begin)) ++begin;
    end = begin + std::strlen(begin);
    while (end > begin && isSpace(end[-1])) --end;
}

bool equalsIgnoreCase(const char* begin, const char* end, const char* word) {
    const size_t n = static_cast<size_t>(end - begin);
    if (std::strlen(word) != n) return false;
    for (size_t i = 0; i < n; ++i) {
        if (std::tolower(static_cast<unsigned char>(begin[i])) !=
            std::tolower(static_cast<unsigned char>(word[i]))) {
            return false;
        }
    }
    return true;
}

bool onlySpaceFrom(const char* p) {
    while (*p) {
        if (!isSpace(*p)) return false;
        ++p;
    }
    return true;
}

bool fits(int written, size_t len) { return written >= 0 && static_cast<size_t>(written) < len; }

}  // namespace

bool decodeBool(const char* s, bool& out) {
    const char *b, *e;
    trim(s, b, e);
    static const char* const kTrue[] = {"on", "true", "1"};
    static const char* const kFalse[] = {"off", "false", "0"};
    for (const char* w : kTrue) {
        if (equalsIgnoreCase(b, e, w)) {
            out = true;
            return true;
        }
    }
    for (const char* w : kFalse) {
        if (equalsIgnoreCase(b, e, w)) {
            out = false;
            return true;
        }
    }
    return false;
}

bool decodeSigned(const char* s, int64_t& out) {
    const char *b, *e;
    trim(s, b, e);
    if (b == e) return false;
    char* end = nullptr;
    errno = 0;
    const long long v = std::strtoll(b, &end, 10);
    if (errno == ERANGE || end == b || !onlySpaceFrom(end)) return false;
    out = static_cast<int64_t>(v);
    return true;
}

bool decodeUnsigned(const char* s, uint64_t& out) {
    const char *b, *e;
    trim(s, b, e);
    if (b == e || *b == '-') return false;  // strtoull silently wraps negative input
    char* end = nullptr;
    errno = 0;
    const unsigned long long v = std::strtoull(b, &end, 10);
    if (errno == ERANGE || end == b || !onlySpaceFrom(end)) return false;
    out = static_cast<uint64_t>(v);
    return true;
}

bool decodeFloat(const char* s, double& out) {
    const char *b, *e;
    trim(s, b, e);
    if (b == e) return false;
    char* end = nullptr;
    errno = 0;
    const double v = std::strtod(b, &end);
    if (errno == ERANGE || end == b || !onlySpaceFrom(end) || !std::isfinite(v)) return false;
    out = v;
    return true;
}

bool decodeEnum(const char* s, const char* const* names, size_t count, size_t& index) {
    const char *b, *e;
    trim(s, b, e);
    for (size_t i = 0; i < count; ++i) {
        if (equalsIgnoreCase(b, e, names[i])) {
            index = i;
            return true;
        }
    }
    return false;
}

bool encodeBool(bool v, char* buf, size_t len) { return encodeString(v ? "ON" : "OFF", buf, len); }

bool encodeSigned(int64_t v, char* buf, size_t len) {
    return fits(std::snprintf(buf, len, "%" PRId64, v), len);
}

bool encodeUnsigned(uint64_t v, char* buf, size_t len) {
    return fits(std::snprintf(buf, len, "%" PRIu64, v), len);
}

bool encodeFloat(double v, char* buf, size_t len) {
    if (!std::isfinite(v)) return false;
    return fits(std::snprintf(buf, len, "%.7g", v), len);
}

bool encodeString(const char* s, char* buf, size_t len) {
    const size_t n = std::strlen(s);
    if (n >= len) return false;
    std::memcpy(buf, s, n + 1);
    return true;
}

}  // namespace codec
}  // namespace mplc
