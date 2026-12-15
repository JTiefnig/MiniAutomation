#ifndef STARTUP_HANDLER_H
#define STARTUP_HANDLER_H
#include <Arduino.h>
#include "../../config/config.h"
#include "scheduler.h"
#include "../ui/display/mini_gui.h"
#include "../communication/mqtt/mqtt_client.h"
#include "../hardware/sensors/temperature/temperature_handler.h"
#include "../hardware/outputs/binary/binary_handler.h"
#include "../entities/base/entity_handler.h"
#include <Preferences.h>

class Application
{
private:
    MiniGUI gui;
    Scheduler contorlSystem;
    MqttClient mqttClient;

    TemperatureSensorHandler temperatureSensorHandler;

    EntityHandler entityHander;
    Application();
    ~Application();

    // Delete copy and move constructors/operators for singleton
    Application(const Application&) = delete;
    Application& operator=(const Application&) = delete;
    Application(Application&&) = delete;
    Application& operator=(Application&&) = delete;

public:
    static Application &inst();

    // get mqtt client
    MqttClient &getMqttClient();
    // get control system
    Scheduler &getControlSystem();
    // get gui
    MiniGUI &getGui();

    TemperatureSensorHandler &getTemperatureSensorHandler()
    {
        return this->temperatureSensorHandler;
    }

    void init();

private:
    static void controlTasksLoop(void *parameters);

    static void miniGuiLoop(void *parameters);
};

#endif
