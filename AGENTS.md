# AGENTS.md

MiniAutomation is a PLC library for the ESP32: control units with typed entities, run in
scan cycles, with MQTT, Home Assistant discovery, storage, a display menu and OTA derived
from the same entity tree. Read this before writing code here.

## Layout

| Folder | Content | May include |
|---|---|---|
| `lib/plc/core/` | Portable C++17: entities, runtime, binding, MQTT bridge, persistence, console | Standard library only |
| `lib/plc/ui/` | Portable menu model, button decoding | `core/` |
| `lib/plc/esp32/` | FreeRTOS port, WiFi and MQTT client, NVS, OTA | Arduino, ESP-IDF |
| `lib/plc/drivers/` | DS18B20, 74HC595, GPIO, SSD1306 | Arduino, chip libraries |
| `boards/miniautomation_v1/` | Pins, default bindings, `main.cpp` | Library, examples |
| `examples/` | Control units, one feature each, and `app_template/` | `plc_core.h` only (template: `plc.h`) |
| `test/native/`, `test/device/` | Host tests; on-target tests | |

The library never includes anything from `boards/` or `examples/`.
Design background: `docs/plan/refactor-plan.md`.

## Commands

`pio` may not be on PATH; use `~/.platformio/penv/bin/pio`.

```bash
cp config/myConfig.h.template config/myConfig.h      # once; then fill in the credentials
pio test -e native                                   # host tests, no hardware
pio test -e native -f native/test_heating            # one suite
pio run                                              # firmware
pio run -t upload && pio device monitor              # flash over USB, serial at 115200
pio test -e esp32doit-devkit-v1 --without-uploading --without-testing   # compile device tests
```

Run the host tests, the firmware build and the device-test compile before committing; CI
runs the same three. `config/myConfig.h` holds credentials: it is gitignored, never commit
or print it.

## Add a control unit

1. Create `examples/<name>/<name>.h`. Include only `<plc_core.h>`.

```cpp
#pragma once
#include <plc_core.h>

class Fan : public mplc::ControlUnit {
public:
    using ControlUnit::ControlUnit;

    mplc::Sensor<float> humidity{this, "humidity", mplc::Options{.unit = "%", .ha = true}};
    mplc::Setpoint<float> limit{this, "limit", 65, mplc::Options{.unit = "%", .min = 40, .max = 90, .ha = true}};
    mplc::Output<bool> fan{this, "fan", /*safeValue*/ false, mplc::Options{.ha = true}};

    void execute() override {
        if (humidity.quality() != mplc::Quality::Good) fan = false;
        else if (humidity > limit + 3) fan = true;
        else if (humidity < limit - 3) fan = false;
    }
};
```

2. Test it on the PC in `test/native/test_<name>/test_main.cpp`. Copy
   `test/native/test_heating`: a fake clock, `DriverAccess::write(unit.humidity, 80.0f)` in
   place of the sensor, then `runCycle()`.
3. Use it in a board's `main.cpp`:

```cpp
Fan fan{plc, "bath_fan"};                             // global; topics plc/bath_fan/...
io.addDefault(fan.humidity, "<driver>", <address>);   // in setup(), before plc.start()
io.addDefault(fan.fan, "hc595", 3);
fan.expose(mplc::Exposure{.ui = true});               // show in the display menu
plc.every(fan, 500ms);
```

For a new device start from `examples/app_template/main.cpp`.

## Entities

A class stands for who writes the value. Everything else is an option, never a new class.

| Class | Written by | Notes |
|---|---|---|
| `Variable<T>` | any unit | internal unless its own options expose it |
| `Sensor<T>` | its driver | starts `Unconfigured`; check `quality()` |
| `Setpoint<T>` | MQTT, menu, logic | stored by default; remote values outside min/max are rejected |
| `Output<T>` | its own unit | needs a safe value: used at boot, on a fault and before a restart |
| `Status<E>` | its own unit | enum with `PLC_ENUM_NAMES(E, "a", "b")` at global scope |

`T`: `bool`, integers, `float`, enums with names, `Text<N>`.

Options, in this order: `label, unit, min, max, step, deadband, mqtt, ha, persist, ui,
secret, key, minIntervalMs, heartbeatMs, retain, qos`. `ha` implies `mqtt`.
`unit.expose(Exposure{...})` sets defaults for everything below a node except Variables.

Every `Sensor` and `Output` is also a hardware channel. Which pin, relay or 1-Wire sensor
backs it is a binding, not code: a default in `main.cpp`, changeable on the device.

## Runtime rules

- `plc.every(unit, period)`: below 100 ms runs in the Fast task, below 1 s Normal, else Slow.
  `plc.onEvents(unit)`: runs only on `watch(entity)` changes, `trigger()` or `startTimer(ms)`.
- One cycle: take over new inputs and remote writes, run the units, publish all results at once.
  Inside `execute()` a unit sees its own writes at once, others see them after the cycle.
- A unit that exceeds `setMaxExecTime()`, or a task that stops, is disabled and its outputs
  go to their safe values until the next restart.
- Losing WiFi or MQTT never affects control.
- Erasing flash stops both cores for up to about 30 ms. Seen once after each OTA update, when
  the new image is confirmed; usual jitter is 1 ms. Do not build anything on Fast-task timing
  that cannot take this.
- Anything that may block (bus, network, flash) is a `Service` or a `Driver`, not a unit.

## Common mistakes

- **Blocking in `execute()`**: no `delay()`, no I/O, no `Serial`, no locks, no `new`. Keep a
  timestamp and compare: `mplc::now() - since_ >= 5000`, which also survives the clock wrap.
- **Bare option lists**: write `mplc::Options{.ha = true}`, not `{.ha = true}`. GCC 8 rejects
  or misreads the short form. Keep the order listed above.
- **Using a sensor value without checking its quality**: a broken sensor keeps its last value.
- **Writing another unit's `Output`**: refused and counted. Share a `Variable` instead, as
  `examples/pump` does.
- **Creating entities or units after `plc.start()`**: the tree is fixed from then on.
- **Renaming a stored Setpoint**: its value is found by path, so it falls back to the
  default. Set `.key = "..."` (15 characters) to keep it.
- **`auto x = unit.target;`**: entities cannot be copied. Use `float x = unit.target;` or `.get()`.
- **Adding `Persistence` after other services**: it must be the first `addService()`.
- **Namespace**: the library is `mplc`, because a global named `plc` is the usual root.

## MQTT

```
plc/<unit>/<entity>            state, retained
plc/<unit>/<entity>/set        command, Setpoints only; retained commands are ignored
plc/<unit>/<sensor>/quality    good | stale | invalid | unconfigured
plc/status                     online | offline (last will)
plc/sys/...                    uptime, heap, RSSI, reset reason, overruns, jitter, faults
plc/sys/commission/<cmd>/set   list, scan, bind, unbind; answer in plc/sys/commission/result
```

Payloads are plain text: `21.5`, `ON`/`OFF`, enum names. At most one message per entity and
second (`minIntervalMs`); the latest value wins.

### Home Assistant

`.ha = true` is all that is needed: the entity appears under one device through MQTT
discovery. Type, unit, limits and choices come from the options. A `Sensor` becomes
unavailable when its quality is not good. To show a unit as a thermostat, add an `mplc::HaClimate` member
over its mode, target and measured temperature (`examples/mixing_heating`). Moving from the old firmware:
`docs/home-assistant-migration.md`.

## On the device

Serial console (local, therefore trusted):

```
get plc/heating_circuit/target
set plc/net/wifi_password my secret      # net/* takes effect after a restart
commission on | scan ds18b20 | list | bind plc/heating_circuit/flow ds18b20 28ff... Flow
restart
factory-reset
```

Each `commission` word is its own line, e.g. `commission scan ds18b20`. Over MQTT these
commands work only for 10 minutes after enabling them locally.

BOOT button: short = next, long (0.6 s) = select, 3 s = allow MQTT commissioning,
10 s = factory reset (settings, stored credentials and bindings; `myConfig.h` applies again).

### OTA

Off until an OTA password is set: `OTA_PASSWORD` in `config/myConfig.h`, or
`set plc/net/ota_password ...` and `restart`.

```bash
PLATFORMIO_UPLOAD_FLAGS="--auth=<password>" pio run -t upload --upload-port <ip>
```

Control stops and outputs go safe during the transfer (about 30 s). The new image must reach
the MQTT broker within 5 minutes; otherwise, or if it crashes first, the old one returns.
The first change to this partition layout has to be flashed over USB.

## Add a driver

Implement `mplc::Driver` (`lib/plc/core/driver.h`); `lib/plc/drivers/hc595.*` is the shortest
example. All calls come from one task, so no locks are needed. `poll()` must not block:
start a conversion, return, fetch the result later. Claim pins through `PinGuard`. Register it
with `io.addDriver()`.

## Code style

C++17, no exceptions, no RTTI. Allocate only before `plc.start()`. Comments explain why, in
short sentences. New behaviour in `core/` or `ui/` comes with a host test.
