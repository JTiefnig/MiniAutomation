# Implementation plan

This folder holds the plan for turning MiniAutomation into a reusable ESP32 PLC library.

- [refactor-plan.md](refactor-plan.md): the full spec review, class layout and phased refactor plan
  (snapshot of the "MiniAutomation: spec review and refactor plan" doc, 2026-12-15).

## Strategy in one page: three separated parts

The codebase is split into three parts with a one-way dependency. Examples and the board
layer use the library; the library never includes anything from either.

| Part | Folder | What it is | Depends on |
|---|---|---|---|
| 1. PLC library | `lib/plc/` | Entities, Node/Component, ControlUnit, runtime and scheduler, hardware binding, MQTT bridge, Home Assistant discovery, persistence, UI model, OTA. Portable core plus an ESP32 port and generic chip drivers. | Nothing project-specific |
| 2. Board / demo layer | `boards/miniautomation_v1/` | Pin map, which drivers sit on which bus, `main.cpp` that creates the `PLC`, instantiates example units and calls `start()`. | Library |
| 3. Example control units | `examples/` | Small, board-independent units using only the core API, each with host tests. | Core API only |

```
lib/plc/
  core/        portable C++17: entity, node, runtime, binding, codec, osal interfaces
  esp32/       ESP32 port: FreeRTOS osal, NVS store, esp-mqtt bridge, HA discovery, OTA, WiFi
  drivers/     generic chip drivers: ds18b20, hc595, gpio, ssd1306, encoder
  ui/          menu model from metadata (portable)
boards/miniautomation_v1/   pins.h, main.cpp, platformio env
examples/                   heating, valve_timer, staircase_light, pump, pid, frost_guard
test/native/                host tests for core, ui and all examples
test/device/                on-target smoke tests via the board layer
```

## Decisions already taken

- Device framework: Arduino-ESP32 (ESP-IDF underneath), host-testable core, `esp-mqtt`.
- No backward compatibility for MQTT topics; Home Assistant is reconfigured via discovery.
- Home Assistant discovery and OTA are in scope (Phase 3).
- Entity model: role classes `Sensor`, `Setpoint`, `Output`, `Status` on a `Variable<T>` base;
  MQTT, HA, NVS and UI are opt-in flags, never extra classes.

## Phases and status

Each phase ends with a flashable device that still heats.

- [x] Phase 0: Baseline. Commit the working tree, fix cheap and dangerous defects, add a native env and CI.
- [x] Phase 1: Core model (`lib/plc/core`: Node, entities, registry, codec, host tests).
  Options are passed as `Options{.unit = "°C", .ha = true}` (type named): GCC 8.4 in
  Arduino-ESP32 2.x rejects a bare `{.ha = true}` argument that skips members.
- [ ] Phase 2: Runtime (ControlUnit, rewritten scheduler, scan cycle, watchdog, port HeatingController).
  Implemented and host-tested; firmware runs the heating demonstrator on it (relay 8, first
  DS18B20) with the old MQTT client through `src/legacy`. Open: on-device check of the exit
  criterion (500 ms with measured jitter, printed every 10 s on serial) and the 24 h soak.
  Scan cycle uses two copies per entity (working for the owning task, committed for everyone
  else). C++ namespace is `mplc`, so `mplc::PLC plc{"plc"}` can be a global.
- [ ] Phase 3: Drivers, hardware binding, esp-mqtt bridge, HA discovery, OTA.
- [ ] Phase 4: Persistence and secrets.
- [ ] Phase 5: UI (menu model, SSD1306 adapter, commissioning screen).
- [ ] Phase 6: Developer experience (AGENTS.md, further examples, HA migration guide).

Details, exit criteria and the current-to-target file mapping are in [refactor-plan.md](refactor-plan.md).
