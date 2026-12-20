// Display adapter for a 128x64 SSD1306 OLED on I2C.
#pragma once

#if defined(ESP_PLATFORM)

#include <Adafruit_SSD1306.h>

#include "../ui/screen.h"

namespace mplc {

class Ssd1306Display : public Display {
public:
    Ssd1306Display(uint8_t sda, uint8_t scl, uint8_t address = 0x3C)
        : oled_(128, 64, &Wire, -1), sda_(sda), scl_(scl), address_(address) {}

    bool begin() override;  ///< false if no display answers
    void draw(const Screen& s) override;

private:
    void line(int y, const char* utf8, bool selected, int x);

    Adafruit_SSD1306 oled_;
    uint8_t sda_, scl_, address_;
};

}  // namespace mplc

#endif
