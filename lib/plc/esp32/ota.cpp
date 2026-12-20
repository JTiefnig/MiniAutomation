#if defined(ESP_PLATFORM)

#include "ota.h"

#include <Arduino.h>
#include <ArduinoOTA.h>
#include <esp_ota_ops.h>

// Arduino would otherwise confirm every new image at boot, before it proved anything.
extern "C" bool verifyRollbackLater() { return true; }

namespace mplc {

void OtaUpdater::begin() {
    bootedAt_ = now();
    esp_ota_img_states_t state;
    pending_ = esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
               state == ESP_OTA_IMG_PENDING_VERIFY;
    if (pending_) Serial.println("[ota] new image, waiting for MQTT to confirm it");
}

void OtaUpdater::poll(bool wifiConnected, bool mqttConnected) {
    if (pending_) {
        if (mqttConnected) {
            esp_ota_mark_app_valid_cancel_rollback();
            pending_ = false;
            Serial.println("[ota] image confirmed");
        } else if (now() - bootedAt_ > kConfirmTimeout) {
            Serial.println("[ota] no MQTT connection, rolling back");
            runtime_.stop();
            io_.applyOutputs();
            esp_ota_mark_app_invalid_rollback_and_reboot();
        }
    }
    if (!password_ || !*password_ || !wifiConnected) return;
    if (!listening_) {
        ArduinoOTA.setHostname(hostname_);
        ArduinoOTA.setPassword(password_);
        ArduinoOTA.onStart([this] {  // runs after authentication
            Serial.println("[ota] update started: outputs safe, control stopped");
            runtime_.stop();
            io_.applyOutputs();
            delay(Runtime::kMaxSleepSlice + 100);  // control tasks wake at least this often, then exit
        });
        ArduinoOTA.onError([](ota_error_t e) {
            Serial.printf("[ota] failed (%u), restarting the current image\n", static_cast<unsigned>(e));
            // Failed logins do not stop control, so they must not restart the device either.
            if (e != OTA_AUTH_ERROR) ESP.restart();
        });
        ArduinoOTA.begin();
        listening_ = true;
    }
    ArduinoOTA.handle();
}

}  // namespace mplc

#endif
