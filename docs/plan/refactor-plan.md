# MiniAutomation: spec review and refactor plan

2026-12-13 · Johannes Tiefnig

## Summary

The current MiniAutomation code is a usable seed, but entities, MQTT routing and hardware are fused together and nothing is thread-safe. The spec is directionally right; it needs four definitions before coding starts: the threading and callback contract, timing semantics, who may write an entity, and safe-state triggers. I propose thin role classes (`Sensor`, `Setpoint`, `Output`, `Status`) on an internal, thread-safe `Variable<T>` base, with MQTT, Home Assistant, NVS and UI as opt-in flags, and replacing `CompositeEntity` with a value-less `Node` tree that MQTT, persistence and UI all read.

### Open decisions

- **A. Device framework.** Decided: Arduino-ESP32 (ESP-IDF underneath) with a host-testable core and `esp-mqtt`; pure ESP-IDF stays possible later.
- **B. Topic compatibility.** Decided: no backward compatibility. Old topics are dropped; Home Assistant is reconfigured from scratch using discovery and the migration guide delivered in Phase 6.
- **C. Home Assistant discovery.** Decided: in scope, built in Phase 3 from entity metadata (name, unit, min/max/step, access, enum options).
- **D. OTA.** Decided: in scope, built in Phase 3 with the network task (dual OTA partitions with rollback, outputs to safe state before flashing).
- **E. Entity model.** Decided 2026-12-15: role classes `Sensor`, `Setpoint`, `Output`, `Status` on a shared `Variable<T>` base, each enforcing who may write; MQTT, NVS and Home Assistant discovery are opt-in settings. Details under Class layout.

## Current implementation

The repo (about 1,800 lines, PlatformIO, `framework = arduino`, commit `daba44a` plus uncommitted edits) already has the right ideas: typed entities, a topic hierarchy, a scheduler on its own task, and a queue between control and network. The structure does not yet separate concerns, and several defects would bite the demonstrator.

### What maps to the target spec

| Current | Role today | Target concept |
|---|---|---|
| `EntityBase`, `GenericEntity<T>`, `FixedStateEntity` | Typed value + callbacks, but inherits MQTT | `Entity<T>`, `Entity<Enum>` |
| `MqttInterface` (composite) | Topic routing tree, used by entities and controllers | `Node` / group (naming only, no MQTT) |
| `MqttEntity` | Entity + MQTT routing in one class | Removed; MQTT becomes an observer of the tree |
| `ControlTaskBase`, `SimpleTask`, `HeatingController` | Periodic tasks, controller is also an MQTT node | `ControlUnit` |
| `Scheduler` + `Application::controlTasksLoop` | One FreeRTOS task, GCD-tick loop | `Runtime` / scheduler |
| `MqttClient` | WiFi + PubSubClient + send queue | `MqttBridge` + `Network` |
| `TemperatureSensorHandler`, `BinaryOutputHandler`, `OutEntity`, `TemperatureEntity` | Hardware factories that create MQTT entities | Drivers that bind hardware to plain entities |
| `MiniGUI` | Message toast list on SSD1306 | UI adapter over entity metadata |
| `Preferences` in `Application::init` | Credentials only | `Store` (NVS) + persistent entities |
| `Application` singleton | Owns everything; hardware calls back into it | `PLC` object, no global back-references |

### Defects worth fixing regardless of the spec

1. **Scheduler never computes its tick.** `calculateHCF()` is never called, so the tick stays at 1000 ms. A 500 ms unit (the demonstrator's requirement) runs every 1000 ms or never, depending on `cycleTime`. It also uses `vTaskDelay` instead of `vTaskDelayUntil`, so execution time adds drift every cycle.
2. **No thread safety on entities.** MQTT messages are processed in Arduino `loop()` (core 1 on default Arduino builds, not core 0 as the README says) and call `set()` and user callbacks there, while control units run in `SystemLoop`. Nothing guards `value`; `std::string` and `std::vector` members can tear.
3. **Blocking sensor reads inside control logic.** `TemperatureEntity::get()` calls `requestTemperaturesByIndex`, a 750 ms blocking conversion on DS18B20, every time the value is read or published.
4. **Network blocks forever.** `MqttClient::reconnect()` loops on `while (!client.connected())` with no exit, so a broker outage stalls the loop that also receives commands.
5. **Credentials are printed to serial** (WiFi and MQTT passwords) in `reconnect()`.
6. **Send queue leaks under load.** `pushMessage` allocates with `new` and calls `xQueueSend(..., 0)`; when the 100-slot queue is full the message is never freed. Every publish is a heap allocation.
7. **`MiniGUI::loop` erases from a `std::map` while iterating it** (undefined behaviour, likely crash when a toast expires).
8. **`MqttMsg::getTopic()`** compares segments by value to detect the last one, so a topic with a repeated segment (`plc/a/x/a`) is joined wrongly.
9. **Sensor naming bug.** `TemperatureSensorHandler::init` reads key `client_id` from the `tempSensors` namespace for every sensor, so sensor names are never per-address.
10. **Outputs are not driven at boot.** `OutEntity` starts in `OFF` but never writes the shift register until the first change, so the physical relay state at boot is whatever the 74HC595 powers up with.
11. Smaller: `EntityBase` has a non-virtual destructor; `removeCallback` is declared but not defined and cannot work with `std::function`; `GenericEntity` shadows `name`; `fromPayload` accepts garbage silently; `MqttClient` passes `*this` as its own parent; `CLAUDE.md` documents APIs that do not exist (`MqttInterface(topic, parent)`, `TemperatureSensorHandler::inst()`, `getPreferences()`).
12. No tests, although Unity is in `libdeps`. The core cannot compile off-target because every header includes `Arduino.h`.

The git working tree has uncommitted changes in six files; the refactor should start from a commit of those.

## Spec review

The vision and priorities are sound. The main gaps are in semantics the spec names but does not define: what thread-safe means, when callbacks run, who wins when MQTT and logic write the same entity, and what happens to outputs on failure. Those decide the architecture, so they belong in the spec before Phase 1.

| Spec section | Issue | Proposal |
|---|---|---|
| 2 Platform | Spec says ESP-IDF; repo is Arduino and depends on Arduino libraries (DallasTemperature, Adafruit SSD1306, ShiftRegister74HC595). | Make the framework core plain C++17 with a tiny OS abstraction so it builds on host and on either framework. Decide the device framework separately (decision A). |
| 2 Platform | "Minimal dynamic allocation" is not testable. | Rule: allocation allowed only before `plc.start()`; zero heap allocation in steady state, checked by a heap-watermark test. |
| 3.1 Entities | Six entity classes multiply: a persistent sensor or a persistent status needs a new class each time. | Classes stand for roles (who may write), not features: `Variable`, `Sensor`, `Setpoint`, `Output`, `Status`. Persistence, MQTT, HA and UI are opt-in flags on any of them. See Class layout. |
| 3.1 Entities | No notion of value quality. A DS18B20 returns -127 °C on a bus error, which the heating logic would treat as "very cold". | Add `quality` (Good, Stale, Invalid) and a last-update timestamp to every entity. Logic and safe-state rules can test it. |
| 3.1 / 3.3 | No rule for who may write an entity. MQTT can currently overwrite an output that logic owns. | Per-entity `Access`: `ReadOnly` (published only), `ReadWrite` (accepts `/set`), `WriteOnly` (secrets). Logic always writes; remote writes go through validation. |
| 3.2 Hierarchy | `CompositeEntity` mixes value and container roles; today's `MqttInterface` mixes container and transport. | Separate `Node` (a named group, no value) from `Entity` (leaf). Control units are nodes. See amendments below. |
| 3.3 MQTT | Rate limiting is one bullet. A naive per-change queue floods the broker and overflows (today's 100-slot queue). | Latest-value coalescing plus per-entity throttle, deadband and heartbeat. See amendments. |
| 3.3 MQTT | "Configurable QoS" is impossible with PubSubClient (publishes QoS 0 only). | Use ESP-IDF's `esp-mqtt` client (also available inside Arduino-ESP32). It has its own task, QoS 0/1/2, LWT and reconnect. |
| 3.3 MQTT | No topic convention, no availability topic, no boot-time precedence rule. | Fix conventions: state `<root>/<path>` retained, command `<root>/<path>/set` not retained, `<root>/status` online/offline via LWT. Persisted value wins over anything received at boot. |
| 3.4 Control units | `Event` is never defined; event-driven execution has no coalescing rule. | Events are: entity changed (opt-in per unit), timer, manual trigger, system (network up/down, fault). Change events coalesce: a unit runs once per batch of changes, not once per change. |
| 3.5 Runtime | "Execution priorities" and "limited worker tasks" are both stated without saying whether priority means ordering or preemption. | One FreeRTOS task per priority class (Fast, Normal, Slow), never one per unit. Priority between classes means preemption; within a class it means execution order. Each unit belongs to one class, so it can never run concurrently with itself. |
| 3.5 Runtime | No timing semantics. | Fixed-rate periods via `vTaskDelayUntil`, defined overrun policy (skip missed runs, count overruns, never queue a backlog), per-unit execution-time stats. |
| 3.5 Runtime | No input/output layer. Hardware I/O happens inside `get()`. | Add drivers: input drivers update entities on their own schedule, output drivers apply entity values. Control logic never touches I/O and never blocks. |
| 3.6 UI | The metadata list is long for Phase 5 and "widget type" is premature. | Keep label, unit, min, max, step, editable, secret, group. Derive widget from type. |
| 4 Persistence | NVS wear and NVS key length (15 characters) are not addressed; topic paths will exceed 15. | Key is an explicit short id or a hash of the path; write is debounced (for example 5 s after the last change); record carries type tag, version and CRC; invalid record falls back to default and logs. Never persist sensor values. |
| 4 Persistence | Credentials are framework config, not application entities. | WiFi and MQTT credentials live in a `System` node with `Secret` entities: never published, never logged, masked in UI, write-only remotely (or not remote at all). |
| 7 Reliability | "Fault isolation" is not achievable in a single address space without exceptions. | Define it narrowly: a unit that overruns, faults or stops running is disabled and its outputs go to safe state. Memory corruption is out of scope. Build with `-fno-exceptions`. |
| 7 Reliability | Safe states are required but not tied to triggers. | Each output declares `safeValue`. Triggers: boot (before first scan), owning unit faulted or stale, input quality Invalid (opt-in rule), runtime shutdown. Network loss is not a trigger by default. |
| 8 Roadmap | The roadmap is greenfield; the repo already has MQTT, NVS and a display. | Refactor in place so the device works after every phase (see the plan below). |
| 9 Demonstrator | Acceptance criteria are not measurable. | Add numbers: control period 500 ms with jitter under 10 ms while MQTT reconnects; 24 h broker outage with heating still regulating; no heap growth after start over 24 h; application code under 40 lines. |
| 6 Agents | AGENTS.md vs the existing CLAUDE.md. | One `AGENTS.md` as the source; `CLAUDE.md` becomes a one-line pointer to it. Docs are checked by compiling every example in CI. |
| Missing | OTA (empty `ota_update.h`), diagnostics, time sync. | Add a `sys/` node with uptime, free heap, RSSI, reset reason, overrun counters. OTA and Home Assistant discovery are in scope (Phase 3). |

## Proposed spec amendments

These are the replacement texts I would put into the spec. Each one removes an ambiguity that would otherwise be decided accidentally in code.

### Entity tree instead of CompositeEntity

The hierarchy is a naming tree, built at construction, frozen at `plc.start()`. `Node` is a named container with no value. `Entity<T>` is always a leaf. `ControlUnit` is a `Node`, so a controller's entities are its members and get its path automatically. Children link into their parent through an intrusive list, so registration needs no heap and no `plc.add()` call per entity.

```cpp
PLC plc{"plc"};
Heating ctrl{plc, "controller1"};   // members get paths like plc/controller1/target
void setup() { plc.every(ctrl, 500ms); plc.start(); }
// The Heating class itself is shown under Class layout.
```

MQTT, persistence and UI all walk the same tree after `start()`. Incoming topics are resolved through a sorted table of `(path, Entity*)` built once at start, instead of today's recursive token popping. The C++17 designated initialisers shown above need GCC's C++20 mode or a small builder; the exact option syntax is a Phase 1 detail.

### Threading and consistency contract

1. **Scan cycle per task class (process image).** At the start of each cycle a control task copies the entities its units read into a local input image, runs its units, then commits their written outputs in one step. Within one cycle a unit sees a consistent snapshot and its writes become visible to others only at commit.
2. **No blocking in a cycle.** Copy-in and commit use short critical sections over fixed-size values; a control task never waits on MQTT, NVS, a display or a mutex held by a slower task.
3. **A unit belongs to exactly one task class** and never runs concurrently with itself. Units in the same class run sequentially in priority order.
4. **Across classes, data flows through commits.** A slow unit reading a fast unit's output sees the last committed value; there is no atomicity across classes beyond one entity (or one `Entity<Struct>`).
5. **Callbacks and events never run in the writer's context.** A write marks the entity dirty; change events are delivered at the start of the owning task's next cycle. MQTT, UI and ISRs never execute user logic.
6. **Remote writes (MQTT, UI) enter through the input image.** They are validated, placed in a per-entity pending slot, and picked up at the next copy-in, so they never change a value mid-cycle.
7. **Thread safety is not determinism.** Timing guarantees are listed separately below.

### Scheduler and timing contract

The scheduler is rewritten, not patched. It is hardware-independent: it talks to a `Clock`/`TaskPort` interface, with a FreeRTOS implementation on the device and a simulated clock on the host, so timing behaviour is unit-tested off-target.

- **One FreeRTOS task per priority class, not per unit.** Default classes: Fast (for example 10 to 50 ms), Normal (100 to 1000 ms, the demonstrator's 500 ms heating unit), Slow (1 s and above). Unused classes are not created.
- **Fixed-rate periods** via `vTaskDelayUntil`, 1 ms resolution at the default 1000 Hz tick. Each class has one base period; a unit's period is a multiple of it.
- **Cycle-time measurement.** Each cycle records execution time (last, max, average) per task and per unit, published under `sys/`.
- **Overruns are counted, not queued.** If a cycle exceeds its period, missed cycles are skipped and the overrun counter increments.
- **Per-task watchdog.** Each control task is subscribed to the ESP32 task watchdog (TWDT) and also checked by the housekeeping task against its own deadline. A task that misses its deadline N times, or a unit that exceeds its `maxExecTime`, puts that task's outputs into safe state.
- **Static setup.** Tasks, stacks, queues and entity images are created before `plc.start()`; no heap allocation after start.

### Task model

| Task | Priority | Core | Runs | Rule |
|---|---|---|---|---|
| Control Fast | Highest app priority | 1 | Fast units, I/O image copy | Never blocks |
| Control Normal | High | 1 | Normal units (heating at 500 ms) | Never blocks |
| Control Slow | Medium | 1 | Slow units, schedulers, statistics | Never blocks on network |
| Input drivers | Medium | 1 | Slow sensor I/O such as the DS18B20 750 ms conversion | Updates entities with value and quality |
| Network | Below control | 0 | Wi-Fi, `esp-mqtt` client (has its own internal task), reconnect, rate-limited publishing, inbound `/set` validation | May block; only touches entities through dirty flags and pending slots |
| UI | Low | 0 or 1 | Display refresh and buttons or encoder | Reads snapshots only; edits go through pending slots |
| Housekeeping | Lowest | 0 | Debounced NVS writes, watchdog supervision, diagnostics, factory reset | Slow and may block on flash |

UI and Housekeeping can be merged into one task when RAM is tight; neither is time-critical. The input-driver work can also run inside Housekeeping if there are few sensors.

### MQTT publish policy (rate limiting)

The bridge does not queue messages. It keeps one dirty flag per entity and serialises the current value at send time, so the latest value always wins and memory is bounded by the number of entities.

| Option | Meaning | Default |
|---|---|---|
| `minInterval` | Minimum time between publishes of this entity | 1 s |
| `deadband` | Numeric change smaller than this does not mark dirty | 0 |
| `heartbeat` | Republish unchanged value at this interval | off |
| `retain` | Retain state topic | true |
| `qos` | Publish QoS | 0 |

A global token bucket (for example 20 messages/s, burst 50) caps total output, which matters on reconnect when all retained states are republished. Inbound `/set` messages are rate-limited per entity, and invalid payloads are rejected and counted, never applied.

### Value precedence at boot

1. Code default.
2. Persisted value from NVS, if its CRC and version check out.
3. Remote writes only after `start()`; retained `/set` messages are ignored because commands are never published retained by convention.

### Persistence

- `persist = true` on an entity; only config-type entities should use it.
- Key: an explicit short `key` option, else an 8-character hash of the path (NVS limits keys to 15 characters). Renaming an entity without a fixed key loses its stored value; the docs must say so.
- Writes are debounced (default 5 s after the last change) and done by the runtime, not the writer.
- Record = type tag + schema version + value + CRC. Mismatch or failure loads the default and raises a diagnostic.
- Factory reset: one call, plus an optional boot-button hold.

### Secrets

- `Secret` entities: never published, never logged (the logger masks them), shown as `****` in UI, writable from UI; remote write only if explicitly enabled.
- Credentials come from NVS, with compile-time `myConfig.h` as first-boot fallback. Provisioning beyond that (SoftAP or BLE) is out of scope until requested.
- NVS encryption requires flash encryption; state this as optional hardening, not a default.

### Safe states

Each output entity may declare `safeValue`. The framework forces it at boot before the first scan, when the owning unit faults or misses its watchdog deadline, and at shutdown. A unit can opt in to "input Invalid means safe" per entity. Losing MQTT is not a fault: local control continues.

### Runtime hardware binding

Code declares logical I/O channels; which pin, relay or 1-Wire sensor backs each channel is decided on the device and stored in NVS. This lets several DS18B20 sensors share one pin and be assigned one at a time, and lets pump and valve outputs be wired after the firmware is written.

- **Channels in code.** An entity is bound to a typed channel, for example `TempInput flowTemp{this, "flow_temp"}` or `RelayOutput pump{this, "pump", {.safeValue = false}}`. Code never names a GPIO or ROM ID.
- **Binding table in NVS.** Each record maps channel id to driver id plus address (GPIO number, shift-register bit, or 64-bit 1-Wire ROM ID) plus a user label. It is loaded before `start()` and versioned and CRC-checked like other persistent data.
- **Drivers register with the core.** ESP32 drivers (`onewire_ds18b20`, `gpio_out`, `hc595_out`, later others) implement a small `Driver` interface: `scan()`, `attach(address)`, `read/write`, `capabilities`. The core stays hardware-agnostic and host-testable with a fake driver.
- **Commissioning mode.** Entered from MQTT (`<root>/sys/commission/...`) or the local UI. It scans the bus or lists free outputs, shows each found device (ROM ID plus current reading, so a sensor can be identified by warming it), and lets the user give it a number or description and assign it to an unbound channel. Changes apply without a recompile; control tasks pick up the new binding at the next cycle boundary.
- **Unbound or missing hardware.** An unbound channel reports quality `Unconfigured`; a bound sensor that disappears reports `Invalid`. Outputs that are unbound or whose driver fails stay at their safe value. Both states are visible in MQTT, Home Assistant and the UI.
- **Validation.** The binding layer rejects a pin used twice, a pin already used by the framework (display I2C, 1-Wire bus, shift register), and ESP32 pins that are unsafe for the requested use: flash pins 6 to 11, input-only pins 34 to 39 for outputs, and strapping pins (0, 2, 5, 12, 15) unless explicitly allowed with a warning.
- **Commissioning is a privileged action.** Over MQTT it is off unless enabled locally (for example from the UI or a boot-button hold), so a broker user cannot silently rebind outputs.

## Class layout

The framework has four layers. Your application only touches the core. The ESP32-specific parts plug into the core through interfaces, so the core and your control logic can be unit-tested on a PC.

_(Diagram "framework class layout, 4 layers" lives in the source doc.)_

Everything named in the entity tree is a `Node`, and every value is an `EntityBase`. A `ControlUnit` is a `Node`, so its entities get its path. MQTT, Store and UI never get called by entities. Instead they walk the frozen `Registry` and react to dirty flags. That is what keeps entities free of MQTT code.

### Entity types: two ways to model roles

_(Diagram "entity design, two options" lives in the source doc.)_

|  | Option 1: one `Entity<T>` with options | Option 2: role classes on a shared base |
|---|---|---|
| Misuse such as logic writing a sensor, or MQTT writing an output | Caught at runtime and logged | Does not compile: `Sensor<T>` has no public `set()`; `Output<T>` has no remote write |
| Defaults | Every entity spells out its options | The role sets them: `Setpoint` persists and accepts remote writes, `Output` must declare a `safeValue` |
| Reading application code | Role is hidden in an options list | Role is the type name |
| For coding agents | One class, many option combinations to get right | Pick the class from a short role table in `AGENTS.md` |
| Framework code | One template | About five small classes (roughly 30 to 60 lines each) over shared `Variable<T>` |
| Class explosion risk | None | Avoided only if persistence, MQTT and UI stay flags, never extra classes |

**Decided: Option 2, role classes on a `Variable<T>` base.** Your instinct is right, and the main reason is that the compiler then enforces who may write what. To keep this from growing back into the original six classes, a class only ever stands for a role, meaning who may write the value. Features like persistence, MQTT and UI are never classes.

### Proposed entity classes

| Class | Use it for | Who writes it | Defaults |
|---|---|---|---|
| `Variable<T>` | Internal values shared between control units, such as a computed demand or a mode flag | Any control unit | Not on MQTT, not persisted |
| `Sensor<T>` | Measurements and binary inputs (`Sensor<float>`, `Sensor<bool>`) | Its input driver only | Has quality and a deadband; read-only remotely |
| `Setpoint<T>` | Targets and configuration (numbers, `bool` switches, `Text<N>` such as a name) | MQTT, UI and logic | Persisted, has min/max/step, accepts remote writes |
| `Output<T>` | Relays, valves and PWM (`Output<bool>`, `Output<float>`) | The owning control unit only | Must declare a `safeValue`; bound to an output channel |
| `Status<E>` | Operating states as an enum with display names | The owning control unit only | Read-only remotely |

A binary state is not its own class: it is `Sensor<bool>`, `Setpoint<bool>` or `Output<bool>`, depending on who writes it. Strings use a fixed-capacity `Text<N>` value type, so there is no heap allocation after start. Secrets are `Setpoint<Text<N>>` with `.secret = true`: never published or logged, and masked in the UI.

### Internal versus exposed

Every class is a thread-safe, named, hierarchical value first. External interfaces are opt-in, per entity, at declaration:

- **No flags:** the value is internal only. Control units share it through the scan-cycle rules; it has a path for logging and debugging, but MQTT, Home Assistant and the UI never see it.
- **`.mqtt = true`:** published on its state topic with the rate-limit options; role classes that accept remote writes also subscribe to `/set`.
- **`.ha = true`:** adds Home Assistant discovery (implies `.mqtt`), with the HA component type derived from the class (sensor, number, switch, select, binary_sensor).
- **`.persist = true`:** stored in NVS (default on for `Setpoint`).
- **`.ui = {...}`:** shown in the local menu with label, group and step.

A `Node` can set defaults for its subtree, for example `ctrl.expose({.mqtt = true, .ha = true})`, so a controller doesn't repeat flags on every member, while a `Variable` inside it stays internal.

```cpp
class Heating : public ControlUnit {
public:
    using ControlUnit::ControlUnit;
    Sensor<float>   temperature{this, "temperature", {.unit = "°C", .deadband = 0.1f, .ha = true}};
    Setpoint<float> target{this, "target", 21.0f, {.min = 5, .max = 30, .ha = true}};  // persisted by default
    Output<bool>    heating{this, "heating", /*safeValue*/ false, {.ha = true}};
    Variable<float> demand{this, "demand", 0.0f};  // internal: shared with other units, never on MQTT
    void execute() override {
        demand = target - temperature;
        heating = demand > 0.5f || (heating && demand > -0.5f);
        // temperature = 5;  // compile error: Sensor is written by its driver only
    }
};
```

### Entity internals

The hierarchy below these classes is settled:

```
Node                     name + parent pointer, path(), intrusive child list
├─ Component             groups entities: heating1/set_temp, pump1/output + pump1/status
│  └─ ControlUnit        a Component that also has execute() and a task class
└─ EntityBase            non-template: quality, timestamp, version, dirty flag, flags, codec hooks
   └─ Variable<T>        typed value, thread-safe get/set, internal by default
      ├─ Sensor<T>       written by its driver only
      ├─ Setpoint<T>     MQTT, UI and logic may write; persisted by default
      ├─ Output<T>       written by its owning unit only; safeValue required
      └─ Status<E>       enum with display names; read-only remotely
```

- **`Node` is the common root** for everything with a name and a place in the tree. `Component : Node` is a pure grouping, such as a pump with `pump1/output` and `pump1/status`, with no logic. `ControlUnit` derives from `Component`, so a controller groups its own entities.
- **`EntityBase` is non-template.** MQTT, Store, UI and the Registry hold `EntityBase*` and work through virtual hooks (`encode`, `decode`, `metadata`) without knowing `T`. This keeps template code small and lets adapters iterate all entities.
- **Semantic subclasses are allowed but thin.** `TemperatureSensor : Sensor<float>` may set defaults such as unit °C, a plausible range and a deadband. It never contains reading code. Reading the hardware stays in drivers bound at runtime through the binding table.
- **Thread safety:**

  - Values up to 8 bytes that are trivially copyable use a spinlock (`portMUX` critical section); larger values such as `Text<N>` or structs use a mutex.
  - Values are copied in and out under the lock; no reference to the stored value ever leaves it.
  - Every write increments a version counter and sets the dirty flag. Readers such as the MQTT bridge or the scan-cycle copy compare versions to detect changes cheaply.
  - Change notification happens after the lock is released, by marking the entity for the runtime; no callback ever runs while a lock is held.

## Refactor plan

The refactor runs in seven phases, each ending with a flashable device that still heats. All open decisions are settled (see Summary), so every phase reflects them.

### Three separated parts

The codebase is split into three parts with a one-way dependency: examples and the board layer use the library; the library never includes anything from either.

| Part | What it is | Depends on | Reuse |
|---|---|---|---|
| 1. PLC library | Entities, Node/Component, ControlUnit, runtime and scheduler, binding layer, MQTT bridge, HA discovery, persistence, UI model, OTA. Portable core plus an ESP32 port and generic chip drivers (DS18B20, 74HC595, GPIO, SSD1306) | Nothing project-specific | The product: used unchanged by any ESP32 application |
| 2. Board / demo layer | One folder per board: pin map, which drivers sit on which bus, `main.cpp` that creates the `PLC`, instantiates example units and calls `start()` | Library | An example of how to run things on this particular board; copied and edited for new hardware |
| 3. Example control units | Small, board-independent units using only the core API (no pins, no Arduino includes), each with host tests | Core API only | Templates for applications and the reference patterns for `AGENTS.md` |

```
lib/plc/                     # 1. PLC library
  core/                      #    portable C++17: entity, node, runtime, binding, codec, osal interfaces
  esp32/                     #    ESP32 port: FreeRTOS osal, NVS store, esp-mqtt bridge, HA discovery, OTA, WiFi
  drivers/                   #    generic chip drivers: ds18b20, hc595, gpio, ssd1306, encoder
  ui/                        #    menu model from metadata (portable)
boards/miniautomation_v1/    # 2. board layer: pins.h, main.cpp, platformio env
examples/                    # 3. example control units, each with its own host test
  heating/  valve_timer/  staircase_light/  pump/  pid/  frost_guard/
test/native/                 #    host tests for core, ui and all examples
test/device/                 #    on-target smoke tests via the board layer
```

Module names used elsewhere in this doc map onto this layout: `plc_core` is `lib/plc/core`, `plc_esp32` is `lib/plc/esp32`, `plc_drivers` is `lib/plc/drivers`, `plc_ui` is `lib/plc/ui`, and `examples/heating` is the heating example.

### Example control units

Each example stays under about 60 lines and shows one core feature that the others don't.

| Example | What it does | Core feature it shows |
|---|---|---|
| `HeatingController` | Hysteresis thermostat: relay on below target minus 0.5 °C, off above target plus 0.5 °C | `Sensor`, `Setpoint`, `Output`, persistence, HA discovery (the demonstrator) |
| `ValveTimer` | Opens a valve at configured times for a configured duration, with a manual override | Slow task class, `Status<E>` (Auto/Open/Closed), time-of-day schedule (needs SNTP; falls back to closed without valid time) |
| `StaircaseLight` | A button turns a light on for N seconds; pressing again restarts the timer | Event-driven `onEvent` on a `Sensor<bool>`, no polling |
| `PumpController` | Runs the pump while heating demand exists plus a run-on time; exercises it 30 s weekly against seizing | Internal `Variable<bool>` shared between two units, timers that survive across cycles |
| `PidController` | Reusable PID component driving an `Output<float>` (PWM or valve position) with anti-windup | Fast task class, `maxExecTime`, a reusable `Component` instantiated twice |
| `FrostGuard` | Forces heating on below 5 °C regardless of mode; forces safe state if the sensor is Invalid | Quality handling and safe-state rules |

`HeatingController` is ported in Phase 2 and stays the acceptance demonstrator. The other five are written in Phase 6, each with host tests driven by the simulated clock, and each becomes a pattern entry in `AGENTS.md`.

### Phases

1. **Phase 0: Baseline.** Commit the current working tree. Add a `native` PlatformIO env and CI that builds firmware plus host tests. Fix the defects that are cheap and dangerous now: scheduler tick and `vTaskDelayUntil`, MQTT reconnect blocking, password logging, queue leak, GUI map erase, boot output state. Exit: same features, no known crash paths.
2. **Phase 1: Core model.** Create `plc_core` with `Node`, `Entity<T>` (options, access, quality, atomic get/set, dirty flag), enum entities, registry frozen at start, text codec. Host tests for paths, conversions, validation, concurrent read/write. Exit: core builds and tests on host, not yet used by firmware.
3. **Phase 2: Runtime.** `ControlUnit` (setup, execute, onEvent, shutdown) and a rewritten, host-tested scheduler: one task per priority class, `vTaskDelayUntil`, cycle-time and overrun statistics, input copy and output commit, coalesced change events, pending slots for remote writes, per-task watchdog with safe state, Housekeeping task. Port `HeatingController` and the lambda tasks. Exit: demonstrator logic runs at 500 ms with measured jitter, MQTT still on the old client through an adapter.
4. **Phase 3: Drivers and MQTT bridge.** Add the hardware binding layer (channels, Driver interface, binding table, pin validation, commissioning over MQTT). Move DS18B20 to an async 1-Wire driver with bus scan and multiple sensors per pin (update entity with quality), 74HC595 and GPIO to output drivers honouring `safeValue`. Replace `MqttClient`/`MqttInterface`/`MqttEntity` with an `esp-mqtt` bridge: topic table, dirty-flag publishing, throttle, deadband, heartbeat, token bucket, LWT, republish on reconnect. Delete the old MQTT classes. Add Home Assistant MQTT discovery generated from entity metadata (retained config topics, availability via LWT, published on connect and on HA restart via homeassistant/status). Add OTA: dual app partitions with rollback, an OTA command or ArduinoOTA in the network task, outputs forced to safe state and control tasks stopped before flashing, image marked valid only after a successful boot and first MQTT connect. Exit: acceptance criteria 3, 4, 7 pass; broker-outage soak test; the demonstrator appears in Home Assistant without YAML; an OTA update and a forced rollback both succeed.
5. **Phase 4: Persistence and secrets.** NVS `Store` behind an interface, persisted entities with debounce, versioned CRC records, factory reset. Move credentials into `System` secret entities; remove the hard-coded `Preferences` code from `Application`. Exit: criterion 6 passes; credentials never appear on serial or MQTT.
6. **Phase 5: UI.** Menu model generated from metadata (host-testable), SSD1306 renderer and encoder or button input as adapters, toast messages kept as a diagnostics view, and a commissioning screen to scan, label and assign sensors and outputs on the device. Exit: criterion 5 passes; a new DS18B20 can be added and assigned to a channel from the UI alone.
7. **Phase 6: Developer experience.** `AGENTS.md` (replacing `CLAUDE.md` content), the five further example units with host tests, all examples and the board layer compiled in CI, application template, common mistakes list, how-to sections for Home Assistant discovery and OTA, and a short Home Assistant migration guide: remove the old manual MQTT YAML (for example the HeizungStoeckl climate block), clear old retained topics under esp32/ with one documented mosquitto_pub or MQTT Explorer step, flash the new firmware, confirm the device and its entities appear under Settings > Devices via discovery, set areas and friendly names, then repoint automations and dashboards to the new entity ids. Exit: a new controller can be added from the docs alone, checked by having an agent build one example from scratch.

### Current to target mapping

| Current file | Fate | Phase |
|---|---|---|
| `entities/base/entity_base.*`, `entities/types/*` | Replaced by `plc_core/entity` | 1 |
| `utils/callback_manager.h` | Replaced by runtime change events | 2 |
| `core/scheduler.h`, `control/*` | Replaced by `plc_core/runtime` | 2 |
| `core/application.*` | Becomes `PLC` facade in `plc_esp32` | 2 to 4 |
| `examples/advanced/heating_controller.h` | Rewritten as `examples/heating` | 2 |
| `hardware/sensors/temperature/*` | `plc_drivers/ds18b20` | 3 |
| `hardware/outputs/binary/*` | `plc_drivers/hc595` | 3 |
| `communication/mqtt/*`, `entities/mqtt/*` | Replaced by `plc_esp32/mqtt_bridge` | 3 |
| `config/config.h`, `myConfig.h` | Board pins stay; credentials become first-boot defaults only | 4 |
| `ui/display/mini_gui.h` | Split into `plc_ui` model + SSD1306 adapter | 5 |
| `network/ota/ota_update.h` (empty) | Implemented as plc_esp32/ota with rollback (Phase 3) | 3 |
| `CLAUDE.md`, `README.md` | Rewritten around `AGENTS.md` | 6 |

