# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

MiniAutomation is an MQTT-based PLC software for ESP32 microcontrollers designed for IoT control systems (initially targeting home automation). It features dual-core task scheduling, hierarchical MQTT routing, and a flexible entity-based architecture.

## Build & Development Commands

### PlatformIO Commands

```bash
# Build the project
pio run

# Upload to ESP32
pio run --target upload

# Monitor serial output (115200 baud)
pio run --target monitor

# Build, upload, and monitor
pio run --target upload --target monitor

# Clean build
pio run --target clean
```

### Initial Setup

Before first build, copy the configuration template:
```bash
cp config/myConfig.h.template config/myConfig.h
# Edit config/myConfig.h with WiFi/MQTT credentials
```

## Architecture Overview

### Dual-Core Task Distribution

**Core 0 (Arduino loop):**
- MQTT client message processing (`loop()`)
- WiFi/network connection management

**Core 1 (FreeRTOS tasks):**
- `controlTasksLoop`: Executes all control tasks via Scheduler
- `miniGuiLoop`: Updates OLED display at 10Hz

### Hierarchical MQTT Routing

The system uses a **Composite pattern** for MQTT topic routing. Each `MqttInterface` component represents a topic segment and can contain child interfaces:

**Topic Structure Example:**
```
MqttClient (root: "esp32")
├── HeatingController (topic: "heat_test")
│   ├── FixedStateEntity (topic: "mode")      → esp32/heat_test/mode/set
│   ├── GenericEntity (topic: "temp")         → esp32/heat_test/temp/set
│   └── GenericEntity (topic: "current_temp") → esp32/heat_test/current_temp
└── OutEntity (topic: "1")                     → esp32/1/set
```

**Routing Mechanism:**
- **Incoming messages**: Topic tokens are matched and popped at each hierarchy level. MqttClient routes to child interfaces, which route to their children recursively.
- **Outgoing messages**: Each interface prepends its topic segment via `addTopicToken()` as messages bubble up to MqttClient for publishing.

This allows nested device hierarchies where complex controllers (like HeatingController) are themselves MQTT interfaces containing multiple entities.

### Control Task Scheduler

The `Scheduler` uses **HCF (Highest Common Factor) optimization**:

1. Calculates HCF of all task execution intervals
2. Each loop: checks if `cycleTime % taskInterval == 0`, executes matching tasks
3. Delays by HCF interval only (not 1ms)

**Example**: Tasks at 1000ms, 2000ms, 5000ms → HCF=1000ms, scheduler loops every 1s.

**Task Types:**
- `ControlTaskBase`: Abstract base with `execute()` method and interval
- `SimpleTask`: Wraps lambdas for quick task creation
- Custom classes (e.g., `HeatingController`) inherit from both `ControlTaskBase` and `MqttInterface`

### Entity System

**Core Abstractions:**
- `EntityBase`: State management with callbacks and value change tracking
- `MqttEntity`: Combines `EntityBase` + `MqttInterface` for MQTT-enabled entities
- `GenericEntity<T>`: Template-based typed entities (int, float, string, etc.)
- `FixedStateEntity`: Predefined state machines (e.g., "off", "auto", "manual")

**Handlers:**
Singleton handlers manage hardware-backed entity collections:
- `BinaryOutputHandler::inst()`: Manages shift register outputs (74HC595)
- `TemperatureSensorHandler::inst()`: Manages OneWire temperature sensors (DS18B20)

Factory pattern: `handler.CreateEntity(name, pin)` creates hardware-backed entities.

### Application Singleton

`Application::inst()` provides access to all subsystems:
- `getMqttClient()`: Root MQTT interface
- `getControlSystem()`: Task scheduler
- `getGui()`: Display message queue
- `getTemperatureSensorHandler()`: Temperature sensor management
- `getPreferences()`: ESP32 NVS storage

## Common Patterns

### Creating Custom Control Tasks

Inherit from both `ControlTaskBase` (for scheduling) and `MqttInterface` (for MQTT hierarchy):

```cpp
class MyController : public ControlTaskBase, public MqttInterface {
private:
    GenericEntity<float> myValue;

public:
    MyController(const string& topic, MqttInterface& parent)
        : ControlTaskBase(5000),  // Execute every 5 seconds
          MqttInterface(topic, parent),
          myValue("value", 0.0f, *this) {
        // myValue creates topic: parent/topic/value/set
    }

    void execute() override {
        // Control logic runs every 5 seconds
        myValue = *myValue + 1.0f;
        publishState();  // Publishes all child entities
    }
};
```

Add to scheduler in `main.cpp`:
```cpp
auto controller = new MyController("my_device", app.getMqttClient());
app.getControlSystem().addTask(controller);
```

### Simple Lambda-Based Tasks

For straightforward periodic tasks:

```cpp
app.getControlSystem().addTask(
    new SimpleTask(
        []() {
            // Periodic code here
            for (auto sensor : TemperatureSensorHandler::inst().getSensorsEntities()) {
                sensor->publishState();
            }
        },
        2000  // Interval in ms
    )
);
```

### Nested MQTT Interfaces

Create composite devices with multiple sub-entities:

```cpp
class MyDevice : public MqttInterface {
    FixedStateEntity mode;
    GenericEntity<float> setpoint;

public:
    MyDevice(const string& topic, MqttInterface& parent)
        : MqttInterface(topic, parent),
          mode("mode", *this, {"off", "on", "auto"}),
          setpoint("setpoint", 20.0f, *this) {}
};
```

Topics created: `esp32/my_device/mode/set`, `esp32/my_device/setpoint/set`

### Entity Callbacks

Register callbacks for value changes:

```cpp
entity->addCallback([](const EntityBase& ent) {
    Serial.printf("Changed: %s\n", ent.getName().c_str());
});
```

### Thread-Safe GUI Messages

From any task/core:

```cpp
Application::inst().getGui().addMessage({
    "MessageID",          // Unique key (deduplicates by title)
    MessageType::INFO,    // INFO, WARNING, ERROR
    "Display text",
    2000                  // Duration in ms
});
```

## Key Implementation Details

### Memory Management

Tasks and entities are allocated with `new` in `setup()` and live for the application lifetime. No cleanup needed (ESP32 runs indefinitely).

### Thread Safety

Two FreeRTOS queues enable cross-core communication:
- **MQTT Send Queue**: Outgoing messages from any task
- **GUI Message Queue**: Display updates from any task

Both use non-blocking operations (`timeout=0`).

### Preferences (NVS) Storage

ESP32 Non-Volatile Storage for persistent config:
- Namespace `"mplc"`: WiFi/MQTT credentials
- Namespace `"tempSensors"`: Sensor configuration
- Falls back to compile-time defaults from `config/config.h`

### MQTT Message Format

Entities expect simple string payloads:
- Numbers: `"123"`, `"45.6"`
- States: `"on"`, `"off"`, `"auto"`

Serialization/deserialization is automatic via templates.

### Scheduler Efficiency

Choose task intervals with common factors:
- Efficient: 1000ms, 2000ms, 5000ms (HCF=1000ms)
- Less efficient: 1000ms, 1500ms, 3000ms (HCF=500ms)

The scheduler works with any intervals but aligned factors reduce loop frequency.

## Key File Locations

**Core:**
- `src/core/application.{h,cpp}`: Central singleton
- `src/core/scheduler.{h,cpp}`: Task scheduler
- `src/main.cpp`: Entry point with usage examples

**MQTT:**
- `src/communication/mqtt/mqtt_client.{h,cpp}`: Root MQTT handler
- `src/communication/mqtt/mqtt_interface.{h,cpp}`: Hierarchical routing base
- `src/communication/mqtt/mqtt_entity.{h,cpp}`: MQTT-enabled entity base

**Entities:**
- `src/entities/entity_base.{h,cpp}`: Core entity abstraction
- `src/entities/types/generic_entity.h`: Template typed entities
- `src/entities/types/fixed_state_entity.{h,cpp}`: State machines
- `src/entities/types/out_entity.{h,cpp}`: Binary outputs
- `src/entities/types/temperature_entity.{h,cpp}`: Temperature sensors

**Hardware:**
- `src/hardware/outputs/binary/binary_output.{h,cpp}`: Shift register (74HC595) handler
- `src/hardware/sensors/temperature/temperature_sensor.{h,cpp}`: OneWire DS18B20 handler

**Control:**
- `src/control/control_task_base.{h,cpp}`: Task base class
- `src/control/simple_task.h`: Lambda wrapper

**Examples:**
- `examples/advanced/heating_controller.h`: Complex composite MQTT interface example

**Config:**
- `config/myConfig.h`: WiFi/MQTT credentials (gitignored)
- `config/config.h`: Hardware pin definitions
