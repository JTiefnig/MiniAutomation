# Mini Automation: MQTT-Based PLC Software for ESP32

Welcome to the Mini Automation project repository! Mini Automation is an open-source MQTT-based Programmable Logic Controller (PLC) software designed to run on ESP32 microcontrollers. This project aims to provide a robust foundation for building versatile control applications, focusing on home automation as its initial use case.

## Project Overview

### Purpose

Mini Automation is developed to create a foundation for building IoT control systems that utilize MQTT for seamless communication between devices. The software architecture is built with flexibility and extensibility in mind, making it easy for developers to create various control tasks.

### Key Features

- **Control units in scan cycles:** Units run in up to three fixed-rate tasks (fast, normal, slow) on one core. Network, display and storage run separately and never delay control.
- **One entity tree for everything:** Declare a value once; MQTT topics, Home Assistant discovery, storage and the display menu follow from its options.
- **Safe outputs:** Every output has a safe value for boot, faults, restarts and updates. Sensor values carry a quality.
- **Hardware assigned on the device:** Which sensor or relay backs a channel can be changed on the display, over serial or MQTT, without a new build.
- **Stored settings:** Setpoints and credentials survive a restart; factory reset by button.
- **OTA updates with rollback:** An update that crashes or does not reach the MQTT broker is undone.
- **Tested on the PC:** The core, the menu and all examples have host tests that need no hardware.

## Getting Started

```bash
cp config/myConfig.h.template config/myConfig.h   # fill in WiFi and MQTT credentials
pio test -e native                                # host tests
pio run -t upload                                 # build and flash over USB
```

- Writing your own control units: [AGENTS.md](AGENTS.md), with [examples](examples/) and an [application template](examples/app_template/main.cpp)
- Moving an existing Home Assistant setup: [docs/home-assistant-migration.md](docs/home-assistant-migration.md)

## Use Case: Home Automation

The initial use case for Mini Automation focuses on home automation. Specifically, it aims to enable control of a heating system, using MQTT and integration with platforms like Home Assistant. This use case serves as a practical example of how Mini Automation can be applied in real-world scenarios.
