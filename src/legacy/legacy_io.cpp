#include "legacy_io.h"

#include <Arduino.h>
#include <DallasTemperature.h>

#include "../hardware/outputs/binary/binary_handler.h"

namespace {
constexpr mplc::Millis kOutputPeriod = 100;
constexpr mplc::Millis kSensorPeriod = 2000;
constexpr mplc::Millis kConversionTime = 750;  // DS18B20 at 12 bit
}  // namespace

void LegacyIo::bindOutput(mplc::Output<bool>& output, uint8_t pin) { outputs_.push_back({&output, pin, -1}); }

void LegacyIo::bindSensor(mplc::Sensor<float>& sensor, uint8_t index) { sensors_.push_back({&sensor, index}); }

void LegacyIo::applyOutputs() {
    for (OutputBinding& b : outputs_) {
        const int8_t v = b.output->get() ? 1 : 0;  // committed value: this is not a control task
        if (v == b.applied) continue;
        BinaryOutputHandler::inst().set(b.pin, v ? HIGH : LOW);
        b.applied = v;
    }
}

void LegacyIo::readSensors() {
    for (const SensorBinding& b : sensors_) {
        const float c = temps_.readC(b.index);
        const bool valid = c != DEVICE_DISCONNECTED_C;
        mplc::DriverAccess::write(*b.sensor, valid ? c : 0.0f, valid ? mplc::Quality::Good : mplc::Quality::Invalid);
    }
}

bool LegacyIo::start() { return xTaskCreatePinnedToCore(taskMain, "legacy_io", 4096, this, 2, nullptr, 1) == pdPASS; }

void LegacyIo::taskMain(void* arg) {
    LegacyIo& io = *static_cast<LegacyIo*>(arg);
    mplc::Millis nextRequest = mplc::now();
    mplc::Millis requestedAt = 0;
    bool converting = false;
    for (;;) {
        io.applyOutputs();

        const mplc::Millis t = mplc::now();
        if (!io.sensors_.empty()) {
            if (!converting && static_cast<int32_t>(t - nextRequest) >= 0) {
                io.temps_.requestAll();
                requestedAt = t;
                converting = true;
                nextRequest += kSensorPeriod;
            } else if (converting && t - requestedAt >= kConversionTime) {
                io.readSensors();
                converting = false;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(kOutputPeriod));
    }
}
