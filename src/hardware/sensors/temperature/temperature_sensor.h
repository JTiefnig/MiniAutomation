#ifndef TEMPERATURE_SENSOR_H
#define TEMPERATURE_SENSOR_H

#include <OneWire.h>
#include <DallasTemperature.h>
#include <string>
#include <sstream>
#include "../../../entities/mqtt/mqtt_entity.h"
#include "temperature_handler.h"
#include "../../../communication/mqtt/mqtt_message.h"

class TemperatureSensorHandler;

class TemperatureEntity : public MqttEntity
{
private:
    uint8_t id;
    TemperatureSensorHandler *sensors;

public:
    TemperatureEntity(std::string name, uint8_t id, TemperatureSensorHandler *sensors, MqttInterface &client);
    virtual ~TemperatureEntity();

    virtual bool processMessage(MqttMsg &msg);

    float get() const;

    virtual MqttMsg toMessage() const;
};

#endif