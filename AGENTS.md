# AGENTS.md

## Project

**J.A.R.V.I.S.** is a heavily modified, standalone ESP-IDF C/C++ voice-assistant firmware forked from [78/xiaozhi-esp32](https://github.com/78/xiaozhi-esp32) and tailored exclusively for the **Hosyond 2.8" IPS ESP32-S3** board (`hosyond-es3c28p`). It is **not compatible** with upstream XiaoZhi releases or multi-board builds.

Tested with ESP-IDF `5.5.5` (supports ESP-IDF `>= 5.5.2`).

## Architecture

- `main/boards/hosyond-es3c28p/`: Board pinout (`config.h`), build variant (`config.json`), peripheral init (`hosyond_es3c28p.cc`), Iron Man Arc Reactor LVGL HUD (`jarvis_lcd_display.*`), and ARKBOT HTTP/voice controller (`arkbot_client.*`).
- `main/meshtastic/`: Local Meshtastic LoRa TCP client (`:4403`), bundled Nanopb runtime, and compiled Meshtastic protobufs.
- `main/sensors/`: Dedicated I2C1 drivers for AHT20 (`0x38`) and BMP280 (`0x76`/`0x77`).
- `main/boards/common/`: Shared board abstractions (`WifiBoard`, `AdcBatteryMonitor`, `Backlight`, `Button`, `PowerSaveTimer`).
- `main/audio/`: ES8311 codec, AFE audio engine, Opus/MP3 audio services, and ESP-SR WakeNet (`wn9_jarvis_tts`).
- `main/display/` & `main/led/`: LVGL display layer and WS2812 RGB LED indicator.
- `main/protocols/` & `main/mcp_server.*`: Cloud WebSocket/MQTT transport and device-side MCP tool registry.
- `scripts/build.py` & `build.sh`: Canonical build entry points.

## Required Rules

- Target board is `hosyond-es3c28p` (ESP32-S3, 16MB QIO Flash, 8MB Octal PSRAM, `partitions/v2/16m.csv`).
- Keep `I2C_NUM_1` (`GPIO 2`/`3`) isolated from `I2C_NUM_0` (`GPIO 15`/`16`) to avoid FT6336/AHT20 `0x38` address collisions.
- Change runtime state through `Application::SetDeviceState()` and schedule UI/app mutations from background FreeRTOS tasks via `Application::Schedule()` or LVGL locks (`DisplayLockGuard`).
- Do not block the main event loop or audio tasks.
- Preserve NVS key compatibility (`sensor/temp_offset`, `arkbot/host`, `wifi`, etc.).
- Do not manually edit generated/vendor output (`build/`, `managed_components/`, `sdkconfig`, `main/assets/lang_config.h`). Commit `dependencies.lock` when intentionally changing `main/idf_component.yml`.

## Commands

```bash
# Build firmware (en-US, "Hi Jarvis" wake word)
./build.sh

# Flash merged firmware over USB-C
./flash.sh

# Format touched C/C++ files
clang-format -i <files>
```

## Documentation

- Project overview & pinout: `README.md`
- Version history: `CHANGELOG.md`
- Hardware schematics & manuals: `docs/hardware/`
- Protocols: `docs/mcp-protocol.md`, `docs/mcp-usage.md`, `docs/websocket.md`, `docs/mqtt-udp.md`
