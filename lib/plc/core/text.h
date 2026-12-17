// Fixed-capacity string value: trivially copyable, no heap, safe to store in an entity.
#pragma once

#include <cstddef>
#include <cstring>
#include <type_traits>

namespace mplc {

template <size_t N>
class Text {
    static_assert(N > 0, "Text<N> needs a capacity of at least one character");

public:
    static constexpr size_t kCapacity = N;

    Text() = default;
    Text(const char* s) { assign(s); }  // NOLINT: implicit on purpose, `name = "boiler"`

    /// Copies s, truncating to N characters. Returns false if s was truncated.
    bool assign(const char* s) {
        size_t i = 0;
        if (s) {
            for (; i < N && s[i] != '\0'; ++i) buf_[i] = s[i];
        }
        const bool fits = !s || s[i] == '\0';
        for (size_t j = i; j <= N; ++j) buf_[j] = '\0';  // keep unused bytes zero
        return fits;
    }

    const char* c_str() const { return buf_; }
    size_t size() const { return std::strlen(buf_); }
    bool empty() const { return buf_[0] == '\0'; }

    friend bool operator==(const Text& a, const Text& b) { return std::strcmp(a.buf_, b.buf_) == 0; }
    friend bool operator!=(const Text& a, const Text& b) { return !(a == b); }
    friend bool operator==(const Text& a, const char* b) { return std::strcmp(a.buf_, b ? b : "") == 0; }
    friend bool operator!=(const Text& a, const char* b) { return !(a == b); }

private:
    char buf_[N + 1] = {};
};

template <class T>
struct IsText : std::false_type {};
template <size_t N>
struct IsText<Text<N>> : std::true_type {};

}  // namespace mplc
