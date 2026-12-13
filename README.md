# J.A.R.V.I.S. AI Assistant Firmware

Standalone ESP-IDF C/C++ voice assistant firmware tailored for the **Hosyond 2.8" IPS ESP32-S3 Development Board** (`ES3C28P` capacitive touch / `ES3N28P` non-touch), featuring an Iron Man **J.A.R.V.I.S. Arc Reactor LVGL HUD**, offline **"Hi Jarvis"** wake-word detection, **ARKBOT** quadruped robot control, **AHT20 + BMP280** environmental telemetry with voice calibration, and **Meshtastic LoRa** messaging with live HUD cards and spoken TTS alerts.

> [!WARNING]
> **Heavily Modified Fork — Incompatible with Upstream XiaoZhi**
>
> This repository is a **fork of [78/xiaozhi-esp32](https://github.com/78/xiaozhi-esp32)** (branched from `v2.4.2`). It has been **heavily modified** — including core board/display/MCP interfaces, custom Arc Reactor UI, embedded Nanopb Meshtastic TCP client, dedicated I2C environmental sensors, ARKBOT voice/HTTP controller, and a trimmed single-board build system.
>
> **As a result, this firmware is NOT compatible with upstream XiaoZhi builds, upstream OTA firmware images, or other XiaoZhi development boards.** Do not flash upstream XiaoZhi binaries onto a Jarvis device or attempt to merge upstream board definitions directly without manual porting.

---

## Key Features

- **Iron Man J.A.R.V.I.S. Arc Reactor HUD**: Custom LVGL 9 interface on a 320×240 IPS dark background with rotating concentric reactor rings and color/pulse animations reacting in real time to assistant states (standby, listening, thinking, speaking, action).
- **Offline Wake Word (`"Hi Jarvis"`)**: Powered by Espressif `esp-sr` AFE + WakeNet9 (`wn9_jarvis_tts`), with click-to-talk fallback via the onboard BOOT button (`GPIO 0`).
- **Meshtastic LoRa Mesh Integration**:
  - Connects to a local Meshtastic node over TCP port `4403` using bundled Nanopb + compiled Meshtastic protobufs (`main/meshtastic/`).
  - Full-width centered HUD overlay card distinguishing `[ DIRECT MESSAGE ]` (Gold) and `[ MESH CHANNEL ]` (Cyan) with SNR telemetry footer, tap-to-dismiss, and 20s auto-dismiss.
  - Instant chime alert (`OGG_POPUP`) + spoken voice readout via MP3 TTS streaming decoded on-device with `esp_mp3_dec`.
  - Voice & MCP tools to read recent messages, list mesh nodes, send channel/DM messages, and update the Meshtastic node IP.
- **ARKBOT Quadruped Robot Control**:
  - Autonomous local Wi-Fi subnet scanner to locate and bind ARKBOT automatically.
  - Real-time English voice trigger interception + Cloud MCP tool definitions for 13 locomotion and gesture actions.
- **Environmental Telemetry (AHT20 + BMP280)**:
  - Dedicated `I2C_NUM_1` bus on `GPIO 2` (SDA) and `GPIO 3` (SCL) isolated from the touchscreen I2C bus to avoid the `0x38` address collision between FT6336 and AHT20.
  - Live left-aligned HUD telemetry badge (temperature & humidity) refreshed asynchronously every 3 seconds.
  - Conversational & MCP temperature calibration (`self.environment.calibrate_temperature`) persisted to NVS.
- **Battery Monitoring & Smart Power Saving**:
  - Hardware 1:1 voltage divider on `GPIO 9` (`ADC1_CH8`, 200 kΩ / 200 kΩ) reporting live battery percentage and charging state on the status bar.
  - Automatic LCD backlight dimming from 100% to 15% after 20 seconds of inactivity while keeping `"Hi Jarvis"` wake-word detection active; instant wake on voice, button, or touch.

---

## Hardware Pinout Mapping (`Hosyond ES3C28P / ES3N28P`)

| Subsystem | Signal | ESP32-S3 GPIO | Notes |
|---|---|---|---|
| **2.8" IPS Display** | SPI SCK | `GPIO 12` | 40 MHz SPI2 bus |
| | SPI MOSI | `GPIO 11` | SPI Master Out Slave In |
| | SPI CS | `GPIO 10` | Display Chip Select |
| | DC | `GPIO 46` | Data / Command |
| | Backlight | `GPIO 45` | PWM backlight dimming |
| | Controller | `ILI9341V` | 320×240 IPS landscape, inverted colors |
| **Audio Codec & Amp** | I2S MCLK | `GPIO 4` | Master clock |
| | I2S BCLK | `GPIO 5` | Bit clock |
| | I2S WS (LRCK) | `GPIO 7` | Word select |
| | I2S DIN (MIC) | `GPIO 6` | ES8311 ADC input |
| | I2S DOUT (SPK) | `GPIO 8` | ES8311 DAC output |
| | I2C0 SCL / SDA | `GPIO 15` / `GPIO 16` | ES8311 control (`0x18`, 400 kHz) |
| | PA Enable | `GPIO 1` | Active LOW enables onboard NS4168 amp |
| **Capacitive Touch** | I2C0 SCL / SDA | `GPIO 15` / `GPIO 16` | Shared I2C0 bus, FT6336 (`0x38`, auto-detected) |
| | INT / RST | `GPIO 17` / `GPIO 18` | Touch interrupt & reset |
| **External Sensors** | I2C1 SDA / SCL | `GPIO 2` / `GPIO 3` | Dedicated 100 kHz bus for AHT20 (`0x38`) + BMP280 (`0x76`/`0x77`) |
| **Status LED** | Data | `GPIO 42` | WS2812 RGB LED |
| **Battery ADC** | VBAT Sense | `GPIO 9` | `ADC1_CH8`, 1:1 voltage divider ($R_1 = 200\text{ k}\Omega, R_2 = 200\text{ k}\Omega$) |
| **Controls** | BOOT Button | `GPIO 0` | Click: Toggle chat / Hold at boot: Wi-Fi provisioning |

Hardware documentation (schematics, mechanical dimensions, specifications, quick start, and user manual) is bundled in [`docs/hardware/`](docs/hardware/).

---

## Dependencies, Libraries & Plugins

All required firmware libraries are declared in [`main/idf_component.yml`](main/idf_component.yml) and version-locked in [`dependencies.lock`](dependencies.lock) for reproducible builds via the **ESP-IDF Component Manager**, while Nanopb and the compiled Meshtastic protobufs are bundled directly under [`main/meshtastic/`](main/meshtastic/).

| Component / Library | Source | Purpose |
|---|---|---|
| `espressif/esp_lcd_ili9341` | IDF Component Registry | 2.8" ILI9341V SPI LCD driver |
| `espressif/esp_lcd_touch_ft5x06` | IDF Component Registry | FT6336 capacitive touch driver |
| `lvgl/lvgl` (`~9.5.0`) + `esp_lvgl_port` | IDF Component Registry | LVGL graphics engine for Arc Reactor & Meshtastic HUD |
| `78/xiaozhi-fonts` | IDF Component Registry | Noto Sans & Material Symbols font/icon assets |
| `espressif/esp-sr` (`~2.4.7`) | IDF Component Registry | AFE audio front-end + WakeNet9 (`wn9_jarvis_tts`) |
| `espressif/esp_codec_dev` | IDF Component Registry | ES8311 I2S/I2C audio codec driver |
| `espressif/esp_audio_codec` & `esp_audio_effects` | IDF Component Registry | Opus voice streaming + `esp_mp3_dec` TTS decoder |
| `78/esp-wifi-connect` & `78/esp-ml307` | IDF Component Registry | Wi-Fi captive portal provisioning & HTTP/WS/MQTT/UDP stack |
| `espressif/adc_battery_estimation` | IDF Component Registry | ADC battery percentage & voltage estimation |
| `espressif/button` & `espressif/led_strip` | IDF Component Registry | BOOT button events & WS2812 RGB LED driver |
| `espressif/esp_mmap_assets`, `esp_new_jpeg`, `esp_image_effects`, `esp_emote_expression` | IDF Component Registry | Assets partition memory mapping, JPEG/snapshot encoding & media utilities |
| **Nanopb + Meshtastic Protobufs** | Bundled (`main/meshtastic/`) | Local LoRa node TCP (`:4403`) protobuf encoding/decoding |
| **AHT20 & BMP280 Drivers** | Bundled (`main/sensors/`) | Temperature, humidity, barometric pressure & altitude |
| **ARKBOT Client** | Bundled (`main/boards/hosyond-es3c28p/`) | Subnet discovery & HTTP locomotion control |

---

## Quick Start

### Prerequisites
- **ESP-IDF `>= 5.5.2`** (tested with ESP-IDF `5.5.5` and `6.0.2`, Xtensa ESP32-S3 toolchain)
- **Python 3** with ESP-IDF environment packages (`esptool`, `pyserial`)
- Internet access on the first build so ESP-IDF Component Manager downloads the pinned components from `dependencies.lock` into `managed_components/`.

### 1. Clone & Build Firmware
```bash
git clone https://github.com/amuthesan/jarvis.git
cd jarvis

# If using standard ESP-IDF, source export.sh first (optional if using PlatformIO ESP-IDF):
# source ~/esp/esp-idf/export.sh

./build.sh
```
`./build.sh` builds the `hosyond-es3c28p` target with `--language en-US --wake-word wn9_jarvis_tts` and outputs:
- `build/merged-binary.bin` — Complete all-in-one flash image (`0x0`)
- `build/jarvis.bin` — Application binary (`0x20000`)
- `build/generated_assets.bin` — Fonts, icons, and WakeNet assets (`0x800000`)
- `build/bootloader/bootloader.bin` & `build/partition_table/partition-table.bin`

### 2. Flash to Board
Connect the Hosyond ES3C28P via USB-C and run:
```bash
./flash.sh
```
Or specify the serial port explicitly:
```bash
./flash.sh /dev/cu.usbmodem14C19FD1BBB01   # macOS
./flash.sh /dev/ttyACM0                     # Linux
```
*(Tip: If auto-reset does not enter ROM bootloader mode, hold `BOOT`, tap `RESET`, release `BOOT`, and re-run `./flash.sh`.)*

---

## Configuration & Usage

### Wi-Fi Provisioning
1. On first boot (or while holding `BOOT` at startup), Jarvis starts a captive portal hotspot (`Xiaozhi-XXXX`) and displays a QR code on screen.
2. Connect to the hotspot and open `http://192.168.4.1` if the portal does not open automatically.
3. Choose your 2.4 GHz Wi-Fi network, enter the password, save, and reboot.

### Voice & MCP Controls
- **Wake**: Say **"Hi Jarvis"** or click the `BOOT` button (`GPIO 0`).
- **ARKBOT Actions**: `Hula Hoop dance`, `Moonwalk Glide`, `Body Wave`, `Turn back (180° right)`, `Step back`, `Step forward`, `Stand high`, `Stand low`, `Stand at ease`, `Cyber Twerk`, `Sit down`, `Stand up`, and `Local subnet scan`.
- **Environment Calibration**: Say *"Calibrate temperature to 24.5 degrees"* or *"Room temperature is 24 degrees"* — offset is calculated against raw sensor readings and saved to NVS (`sensor/temp_offset`).
- **Meshtastic**: Automatically connects to the configured node IP on TCP port `4403` (configurable via MCP tool `self.meshtastic.set_host`). Tap the LCD overlay card to dismiss an incoming message early.

---

## Repository Layout

```text
jarvis/
├── build.sh                     # Portable one-command firmware build script
├── flash.sh                     # Portable 1200-baud touch + esptool flasher
├── CMakeLists.txt               # Root ESP-IDF project definition (project: jarvis)
├── dependencies.lock            # Pinned ESP-IDF Component Manager lockfile
├── sdkconfig.defaults           # Base ESP-IDF & LVGL configuration
├── sdkconfig.defaults.esp32s3   # ESP32-S3 16MB QIO Flash + 8MB Octal PSRAM defaults
├── partitions/v2/16m.csv        # 16MB flash partition layout (OTA + assets partition)
├── scripts/                     # Build, language generation, asset & audio utilities
├── docs/
│   ├── hardware/                # Hosyond ES3C28P schematic, spec, size, quick start & manual
│   └── *.md                     # Protocol & architecture reference docs (MCP, WS, MQTT, BluFi)
└── main/
    ├── idf_component.yml        # Trimmed ESP-IDF component manifest
    ├── Kconfig.projbuild        # Jarvis Kconfig options
    ├── CMakeLists.txt           # Main component sources & asset packing
    ├── boards/
    │   ├── common/              # Shared Wi-Fi, battery ADC, backlight, button & power-save helpers
    │   └── hosyond-es3c28p/     # Board pinout, ES8311/ILI9341V/FT6336 init, Arc Reactor HUD & ARKBOT
    ├── sensors/                 # AHT20 & BMP280 I2C1 drivers
    ├── meshtastic/              # TCP client, Nanopb runtime & compiled Meshtastic protobufs
    ├── audio/                   # ES8311 codec, AFE audio engine, Opus/OGG services & wake words
    ├── display/                 # Display base classes & LVGL display framework
    ├── protocols/               # WebSocket & MQTT/UDP cloud transports
    └── assets/                  # Embedded en-US audio prompts & common chimes
```

---

## Documentation & Changelog

- Version history: [`CHANGELOG.md`](CHANGELOG.md)
- Hardware schematics & manuals: [`docs/hardware/`](docs/hardware/)
- Protocol specifications: [`docs/mcp-protocol.md`](docs/mcp-protocol.md), [`docs/mcp-usage.md`](docs/mcp-usage.md), [`docs/websocket.md`](docs/websocket.md), [`docs/mqtt-udp.md`](docs/mqtt-udp.md), [`docs/blufi.md`](docs/blufi.md)

## License & Attribution

Released under the [MIT License](LICENSE).

Originally forked from [78/xiaozhi-esp32](https://github.com/78/xiaozhi-esp32) (Copyright © 2025 Shenzhen Xinzhi Future Technology Co., Ltd. and contributors). Heavily modified and maintained independently as **J.A.R.V.I.S.** at [github.com/amuthesan/jarvis](https://github.com/amuthesan/jarvis).
