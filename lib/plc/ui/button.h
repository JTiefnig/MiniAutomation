// Decodes one push button. Feed the raw level regularly (about every 20 ms).
#pragma once

#include "../core/osal.h"

namespace mplc {

class Button {
public:
    enum class Event : uint8_t {
        None,
        Short,     ///< released within 0.6 s
        Long,      ///< released after 0.6 to 3 s
        Hold3s,    ///< still held after 3 s
        Hold10s,   ///< still held after 10 s
    };

    Event update(bool pressed) {
        const Millis t = now();
        if (pressed) {
            if (!down_) {
                down_ = true;
                holds_ = 0;
                since_ = t;
            }
            const Millis held = t - since_;
            if (holds_ == 0 && held >= 3000) return ++holds_, Event::Hold3s;
            if (holds_ == 1 && held >= 10000) return ++holds_, Event::Hold10s;
            return Event::None;
        }
        if (!down_) return Event::None;
        down_ = false;
        const Millis held = t - since_;
        if (holds_ > 0 || held < 20) return Event::None;  // already handled, or contact bounce
        return held < 600 ? Event::Short : Event::Long;
    }

private:
    bool down_ = false;
    uint8_t holds_ = 0;
    Millis since_ = 0;
};

}  // namespace mplc
