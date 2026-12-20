// Append-only JSON writer into a fixed buffer, for discovery and commissioning replies.
#pragma once

#include <cstddef>
#include <cstdio>
#include <cstring>

#include "codec.h"

namespace mplc {

class JsonWriter {
public:
    JsonWriter(char* buf, size_t len) : buf_(buf), len_(len) {
        if (len_) buf_[0] = '\0';
    }

    JsonWriter& beginObject(const char* key = nullptr) { return open(key, '{'); }
    JsonWriter& endObject() { return close('}'); }
    JsonWriter& beginArray(const char* key = nullptr) { return open(key, '['); }
    JsonWriter& endArray() { return close(']'); }

    JsonWriter& string(const char* key, const char* v) {
        prefix(key);
        quoted(v);
        return *this;
    }
    JsonWriter& number(const char* key, double v) {
        char tmp[32];
        prefix(key);
        raw(codec::encodeFloat(v, tmp, sizeof tmp) ? tmp : "null");
        return *this;
    }
    JsonWriter& boolean(const char* key, bool v) {
        prefix(key);
        raw(v ? "true" : "false");
        return *this;
    }

    /// False if the buffer was too small; the content is then incomplete.
    bool ok() const { return !overflow_; }
    size_t size() const { return n_; }

private:
    JsonWriter& open(const char* key, char c) {
        prefix(key);
        put(c);
        comma_ = false;
        return *this;
    }
    JsonWriter& close(char c) {
        put(c);
        comma_ = true;
        return *this;
    }
    void prefix(const char* key) {
        if (comma_) put(',');
        comma_ = true;
        if (key) {
            quoted(key);
            put(':');
        }
    }
    void quoted(const char* s) {
        put('"');
        for (; *s; ++s) {
            const unsigned char c = static_cast<unsigned char>(*s);
            if (c == '"' || c == '\\') {
                put('\\');
                put(*s);
            } else if (c < 0x20) {
                char tmp[8];
                std::snprintf(tmp, sizeof tmp, "\\u%04x", c);
                raw(tmp);
            } else {
                put(*s);
            }
        }
        put('"');
    }
    void raw(const char* s) {
        while (*s) put(*s++);
    }
    void put(char c) {
        if (n_ + 1 >= len_) {
            overflow_ = true;
            return;
        }
        buf_[n_++] = c;
        buf_[n_] = '\0';
    }

    char* buf_;
    size_t len_;
    size_t n_ = 0;
    bool comma_ = false;
    bool overflow_ = false;
};

}  // namespace mplc
