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
| flow, return temperature | sensor | `plc/heating_circuit/flow`, `.../return` |
| flow target | number (15 to 65 °C) | `plc/heating_circuit/target` |
| mode | select (off, on) | `plc/heating_circuit/mode` |
| state | sensor (off, closing, regulating, sensor fault, overheat) | `plc/heating_circuit/state` |
| pump, valve open, valve close | binary sensor | `plc/heating_circuit/pump`, ... |
| valve position (estimated) | sensor | `plc/heating_circuit/position` |
| Relay 1 to Relay 5 | switch | `plc/relayN/switch` |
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
      modes: ["off", "heat"]
      mode_state_topic: plc/heating_circuit/mode
      mode_state_template: "{{ 'heat' if value == 'on' else 'off' }}"
      mode_command_topic: plc/heating_circuit/mode/set
      mode_command_template: "{{ 'on' if value == 'heat' else 'off' }}"
      temperature_state_topic: plc/heating_circuit/target
      temperature_command_topic: plc/heating_circuit/target/set
      current_temperature_topic: plc/heating_circuit/flow
      min_temp: 15
      max_temp: 65
      temp_step: 0.5
```

The temperature is the flow temperature of the mixing circuit, not a room temperature.

## From firmware 0.2 to 0.3

0.3 replaces the room thermostat on relay 8 with the mixing circuit on relays 6 to 8, and
drops Relay 6 and Relay 7. Their old entities stay in Home Assistant as unavailable: delete
them there, then clear the retained `plc/heating/#`, `plc/relay6/#` and `plc/relay7/#` topics
as in step 2. If bindings were ever changed on the device, the stored table wins over the new
defaults: bind `plc/heating_circuit/pump`, `valve_open` and `valve_close` to `hc595` 5, 6
and 7 with the commissioning commands, or run `factory-reset`.

## Removing the device later

Switch it off and clear its retained `homeassistant/+/esp32/+/config` and `plc/#` topics as in
step 2.
