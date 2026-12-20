// Over-the-air updates (espota protocol: `pio run -t upload --upload-port <ip>`).
//
// Before flashing, control stops and the outputs go to their safe values. A new image
// counts as good only after its first MQTT connection; if that does not happen within
// kConfirmTimeout, or the image crashes before, the bootloader returns to the old one.
// Without a password OTA stays off.
#pragma once

#if defined(ESP_PLATFORM)

#include "../core/binding.h"
#include "../core/runtime.h"

namespace mplc {

class OtaUpdater {
public:
    static constexpr Millis kConfirmTimeout = 5 * 60 * 1000;

    OtaUpdater(Runtime& runtime, BindingManager& io, const char* hostname, const char* password)
        : runtime_(runtime), io_(io), hostname_(hostname), password_(password) {}

    /// Once at boot: is this image waiting for confirmation?
    void begin();
    /// From the network task.
    void poll(bool wifiConnected, bool mqttConnected);
    bool pendingConfirmation() const { return pending_; }

private:
    Runtime& runtime_;
    BindingManager& io_;
    const char* hostname_;
    const char* password_;
    bool listening_ = false;
    bool pending_ = false;
    Millis bootedAt_ = 0;
};

}  // namespace mplc

#endif
