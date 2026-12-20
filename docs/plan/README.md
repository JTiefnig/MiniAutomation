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
- [ ] Phase 2: Runtime. Done and measured on the board (500 ms, jitter at most 1 ms, no overruns;
  the 50 ms task is delayed once by up to 29 ms when an OTA image is confirmed).
  Open: the 24 h soak. Scan cycle uses two copies per entity (working for the owning task,
  committed for everyone else). C++ namespace is `mplc`, so `mplc::PLC plc{"plc"}` can be a global.
- [ ] Phase 3: Drivers, hardware binding, esp-mqtt bridge, HA discovery, OTA. Done; checked on
  the board: 15 s broker outage, OTA update, refused login, rollback after a crash and after no
  MQTT. Open: the long broker outage, a look at the device in Home Assistant, unplugging the
  sensor, switching a relay. Every `Sensor` and `Output` is a channel, so the separate
  `TempInput`/`RelayOutput` classes of the plan are not needed.
- [x] Phase 4: Persistence and secrets. Credentials live under `plc/net`, not in a `System` node.
- [ ] Phase 5: UI. Done with one button (BOOT) instead of an encoder, which the board does not
  have; text cannot be entered on the device. Open: a look at the real display and one
  assignment with the button.
- [ ] Phase 6: Developer experience. Done. Open: an agent builds an example from the docs alone.

- [ ] Phase 7: UI updates. Planned for 2026-12-21, see below.

Details, exit criteria and the current-to-target file mapping are in [refactor-plan.md](refactor-plan.md).

## Phase 7 (planned): assigning temperature sensors

Several DS18B20 share one wire, and the mixing circuit needs at least two of them (flow,
return). Which physical sensor is which must be decided once, by the user, and then never
depend on search order or wiring.

The process:

1. **Scan** the bus and list every sensor: ROM address and current reading.
2. **Identify** a sensor by warming it in the hand and watching which reading rises; give it a
   friendly name ("Flow", "Return", "Boiler room").
3. **Store** a table on the device that maps address to role. A role is either a slot of a
   unit (`heating_circuit/flow`, `heating_circuit/return`) or a plain measurement shown in
   Home Assistant without any logic.
4. **Bind by address** only. Search order is never used once a table exists.
5. **New sensors** that are on the bus but in no table are shown as "new" (menu, MQTT,
   a display notice) until they are assigned or ignored.
6. **Missing sensors**: an assigned address that no longer answers is a fault. Its channel
   reports `invalid`, units go to their safe behaviour (MixingHeating: pump on, valve closed),
   and the fault is visible in the menu, MQTT and Home Assistant.

Assignment works from the device menu (BOOT button) and over MQTT/serial commissioning.

What exists today (Phase 3 and 5):

| Step | Covered by | Gap |
|---|---|---|
| 1 Scan | `commission scan ds18b20` (JSON with address and reading); menu Hardware page with live readings | none |
| 2 Identify, name | readings in scan and menu; `bind ... <label>` stores a label | label is not shown in Home Assistant; no "watch this one rise" hint |
| 3 Store table | `BindingManager` table in NVS; `bind`/`unbind` over serial, MQTT, menu | only unit slots: free-standing sensors need entities, and the tree is fixed at start. Option: a pool of N spare `Sensor<float>` entities (`plc/sensors/1..N`) that take name and HA visibility from the assignment |
| 4 Bind by address | stored bindings are by address | on a fresh device `addDefault(..., kFirstFound)` uses search order; drop it in favour of "unassigned until chosen" for boards with more than one sensor |
| 5 New sensors | none | periodic scan in `BindingManager`, list of unbound addresses, notice in the menu, `plc/sys/commission/new` topic |
| 6 Missing sensors | DS18B20 driver reports `Invalid` after a few failed reads, also at boot; units check `quality()` | no summary: a `plc/sys` count of missing sensors or a Home Assistant problem sensor |

Exit: on the board, two sensors are assigned to flow and return from the menu alone, survive
a restart and a swapped plug position, a third sensor shows up as new, and unplugging the flow
sensor puts the circuit into "sensor fault".
