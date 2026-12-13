#include "wifi_board.h"
#include "codecs/es8311_audio_codec.h"
#include "display/lcd_display.h"
#include "esp_lcd_ili9341.h"
#include "application.h"
#include "button.h"
#include "led/single_led.h"
#include "config.h"
#include "mcp_server.h"
#include "jarvis_lcd_display.h"
#include "adc_battery_monitor.h"
#include "power_save_timer.h"
#include "aht20.h"
#include "bmp280.h"
#include "settings.h"
#include "assets/lang_config.h"

#include <cmath>
#include <esp_log.h>
#include <algorithm>

#include <esp_lcd_panel_vendor.h>
#include <driver/i2c_master.h>
#include <driver/spi_common.h>
#include <esp_lcd_touch_ft5x06.h>
#include <esp_lvgl_port.h>
#include <lvgl.h>

#define TAG "HosyondEs3c28pBoard"

// ILI9341 厂家自定义初始化序列
static const ili9341_lcd_init_cmd_t vendor_specific_init[] = {
    {0xCF, (uint8_t []){0x00, 0xC1, 0x30}, 3, 0},
    {0xED, (uint8_t []){0x64, 0x03, 0x12, 0x81}, 4, 0},
    {0xE8, (uint8_t []){0x85, 0x00, 0x78}, 3, 0},
    {0xCB, (uint8_t []){0x39, 0x2C, 0x00, 0x34, 0x02}, 5, 0},
    {0xF7, (uint8_t []){0x20}, 1, 0},
    {0xEA, (uint8_t []){0x00, 0x00}, 2, 0},
    {0xC0, (uint8_t []){0x13}, 1, 0},
    {0xC1, (uint8_t []){0x13}, 1, 0},
    {0xC5, (uint8_t []){0x22, 0x35}, 2, 0},
    {0xC7, (uint8_t []){0xBD}, 1, 0},
    {0, (uint8_t []){0}, 0x11, 0},
    {0x36, (uint8_t []){0x08}, 1, 0},
    {0xB6, (uint8_t []){0x0A, 0xA2}, 2, 0},
    {0x3A, (uint8_t []){0x55}, 1, 0},
    {0xF6, (uint8_t []){0x01, 0x30}, 2, 0},
    {0xB1, (uint8_t []){0x00, 0x1B}, 2, 0},
    {0xF2, (uint8_t []){0x00}, 1, 0},
    {0x26, (uint8_t []){0x01}, 1, 0},
    {0xE0, (uint8_t []){0x0F, 0x35, 0x31, 0x0B, 0x0E, 0x06, 0x49, 0xA7, 0x33, 0x07, 0x0F, 0x03, 0x0C, 0x0A, 0x00}, 15, 0},
    {0xE1, (uint8_t []){0x00, 0x0A, 0x0F, 0x04, 0x11, 0x08, 0x36, 0x58, 0x4D, 0x07, 0x10, 0x0C, 0x32, 0x34, 0x0F}, 15, 0},
    {0, (uint8_t []){0}, 0x11, 0},
    {0, (uint8_t []){0}, 0x29, 0},
};

class HosyondEs3c28pBoard : public WifiBoard {
private:
    i2c_master_bus_handle_t codec_i2c_bus_;
    Button boot_button_;
    LcdDisplay* display_ = nullptr;
    esp_lcd_touch_handle_t touch_handle_ = nullptr;
    AdcBatteryMonitor* battery_monitor_ = nullptr;
    PowerSaveTimer* power_save_timer_ = nullptr;
    Aht20* aht20_ = nullptr;
    Bmp280* bmp280_ = nullptr;
    i2c_master_bus_handle_t sensor_i2c_bus_ = nullptr;

    // Environmental sensor cached metrics
    float cached_temp_ = 0.0f;
    float raw_temp_ = 0.0f;
    float temp_offset_ = 0.0f;
    float cached_hum_ = 0.0f;
    float cached_pressure_ = 0.0f;
    float cached_altitude_ = 0.0f;
    bool env_sensor_ready_ = false;

    void InitializeI2c() {
        i2c_master_bus_config_t i2c_bus_cfg = {
            .i2c_port = I2C_NUM_0,
            .sda_io_num = AUDIO_CODEC_I2C_SDA_PIN,
            .scl_io_num = AUDIO_CODEC_I2C_SCL_PIN,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .intr_priority = 0,
            .trans_queue_depth = 0,
            .flags = {
                .enable_internal_pullup = 1,
            },
        };
        ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_bus_cfg, &codec_i2c_bus_));
    }

    void InitializeSpi() {
        spi_bus_config_t buscfg = {};
        buscfg.mosi_io_num = DISPLAY_SPI_MOSI_PIN;
        buscfg.miso_io_num = GPIO_NUM_NC;
        buscfg.sclk_io_num = DISPLAY_SPI_SCK_PIN;
        buscfg.quadwp_io_num = GPIO_NUM_NC;
        buscfg.quadhd_io_num = GPIO_NUM_NC;
        buscfg.max_transfer_sz = DISPLAY_WIDTH * DISPLAY_HEIGHT * sizeof(uint16_t);
        ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO));
    }

    // Audio Power Amp Enable (NS4168), active LOW
    void InitializeAudioPaEnable() {
        gpio_config_t io_conf = {};
        io_conf.pin_bit_mask = (1ULL << AUDIO_PA_ENABLE_PIN);
        io_conf.mode = GPIO_MODE_OUTPUT;
        io_conf.pull_up_en = GPIO_PULLUP_DISABLE;
        io_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
        io_conf.intr_type = GPIO_INTR_DISABLE;
        gpio_config(&io_conf);
        gpio_set_level(AUDIO_PA_ENABLE_PIN, 0);
    }

    void InitializeBatteryMonitor() {
        battery_monitor_ = new AdcBatteryMonitor(
            BATTERY_ADC_UNIT,
            BATTERY_ADC_CHANNEL,
            BATTERY_RESISTOR_UPPER,
            BATTERY_RESISTOR_LOWER,
            GPIO_NUM_NC);
        ESP_LOGI(TAG, "Battery monitor initialized on GPIO %d (ADC1_CH8, 200k/200k divider)", BATTERY_ADC_PIN);
    }

    void InitializeSensors() {
        i2c_master_bus_handle_t bus_for_sensors = codec_i2c_bus_;

#if !SENSOR_I2C_USE_SHARED_BUS
        i2c_master_bus_config_t sensor_bus_cfg = {
            .i2c_port = I2C_NUM_1,
            .sda_io_num = SENSOR_I2C_SDA_PIN,
            .scl_io_num = SENSOR_I2C_SCL_PIN,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .intr_priority = 0,
            .trans_queue_depth = 0,
            .flags = {
                .enable_internal_pullup = 1,
            },
        };
        if (i2c_new_master_bus(&sensor_bus_cfg, &sensor_i2c_bus_) == ESP_OK) {
            bus_for_sensors = sensor_i2c_bus_;
            ESP_LOGI(TAG, "Dedicated sensor I2C bus created on IO%d (SDA) and IO%d (SCL)",
                     SENSOR_I2C_SDA_PIN, SENSOR_I2C_SCL_PIN);
        } else {
            ESP_LOGW(TAG, "Failed to create dedicated sensor I2C bus, using shared I2C bus");
        }
#endif


        // Scan I2C devices on sensor bus
        ESP_LOGI(TAG, "Scanning sensor I2C bus...");
        for (uint8_t a = 0x08; a <= 0x77; ++a) {
            if (i2c_master_probe(bus_for_sensors, a, 50) == ESP_OK) {
                ESP_LOGI(TAG, " -> Found I2C device at 0x%02X", a);
            }
        }

        // 1. Probe & initialize BMP280 (barometric pressure & temperature)
        bmp280_ = new Bmp280(bus_for_sensors);
        if (bmp280_->Init()) {
            float temp = 0.0f, press = 0.0f, alt = 0.0f;
            if (bmp280_->Read(temp, press, alt)) {
                ESP_LOGI(TAG, "BMP280 detected & ready: Temp=%.1f C, Pressure=%.1f hPa, Altitude=%.1f m",
                         temp, press, alt);
            }
        } else {
            delete bmp280_;
            bmp280_ = nullptr;
        }

        // 2. Probe & initialize AHT20 (humidity & temperature)
        if (bus_for_sensors == codec_i2c_bus_ && touch_handle_ != nullptr) {
            ESP_LOGW(TAG, "Note: FT6336 touch is active at 0x38 on shared bus. If connecting AHT20, use Port P4 to avoid address clash.");
        }
        aht20_ = new Aht20(bus_for_sensors);
        if (aht20_->Init()) {
            float temp = 0.0f, hum = 0.0f;
            if (aht20_->Read(temp, hum)) {
                ESP_LOGI(TAG, "AHT20 detected & ready: Temp=%.1f C, Humidity=%.1f %%", temp, hum);
            }
        } else {
            delete aht20_;
            aht20_ = nullptr;
        }

        // Load saved temperature calibration offset from persistent NVS
        Settings sensor_settings("sensor", true);
        int32_t offset_centi = sensor_settings.GetInt("temp_offset", 0);
        temp_offset_ = offset_centi / 100.0f;
        ESP_LOGI(TAG, "Loaded temperature calibration offset from NVS: %+.2f C", temp_offset_);

        // 3. Start background periodic sensor reader if any sensor is available
        if ((aht20_ && aht20_->IsAvailable()) || (bmp280_ && bmp280_->IsAvailable())) {
            float t = 0.0f, h = 0.0f, p = 0.0f, a = 0.0f;
            if (aht20_ && aht20_->IsAvailable() && aht20_->Read(t, h)) {
                raw_temp_ = t;
                cached_temp_ = raw_temp_ + temp_offset_;
                cached_hum_ = h;
                env_sensor_ready_ = true;
            }
            if (bmp280_ && bmp280_->IsAvailable() && bmp280_->Read(t, p, a)) {
                cached_pressure_ = p;
                cached_altitude_ = a;
                if (!env_sensor_ready_) {
                    raw_temp_ = t;
                    cached_temp_ = raw_temp_ + temp_offset_;
                    env_sensor_ready_ = true;
                }
            }

            xTaskCreate([](void* arg) {
                auto self = static_cast<HosyondEs3c28pBoard*>(arg);
                while (true) {
                    vTaskDelay(pdMS_TO_TICKS(3000));
                    float t = 0.0f, h = 0.0f, p = 0.0f, a = 0.0f;
                    bool ok = false;
                    if (self->aht20_ && self->aht20_->IsAvailable()) {
                        if (self->aht20_->Read(t, h)) {
                            self->raw_temp_ = t;
                            self->cached_temp_ = self->raw_temp_ + self->temp_offset_;
                            self->cached_hum_ = h;
                            ok = true;
                        }
                    }
                    if (self->bmp280_ && self->bmp280_->IsAvailable()) {
                        if (self->bmp280_->Read(t, p, a)) {
                            self->cached_pressure_ = p;
                            self->cached_altitude_ = a;
                            if (!ok) {
                                self->raw_temp_ = t;
                                self->cached_temp_ = self->raw_temp_ + self->temp_offset_;
                                ok = true;
                            }
                        }
                    }
                    if (ok) {
                        self->env_sensor_ready_ = true;
                    }
                }
            }, "sensor_reader", 3072, this, 1, nullptr);
            ESP_LOGI(TAG, "Environmental sensor background reader started (3s interval)");
        }
    }

    void InitializePowerSaveTimer() {
        // cpu_max_freq = -1 keeps CPU frequency and wake word engine running during backlight dim
        power_save_timer_ = new PowerSaveTimer(-1, BACKLIGHT_IDLE_TIMEOUT_SECS);
        power_save_timer_->OnEnterSleepMode([this]() {
            ESP_LOGI(TAG, "Inactivity timeout (%ds): dimming LCD backlight to %d%%",
                     BACKLIGHT_IDLE_TIMEOUT_SECS, BACKLIGHT_DIM_BRIGHTNESS);
            GetBacklight()->SetBrightness(BACKLIGHT_DIM_BRIGHTNESS);
        });
        power_save_timer_->OnExitSleepMode([this]() {
            ESP_LOGI(TAG, "Activity detected: restoring LCD backlight to %d%%", BACKLIGHT_ACTIVE_BRIGHTNESS);
            GetBacklight()->SetBrightness(BACKLIGHT_ACTIVE_BRIGHTNESS);
        });
        power_save_timer_->SetEnabled(true);
        ESP_LOGI(TAG, "Power save timer enabled (%d seconds inactivity dim timeout)", BACKLIGHT_IDLE_TIMEOUT_SECS);
    }

    void InitializeButtons() {
        boot_button_.OnClick([this]() {
            if (power_save_timer_) {
                power_save_timer_->WakeUp();
            }
            auto& app = Application::GetInstance();
            if (app.GetDeviceState() == kDeviceStateStarting) {
                EnterWifiConfigMode();
                return;
            }
            app.ToggleChatState();
        });
        boot_button_.OnPressDown([this]() {
            if (power_save_timer_) {
                power_save_timer_->WakeUp();
            }
        });
    }

    void InitializeIli9341Display() {
        esp_lcd_panel_io_handle_t panel_io = nullptr;
        esp_lcd_panel_handle_t panel = nullptr;

        ESP_LOGD(TAG, "Install panel IO");
        esp_lcd_panel_io_spi_config_t io_config = {};
        io_config.cs_gpio_num = DISPLAY_SPI_CS_PIN;
        io_config.dc_gpio_num = DISPLAY_DC_PIN;
        io_config.spi_mode = 0;
        io_config.pclk_hz = 40 * 1000 * 1000;
        io_config.trans_queue_depth = 10;
        io_config.lcd_cmd_bits = 8;
        io_config.lcd_param_bits = 8;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(SPI2_HOST, &io_config, &panel_io));

        ESP_LOGD(TAG, "Install LCD driver");
        const ili9341_vendor_config_t vendor_config = {
            .init_cmds = &vendor_specific_init[0],
            .init_cmds_size = sizeof(vendor_specific_init) / sizeof(ili9341_lcd_init_cmd_t),
        };

        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = GPIO_NUM_NC;
        panel_config.flags.reset_active_high = 1;
        panel_config.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
        panel_config.bits_per_pixel = 16;
        panel_config.vendor_config = (void *)&vendor_config;
        ESP_ERROR_CHECK(esp_lcd_new_panel_ili9341(panel_io, &panel_config, &panel));

        esp_lcd_panel_reset(panel);
        esp_lcd_panel_init(panel);
        esp_lcd_panel_invert_color(panel, true);
        esp_lcd_panel_swap_xy(panel, DISPLAY_SWAP_XY);
        esp_lcd_panel_mirror(panel, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y);
        esp_lcd_panel_disp_on_off(panel, true);

        display_ = new JarvisLcdDisplay(panel_io, panel,
            DISPLAY_WIDTH, DISPLAY_HEIGHT, DISPLAY_OFFSET_X, DISPLAY_OFFSET_Y,
            DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y, DISPLAY_SWAP_XY);
    }

    void InitializeTouch() {
        esp_lcd_touch_config_t tp_cfg = {
            .x_max = DISPLAY_HEIGHT,
            .y_max = DISPLAY_WIDTH,
            .rst_gpio_num = TOUCH_RST_PIN,
            .int_gpio_num = TOUCH_INT_PIN,
            .levels = {
                .reset = 0,
                .interrupt = 0,
            },
            .flags = {
                .swap_xy = 1,
                .mirror_x = 1,
                .mirror_y = 0,
            },
        };
        esp_lcd_panel_io_handle_t tp_io_handle = NULL;
        esp_lcd_panel_io_i2c_config_t tp_io_config = {
            .dev_addr = ESP_LCD_TOUCH_IO_I2C_FT5x06_ADDRESS,
            .control_phase_bytes = 1,
            .dc_bit_offset = 0,
            .lcd_cmd_bits = 8,
            .flags = {
                .disable_control_phase = 1,
            }
        };
        tp_io_config.scl_speed_hz = 400000;

        if (esp_lcd_new_panel_io_i2c(codec_i2c_bus_, &tp_io_config, &tp_io_handle) != ESP_OK) {
            ESP_LOGW(TAG, "Failed to create touch panel IO (continuing without touch for ES3N28P)");
            return;
        }

        if (esp_lcd_touch_new_i2c_ft5x06(tp_io_handle, &tp_cfg, &touch_handle_) != ESP_OK || touch_handle_ == nullptr) {
            ESP_LOGW(TAG, "FT6336 touch controller not detected (running as non-touch ES3N28P)");
            esp_lcd_panel_io_del(tp_io_handle);
            return;
        }

        const lvgl_port_touch_cfg_t touch_cfg = {
            .disp = lv_display_get_default(),
            .handle = touch_handle_,
        };

        if (touch_cfg.disp) {
            auto indev = lvgl_port_add_touch(&touch_cfg);
            if (indev != nullptr) {
                lv_indev_add_event_cb(indev, [](lv_event_t* e) {
                    auto self = static_cast<HosyondEs3c28pBoard*>(lv_event_get_user_data(e));
                    if (self && self->power_save_timer_) {
                        self->power_save_timer_->WakeUp();
                    }
                }, LV_EVENT_PRESSED, this);
            }
            ESP_LOGI(TAG, "FT6336 Touch driver registered with LVGL and power save wakeup callback");
        } else {
            ESP_LOGW(TAG, "LVGL display not ready for touch input registration");
        }
    }

    void InitializeTools() {
        auto& mcp_server = McpServer::GetInstance();

        mcp_server.AddTool("self.environment.get_sensor_data",
            "Read current calibrated temperature, relative humidity, barometric pressure, and altitude from connected AHT20 and BMP280 environmental sensors.\n"
            "Use this tool whenever the user asks about room temperature, humidity, atmospheric pressure, altitude, or environmental weather conditions.",
            PropertyList(),
            [this](const PropertyList& properties) -> ReturnValue {
                ESP_LOGI(TAG, "MCP tool called: self.environment.get_sensor_data");
                cJSON* root = cJSON_CreateObject();
                bool any_data = false;

                if (env_sensor_ready_) {
                    cJSON_AddNumberToObject(root, "temperature_c", roundf(cached_temp_ * 10.0f) / 10.0f);
                    cJSON_AddNumberToObject(root, "raw_sensor_temperature_c", roundf(raw_temp_ * 10.0f) / 10.0f);
                    cJSON_AddNumberToObject(root, "calibration_offset_c", roundf(temp_offset_ * 10.0f) / 10.0f);
                    if (cached_hum_ > 0.0f) {
                        cJSON_AddNumberToObject(root, "humidity_percent", roundf(cached_hum_ * 10.0f) / 10.0f);
                    }
                    if (cached_pressure_ > 0.0f) {
                        cJSON_AddNumberToObject(root, "pressure_hpa", roundf(cached_pressure_ * 10.0f) / 10.0f);
                        cJSON_AddNumberToObject(root, "altitude_m", roundf(cached_altitude_ * 10.0f) / 10.0f);
                    }
                    any_data = true;
                }

                if (!any_data) {
                    cJSON_AddStringToObject(root, "status", "no_sensors_detected");
                    cJSON_AddStringToObject(root, "message", "Neither AHT20 nor BMP280 sensors are currently detected on the I2C bus.");
                } else {
                    cJSON_AddStringToObject(root, "status", "ok");
                    cJSON_AddStringToObject(root, "calibration_hint", "To calibrate, the user can say what the actual room temperature is (e.g. 'the temperature is 24 degrees'), which calls self.environment.calibrate_temperature.");
                }

                char* str = cJSON_PrintUnformatted(root);
                std::string result(str);
                cJSON_free(str);
                cJSON_Delete(root);
                return result;
            });

        mcp_server.AddTool("self.environment.calibrate_temperature",
            "Calibrate the temperature sensor to match a reference ambient temperature.\n"
            "Use this tool whenever the user states the actual room temperature or asks to calibrate the temperature "
            "(e.g., 'the temperature is 24 degrees', 'calibrate temperature to 25 C', 'room temp is 23.5').\n"
            "The system computes the offset from raw sensor reading, saves it to persistent NVS, and updates the display immediately.",
            PropertyList({
                Property("temperature", kPropertyTypeString, "Target reference temperature in degrees Celsius, e.g. '24.5' or '25'")
            }),
            [this](const PropertyList& properties) -> ReturnValue {
                std::string temp_str = properties["temperature"].value<std::string>();
                ESP_LOGI(TAG, "MCP tool called: self.environment.calibrate_temperature temp=%s", temp_str.c_str());
                float ref_temp = 0.0f;
                try {
                    ref_temp = std::stof(temp_str);
                } catch (...) {
                    return "Failed to parse temperature value: " + temp_str;
                }
                if (ref_temp < -40.0f || ref_temp > 85.0f) {
                    return "Temperature value out of reasonable range (-40C to 85C): " + temp_str;
                }
                if (CalibrateTemperature(ref_temp)) {
                    char msg[128];
                    snprintf(msg, sizeof(msg), "Temperature calibrated to %.1f C (offset: %+.2f C saved to persistent NVS). On-screen display updated.",
                             ref_temp, temp_offset_);
                    if (display_) {
                        char hud_msg[32];
                        snprintf(hud_msg, sizeof(hud_msg), "CALIB: %.1f°C", ref_temp);
                        display_->ShowNotification(hud_msg, 3500);
                    }
                    return std::string(msg);
                }
                return "Failed to calibrate: sensor not available or reading failed";
            });

        mcp_server.AddTool("self.screen.set_visual_style",
            "Change the live AI visual animation style on the LCD screen. Supported styles: 'halo' (SG Halo plasma ring), 'vortex' (3D tilted Plasma Vortex), 'wave' (Sonic Wave ribbons), 'orb' (A LAB Pulse).",
            PropertyList({
                Property("style", kPropertyTypeString, "halo")
            }),
            [this](const PropertyList& properties) -> ReturnValue {
                std::string style = properties["style"].value<std::string>();
                ESP_LOGI(TAG, "MCP tool called: self.screen.set_visual_style style=%s", style.c_str());
                if (display_) {
                    display_->SetVisualStyle(style);
                    return "LCD visual style changed to '" + display_->GetVisualStyle() + "'";
                }
                return "Display not available";
            });
    }

public:
    HosyondEs3c28pBoard() : boot_button_(BOOT_BUTTON_GPIO) {
        InitializeI2c();
        InitializeBatteryMonitor();
        InitializeSpi();
        InitializeAudioPaEnable();
        InitializeIli9341Display();
        InitializeTouch();
        InitializeSensors();
        InitializeButtons();
        InitializePowerSaveTimer();
        InitializeTools();
        GetBacklight()->SetBrightness(BACKLIGHT_ACTIVE_BRIGHTNESS);
    }

    void CheckVoiceCalibration(const std::string& raw_text) {
        std::string text = raw_text;
        std::transform(text.begin(), text.end(), text.begin(), ::tolower);
        bool has_calib = (text.find("calibrat") != std::string::npos ||
                          text.find("temperature is") != std::string::npos ||
                          text.find("temp is") != std::string::npos ||
                          text.find("room temp") != std::string::npos ||
                          text.find("set temp") != std::string::npos ||
                          text.find("actual temp") != std::string::npos ||
                          text.find("degrees") != std::string::npos ||
                          text.find("degree") != std::string::npos ||
                          text.find("温度是") != std::string::npos ||
                          text.find("校准温度") != std::string::npos);

        if (has_calib) {
            const char* p = text.c_str();
            while (*p) {
                if ((*p >= '0' && *p <= '9') || (*p == '-' && *(p+1) >= '0' && *(p+1) <= '9')) {
                    char* end = nullptr;
                    float val = strtof(p, &end);
                    if (end != p && val >= -30.0f && val <= 70.0f) {
                        ESP_LOGI(TAG, "Voice text triggered temperature calibration: %.1f C", val);
                        if (CalibrateTemperature(val)) {
                            if (display_) {
                                char hud_msg[32];
                                snprintf(hud_msg, sizeof(hud_msg), "CALIB: %.1f°C", val);
                                display_->ShowNotification(hud_msg, 3500);
                            }
                        }
                        break;
                    }
                    p = end;
                } else {
                    p++;
                }
            }
        }
    }

    virtual void OnVoiceText(const std::string& text) override {
        if (power_save_timer_) {
            power_save_timer_->WakeUp();
        }
        CheckVoiceCalibration(text);
    }

    virtual bool GetBatteryLevel(int &level, bool& charging, bool& discharging) override {
        if (battery_monitor_ == nullptr) {
            return false;
        }
        charging = battery_monitor_->IsCharging();
        discharging = battery_monitor_->IsDischarging();
        level = battery_monitor_->GetBatteryLevel();
        return true;
    }

    virtual void SetPowerSaveLevel(PowerSaveLevel level) override {
        if (level != PowerSaveLevel::LOW_POWER) {
            if (power_save_timer_) {
                power_save_timer_->WakeUp();
            }
        }
        WifiBoard::SetPowerSaveLevel(level);
    }

    virtual bool GetTemperature(float& esp32temp) override {
        if (env_sensor_ready_) {
            esp32temp = cached_temp_;
            return true;
        }
        return Board::GetTemperature(esp32temp);
    }

    virtual bool GetHumidity(float& humidity) override {
        if (env_sensor_ready_ && cached_hum_ > 0.0f) {
            humidity = cached_hum_;
            return true;
        }
        return false;
    }

    virtual bool GetEnvironment(float& temp, float& hum) override {
        if (env_sensor_ready_) {
            temp = cached_temp_;
            hum = cached_hum_;
            return true;
        }
        return false;
    }

    virtual bool CalibrateTemperature(float reference_temp) override {
        if (raw_temp_ == 0.0f) {
            float t = 0.0f, h = 0.0f;
            if (aht20_ && aht20_->IsAvailable() && aht20_->Read(t, h)) {
                raw_temp_ = t;
            } else if (bmp280_ && bmp280_->IsAvailable()) {
                float p = 0.0f, a = 0.0f;
                if (bmp280_->Read(t, p, a)) {
                    raw_temp_ = t;
                }
            }
        }
        if (raw_temp_ == 0.0f) {
            ESP_LOGE(TAG, "Cannot calibrate: no valid raw temperature reading available");
            return false;
        }

        temp_offset_ = reference_temp - raw_temp_;
        cached_temp_ = reference_temp;
        env_sensor_ready_ = true;

        Settings sensor_settings("sensor", true);
        sensor_settings.SetInt("temp_offset", static_cast<int32_t>(roundf(temp_offset_ * 100.0f)));
        ESP_LOGI(TAG, "Temperature calibrated: target=%.1f C, raw=%.1f C, new offset=%+.2f C (saved to NVS)",
                 reference_temp, raw_temp_, temp_offset_);

        if (display_) {
            display_->UpdateStatusBar(true);
        }
        return true;
    }

    virtual float GetTemperatureOffset() override {
        return temp_offset_;
    }

    virtual AudioCodec* GetAudioCodec() override {
        static Es8311AudioCodec audio_codec(
            codec_i2c_bus_,
            I2C_NUM_0,
            AUDIO_INPUT_SAMPLE_RATE,
            AUDIO_OUTPUT_SAMPLE_RATE,
            AUDIO_I2S_GPIO_MCLK,
            AUDIO_I2S_GPIO_BCLK,
            AUDIO_I2S_GPIO_WS,
            AUDIO_I2S_GPIO_DOUT,
            AUDIO_I2S_GPIO_DIN,
            AUDIO_CODEC_PA_PIN,
            AUDIO_CODEC_ES8311_ADDR,
            true,
            true);
        return &audio_codec;
    }

    virtual Display* GetDisplay() override {
        return display_;
    }

    virtual Backlight* GetBacklight() override {
        static PwmBacklight backlight(DISPLAY_BACKLIGHT_PIN, DISPLAY_BACKLIGHT_OUTPUT_INVERT);
        return &backlight;
    }

    virtual Led* GetLed() override {
        static SingleLed led(BUILTIN_LED_GPIO);
        return &led;
    }
};

DECLARE_BOARD(HosyondEs3c28pBoard);
