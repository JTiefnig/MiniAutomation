// Temporary I/O task binding the old hardware handlers to the new entities (Phase 2
// only; Phase 3 replaces it with drivers and the runtime binding table).
//
// - Outputs: applies each bound Output<bool>'s committed value to the 74HC595 when it
//   changes (every 100 ms). Call applyOutputs() once before start for the boot state.
// - Sensors: starts a DS18B20 conversion every 2 s without blocking and reads the result
//   750 ms later; -127 °C (disconnected) becomes quality Invalid.
#pragma once

#include <plc.h>

#include <vector>

#include "../hardware/sensors/temperature/temperature_handler.h"

class LegacyIo {
public:
    explicit LegacyIo(TemperatureSensorHandler& temps) : temps_(temps) {}

    void bindOutput(mplc::Output<bool>& output, uint8_t shiftRegisterPin);
    void bindSensor(mplc::Sensor<float>& sensor, uint8_t busIndex);

    /// Writes changed outputs to the shift register.
    void applyOutputs();

    /// Starts the I/O task (priority 2, core 1).
    bool start();

private:
    static void taskMain(void* arg);
    void readSensors();

    struct OutputBinding {
        mplc::Output<bool>* output;
        uint8_t pin;
        int8_t applied;  // -1 = never written
    };
    struct SensorBinding {
        mplc::Sensor<float>* sensor;
        uint8_t index;
    };

    TemperatureSensorHandler& temps_;
    std::vector<OutputBinding> outputs_;
    std::vector<SensorBinding> sensors_;
};
