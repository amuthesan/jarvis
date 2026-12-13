# Changelog

All notable changes to the **J.A.R.V.I.S. AI Assistant** firmware (heavily modified, standalone fork of [78/xiaozhi-esp32](https://github.com/78/xiaozhi-esp32) for the Hosyond 2.8" IPS ESP32-S3 development board) will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

---

## [v0.3.0] - 2026-12-13

### Changed
- **Standalone J.A.R.V.I.S. Repository Migration**:
  - Migrated Jarvis out of the Hosyond demo tree into its own standalone repository (`https://github.com/amuthesan/jarvis`).
  - Explicitly declared project as a heavily modified, upstream-incompatible fork of `78/xiaozhi-esp32`.
  - Renamed ESP-IDF project target to `jarvis` (`build/jarvis.bin` and `build/merged-binary.bin`).
- **Trimmed Codebase & Dependencies**:
  - Removed ~100 unrelated upstream board definitions, unused chip targets, unused codecs/LED drivers, and non-`en-US` locale payloads.
  - Trimmed `main/idf_component.yml` down to the 18 essential ESP-IDF components (30 locked dependencies) required by Jarvis and committed `dependencies.lock` for reproducible builds.
- **Portable Build, Flash & CI Tooling**:
  - Rewrote `build.sh` and `flash.sh` without hardcoded user paths, adding automatic ESP-IDF/PlatformIO detection, cross-platform macOS/Linux serial port detection, and automatic `build.nosync` handling on iCloud Drive.
  - Updated GitHub Actions workflow (`.github/workflows/build.yml`) to build the `hosyond-es3c28p` Jarvis target directly.

### Added
- **Bundled Hardware Documentation**:
  - Added Hosyond 2.8" IPS ESP32-S3 (`ES3C28P` / `ES3N28P`) schematic, mechanical dimensions, datasheet specification, quick start guide, and user manual under `docs/hardware/`.

---

## [v0.2.2] - 2026-09-09

### Added
- **Meshtastic Network Node Integration**:
  - Auto-connect and bidirectional communication with local Meshtastic LoRa node (`PiKa_3368`) via TCP port 4403.
  - Full Nanopb protobuf decoding for `FromRadio` packets, supporting Channel messages, Direct Messages (DMs), node info, and routing packets.
  - Real-time packet parsing extracting sender name/node ID, message text, and SNR telemetry.
- **Dedicated Meshtastic Message Overlay HUD**:
  - Modern full-width overlay card rendered centered on the 2.8" IPS LCD.
  - Hides Arc Reactor and environmental badge while message is active for clean visual focus.
  - Message type badge in header: `[ DIRECT MESSAGE ]` (Gold `#FFB300`) or `[ MESH CHANNEL ]` (Cyan `#00E5FF`).
  - Completely resolved header text overlap by moving SNR telemetry into footer: `-- LORA MESH • SNR: +X.XdB • TAP TO CLOSE --`.
  - Tap-to-dismiss and 20-second auto-dismiss timer restoring the Arc Reactor and live sensor telemetry.
- **Auditory Alert & Voice Readout**:
  - Instant chime notification (`OGG_POPUP`) upon message reception.
  - Background FreeRTOS task handles Google Translate TTS speech generation and streaming.
  - Onboard `esp_mp3_dec` decoding directly to ES8311 I2S audio output.
  - Spoken announcements:
    - Channel: *"David you have message from Mesh Channel. <message>"*
    - Direct: *"David you have message from <sender>. <message>"*

---

## [v0.2.1] - 2026-09-09

### Added
- **Combo Sensor Module Support (AHT20 + BMP280)**:
  - Dedicated I2C bus `I2C_NUM_1` configured on **IO2 (SDA)** and **IO3 (SCL)** at 100 kHz.
  - Isolated from internal touch controller (FT6336 at `0x38` on `I2C_NUM_0` / Port P3) to prevent I2C address collision.
  - **AHT20 Sensor Driver**:
    - High-accuracy relative humidity and ambient temperature measurements at I2C address `0x38`.
    - Automatic calibration check, measurement triggering, and status polling.
  - **BMP280 Sensor Driver**:
    - High-precision barometric pressure and ambient temperature measurements.
    - Dual-address auto-detection (`0x76` or `0x77`).
    - 24-byte factory calibration coefficient compensation and real-time altitude estimation.
  - **On-Screen Live Environmental Status HUD Badge**:
    - Relocated telemetry to a sleek vertical column layout on the left side of the screen (`LV_ALIGN_LEFT_MID, 4, -4`), completely eliminating any overlap with the central Arc Reactor / J.A.R.V.I.S. HUD or top status bar.
    - Centered multiline vertical badge layout:
      - Cyan Thermostat Icon (`MATERIAL_SYMBOLS_DEVICE_THERMOSTAT`)
      - Temperature (e.g., `24.3°C`)
      - Humidity (e.g., `48%`)
    - Semi-transparent HUD badge card with cyan outline (`COLOR_CYAN_PRIMARY` / `#00f0ff`) and rounded corners.
    - Center Arc Reactor slightly offset (`+14px` X) to establish a clean ~12px visual clearance and balanced symmetry.
    - Asynchronous FreeRTOS background task (`sensor_reader`) refreshes readings every 3 seconds with zero UI blocking.
  - **Temperature Calibration System (Voice & Tool Driven)**:
    - **Voice Intent Calibration**: Whenever the user tells Jarvis what the actual room temperature is (e.g. *"The temperature is 24 degrees"*, *"Calibrate temperature to 25°C"*, *"Room temp is 23.5"*), Jarvis computes the required calibration offset from the raw sensor reading and applies it immediately.
    - **Persistent Storage (NVS)**: Calibration offset is stored in NVS namespace `sensor` key `temp_offset`, persisting seamlessly across device reboots.
    - **Instant Visual HUD Feedback**: Displays a gold notification badge (`CALIB: 24.0°C`) on screen and immediately refreshes the vertical environmental HUD indicator.
    - **MCP Agent Tool `self.environment.calibrate_temperature`**: Enables AI backend to execute calibrated offsets dynamically when conversational speech is processed.
    - **MCP Type Coercion**: Enhanced MCP string property parser to accept numeric floats/doubles without type rejection.
  - **Agent Tool Integration (MCP)**:
    - Registered `self.environment.get_sensor_data` enabling XiaoZhi AI to autonomously inspect and report current environmental metrics (temperature, humidity, barometric pressure, altitude).
    - Added `self.environment.calibrate_temperature` for conversational sensor calibration.
  - **System Status Integration**:
    - Board interface methods `GetEnvironment()`, `GetHumidity()`, and `GetTemperature()` updated to report calibrated ambient metrics.

---

## [v0.2.0] - 2026-09-09

### Added
- **Battery Level Monitoring**:
  - Hardware voltage divider measurement on **IO9** with $R_1 (\text{high side}) = 200\text{ k}\Omega$ and $R_2 (\text{GND}) = 200\text{ k}\Omega$ (1:1 divider, multiplier 2.0x).
  - ESP32-S3 pin mapping to `ADC_UNIT_1`, `ADC_CHANNEL_8`.
  - Integration with `AdcBatteryMonitor` (`espressif/adc_battery_estimation`) and board override `GetBatteryLevel()`.
  - Automatic battery percentage and charging bolt status icons on the top status bar.
- **Intelligent LCD Backlight Dimming**:
  - Backlight control on **IO45** (PWM backlight).
  - Inactivity timeout: dims display brightness from 100% to 15% after 20 seconds of idle time.
  - Preserved continuous voice wake word listening during dimming (`cpu_max_freq = -1`).
  - Instant wake up back to 100% brightness on:
    - Voice activity and wake word trigger (`SetPowerSaveLevel`)
    - Voice text / transcript reception (`OnVoiceText`)
    - BOOT button click or press (`boot_button_`)
    - Capacitive touchscreen tap/press (`lv_indev_add_event_cb`)

### Changed
- Updated `config.h` with battery ADC constants and backlight dimming parameters.
- Updated hardware pinout in `README.md` to reflect battery voltage divider on GPIO 9.

---

## [v0.1.2] - 2026-09-07

### Added
- **ARKBOT Locomotion & Gesture Actions**:
  - Expanded robot command suite with 9 new actions: Cyber Twerk, Hula Hoop Dance, Moonwalk Glide, Body Wave, 180° Turn Right, Step Forward, Step Back, Stand High, and Stand Low.
  - Direct English voice triggers for instant robot execution.
  - Cloud MCP tool registrations for LLM-driven autonomous action dispatching.
- **Auto Subnet Discovery**:
  - Asynchronous background Wi-Fi scanner to discover and pair with ARKBOT on local network automatically.

---

## [v0.1.1] - 2026-09-07

### Added
- **Iron Man J.A.R.V.I.S. Arc Reactor HUD Display**:
  - Custom LVGL UI replacing cartoon emoji display with futuristic glowing cyan & gold Arc Reactor visual.
  - Dynamic pulse animations reacting in real time to voice states (idle, listening, thinking, speaking).
  - Cleaned layout using XiaoZhi's native text and status styling on a true dark background.

---

## [v0.1.0] - 2026-09-06

### Added
- Initial port of XiaoZhi AI voice assistant to Hosyond 2.8" IPS ESP32-S3 (`ES3C28P` / `ES3N28P`).
- Hardware support for ILI9341V 320x240 display over SPI with DMA.
- ES8311 audio codec driver over I2S with NS4168 speaker amplifier (GPIO 1 enable).
- FT6336 capacitive touch controller support over I2C with auto-detection fallback.
- WS2812 smart RGB LED indicators on GPIO 42.
- Boot button chat toggle and captive portal Wi-Fi provisioning.
- Basic ARKBOT robot client integration.
