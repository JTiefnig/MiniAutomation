#if defined(ESP_PLATFORM)

#include "ssd1306.h"

#include <Wire.h>

namespace mplc {

bool Ssd1306Display::begin() {
    Wire.begin(sda_, scl_);
    Wire.beginTransmission(address_);
    if (Wire.endTransmission() != 0) {  // the library itself does not check
        Serial.println("[ui] no display found");
        return false;
    }
    if (!oled_.begin(SSD1306_SWITCHCAPVCC, address_, true, false)) return false;
    oled_.cp437(true);
    oled_.setTextWrap(false);
    oled_.setTextSize(1);
    return true;
}

void Ssd1306Display::line(int y, const char* s, bool selected, int x) {
    if (selected) oled_.fillRect(0, y, 128, 8, SSD1306_WHITE);
    oled_.setTextColor(selected ? SSD1306_BLACK : SSD1306_WHITE);
    oled_.setCursor(x, y);
    for (; *s; ++s) {
        const uint8_t c = static_cast<uint8_t>(*s);
        if (c == 0xC2 && static_cast<uint8_t>(s[1]) == 0xB0) {  // degree sign
            oled_.write(0xF8);
            ++s;
        } else if (c < 0x80) {
            oled_.write(c);
        } else if ((c & 0xC0) != 0x80) {
            oled_.write('?');  // not in the font
        }
    }
}

void Ssd1306Display::draw(const Screen& s) {
    oled_.clearDisplay();
    line(0, s.title, false, 0);
    for (size_t i = 0; i < Screen::kRows; ++i) {
        line(8 * (static_cast<int>(i) + 1), s.row[i], static_cast<int>(i) == s.selected, 4);
    }
    oled_.display();
}

}  // namespace mplc

#endif
