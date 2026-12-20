// What the menu draws and how it is operated, independent of display and buttons.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace mplc {

/// One text screen: a title and rows of at most kCols characters (UTF-8).
struct Screen {
    static constexpr size_t kCols = 21;  // 128 px at 6 px per character
    static constexpr size_t kRows = 7;   // below the title
    static constexpr size_t kBytes = 48;

    char title[kBytes] = {};
    char row[kRows][kBytes] = {};
    int selected = -1;  ///< highlighted row, -1 = none

    bool operator==(const Screen& o) const {
        if (selected != o.selected || std::strcmp(title, o.title) != 0) return false;
        for (size_t i = 0; i < kRows; ++i) {
            if (std::strcmp(row[i], o.row[i]) != 0) return false;
        }
        return true;
    }
    bool operator!=(const Screen& o) const { return !(*this == o); }
};

class Display {
public:
    virtual ~Display() = default;
    virtual bool begin() = 0;
    virtual void draw(const Screen& s) = 0;
};

/// Up/Down move the cursor or change a value, both wrapping around, so that a single
/// button can do everything: short press = Down, long press = Enter.
enum class Key : uint8_t { None, Up, Down, Enter, Back };

}  // namespace mplc
