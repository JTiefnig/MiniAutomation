# Moving Home Assistant to the new firmware

The new firmware announces itself to Home Assistant through MQTT discovery. Topics and entity
ids change, so the old manual configuration has to go. Plan about half an hour, and make sure
you can switch the heating by hand meanwhile.

## 1. Remove the old YAML

In `configuration.yaml` (or the included MQTT file) delete every manual entry that points to a
topic under `esp32/`, for example the `HeizungStoeckl` climate block. Keep a copy: you need
the old entity ids in step 5. Then check the configuration and restart Home Assistant.

## 2. Clear old retained messages

Brokers keep retained messages until they are overwritten with an empty one. Look for leftovers:

```bash
mosquitto_sub -h BROKER -u USER -P PASSWORD -t 'esp32/#' -v --retained-only -W 3
```

Clear each topic listed, or delete the `esp32` branch in MQTT Explorer:

```bash
mosquitto_pub -h BROKER -u USER -P PASSWORD -t 'esp32/heat_test/temp' -r -n
```

Do not clear `homeassistant/.../esp32/...`: those are the new discovery messages.

## 3. Flash the new firmware

The first time over USB, because the flash layout changes: `pio run -t upload`.

## 4. Check the device

Open **Settings > Devices & services > MQTT**. The device **MiniAutomation** should be there:

| Entity | Type | Topic |
|---|---|---|
| heating temperature | sensor | `plc/heating/temperature` |
| heating target | number | `plc/heating/target` |
| heating mode | select (off, auto, heat) | `plc/heating/mode` |
| heating | binary sensor | `plc/heating/heating` |
| Relay 1 to Relay 7 | switch | `plc/relayN/switch` |
| uptime, heap, RSSI, faults, ... | diagnostics | `plc/sys/...` |

Nothing there? Check that `plc/status` is `online` and that the MQTT integration has discovery
enabled with the prefix `homeassistant`.

## 5. Put it to use

1. Assign the device to an area and rename entities as you like. Names set here survive updates.
2. Replace the old entity ids in automations, scripts and dashboards.

Discovery creates a number and a select, not a `climate` entity. For a thermostat card add:

```yaml
mqtt:
  climate:
    - name: Heating
      unique_id: plc_heating_climate
      availability_topic: plc/status
      modes: ["off", "auto", "heat"]
      mode_state_topic: plc/heating/mode
      mode_command_topic: plc/heating/mode/set
      temperature_state_topic: plc/heating/target
      temperature_command_topic: plc/heating/target/set
      current_temperature_topic: plc/heating/temperature
      min_temp: 5
      max_temp: 30
      temp_step: 0.5
```

Mind the modes: `auto` is the thermostat. `heat` switches the relay on permanently, whatever
the temperature.

## Removing the device later

Switch it off and clear its retained `homeassistant/+/esp32/+/config` and `plc/#` topics as in
step 2.
