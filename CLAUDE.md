# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

MiniAutomation is an MQTT-based PLC software for ESP32 microcontrollers designed for IoT control systems (initially targeting home automation). It features dual-core task scheduling, hierarchical MQTT routing, and a flexible entity-based architecture.

## Refactor in progress

The code is being refactored into a reusable PLC library following `docs/plan/` (status
checkboxes in `docs/plan/README.md`). Control logic now runs on the new runtime in
`lib/plc` (C++ namespace `mplc`); MQTT, the display and the hardware handlers are still the
old classes in `src/`, bridged by `src/legacy/`. Sections below that describe the old MQTT
entities, handlers and Application are still accurate for `src/`; they go away in Phase 3-6.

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

# Host tests of the portable core (lib/plc/core) and examples
pio test -e native

# Compile the on-target tests in test/device (no board needed)
pio test -e esp32doit-devkit-v1 --without-uploading --without-testing
```

`pio` may not be on PATH; use `~/.platformio/penv/bin/pio`.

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
- `plc_fast` / `plc_normal` / `plc_slow`: one runtime control task per task class in use
- `legacy_io`: DS18B20 conversions and shift-register outputs (temporary, Phase 2)
- `miniGuiLoop`: Updates OLED display at 10Hz

**Core 0:** `plc_house` runtime housekeeping (watchdog supervision, pending writes).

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

### Runtime (lib/plc)

`mplc::PLC plc{"plc"}` is the root of the entity tree and the scheduler. `ControlUnit`s
are scheduled with `plc.every(unit, 500ms)` (class Fast < 100 ms <= Normal < 1000 ms <= Slow)
or `plc.onEvents(unit)`. Each class runs one FreeRTOS task with scan cycles: copy-in of
pending writes, coalesced change events, units in priority order, commit. An entity below a
unit belongs to that unit's task: the unit reads/writes a working copy, everyone else sees
the committed copy after the cycle. Entity roles: `Variable`, `Sensor` (written only via
`DriverAccess`), `Setpoint`, `Output` (safe value, owner-only writes), `Status`. Options
must name the type: `mplc::Options{.unit = "°C", .ha = true}` (GCC 8 limitation).
See `examples/heating/heating_controller.h` and its host test `test/native/test_heating`.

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
- `getGui()`: Display message queue
- `getTemperatureSensorHandler()`: Temperature sensor management
- `getPreferences()`: ESP32 NVS storage

## Common Patterns

### Creating Control Units

```cpp
#include <plc.h>
using namespace std::chrono_literals;

class MyController : public mplc::ControlUnit {
public:
    using ControlUnit::ControlUnit;
    mplc::Setpoint<float> target{this, "target", 20.0f, mplc::Options{.min = 5, .max = 30, .mqtt = true}};
    mplc::Output<bool> relay{this, "relay", /*safeValue*/ false, mplc::Options{.mqtt = true}};
    void execute() override { relay = target > 25.0f; }
};

MyController ctrl{plc, "my_device"};          // topics: esp32/plc/my_device/target(/set)
// in setup(), before plc.start():
plc.every(ctrl, 500ms);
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

## Key File Locations

**Core:**
- `src/core/application.{h,cpp}`: Central singleton
- `src/main.cpp`: Entry point, board wiring and temporary hardware bindings
- `lib/plc/core/`: portable core (entities, Node, Registry, Runtime); `lib/plc/esp32/`: FreeRTOS port
- `src/legacy/`: Phase 2 bridges (old MQTT client adapter, I/O task)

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

**Examples:**
- `examples/heating/heating_controller.h`: Hysteresis thermostat on the new runtime (demonstrator)

**Config:**
- `config/myConfig.h`: WiFi/MQTT credentials (gitignored)
- `config/config.h`: Hardware pin definitions
