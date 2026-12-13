#include "aht20.h"
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#define TAG "AHT20"

Aht20::Aht20(i2c_master_bus_handle_t bus_handle, uint8_t dev_addr)
    : bus_handle_(bus_handle), dev_addr_(dev_addr) {
}

Aht20::~Aht20() {
    if (dev_handle_) {
        i2c_master_bus_rm_device(dev_handle_);
        dev_handle_ = nullptr;
    }
}

bool Aht20::Init() {
    if (bus_handle_ == nullptr) {
        ESP_LOGE(TAG, "I2C bus handle is null");
        return false;
    }

    // Check if device responds on bus
    if (i2c_master_probe(bus_handle_, dev_addr_, 50) != ESP_OK) {
        ESP_LOGD(TAG, "AHT20 not detected at I2C 0x%02X", dev_addr_);
        return false;
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = dev_addr_,
        .scl_speed_hz = 100000,
    };

    esp_err_t err = i2c_master_bus_add_device(bus_handle_, &dev_cfg, &dev_handle_);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to add I2C device (0x%02X): %s", dev_addr_, esp_err_to_name(err));
        return false;
    }

    vTaskDelay(pdMS_TO_TICKS(40)); // Wait for AHT20 power-on ready

    uint8_t status = 0;
    if (ReadStatus(status) != ESP_OK) {
        ESP_LOGW(TAG, "Failed to read AHT20 status byte");
        return false;
    }

    // Check calibration bit (bit 3). If not calibrated, send init command 0xBE
    if ((status & 0x08) == 0) {
        uint8_t init_cmd[3] = {0xBE, 0x08, 0x00};
        err = i2c_master_transmit(dev_handle_, init_cmd, sizeof(init_cmd), 50);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Failed to send AHT20 calibration command");
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }

    initialized_ = true;
    ESP_LOGI(TAG, "AHT20 initialized successfully at 0x%02X", dev_addr_);
    return true;
}

esp_err_t Aht20::ReadStatus(uint8_t& status) {
    if (!dev_handle_) return ESP_ERR_INVALID_STATE;
    uint8_t cmd = 0x71;
    return i2c_master_transmit_receive(dev_handle_, &cmd, 1, &status, 1, 50);
}

esp_err_t Aht20::TriggerMeasurement() {
    if (!dev_handle_) return ESP_ERR_INVALID_STATE;
    uint8_t cmd[3] = {0xAC, 0x33, 0x00};
    return i2c_master_transmit(dev_handle_, cmd, sizeof(cmd), 50);
}

esp_err_t Aht20::ReadRawData(uint8_t* buffer, size_t len) {
    if (!dev_handle_) return ESP_ERR_INVALID_STATE;
    return i2c_master_receive(dev_handle_, buffer, len, 100);
}

bool Aht20::Read(float& temperature, float& humidity) {
    if (!initialized_) {
        return false;
    }

    if (TriggerMeasurement() != ESP_OK) {
        ESP_LOGW(TAG, "Failed to trigger measurement");
        return false;
    }

    vTaskDelay(pdMS_TO_TICKS(80)); // Conversion time ~75-80ms

    uint8_t data[7] = {0};
    if (ReadRawData(data, 6) != ESP_OK) {
        ESP_LOGW(TAG, "Failed to read raw measurement data");
        return false;
    }

    // Check busy bit (bit 7)
    if (data[0] & 0x80) {
        ESP_LOGW(TAG, "AHT20 measurement busy");
        return false;
    }

    uint32_t raw_humidity = ((uint32_t)data[1] << 12) | ((uint32_t)data[2] << 4) | (data[3] >> 4);
    uint32_t raw_temperature = (((uint32_t)data[3] & 0x0F) << 16) | ((uint32_t)data[4] << 8) | data[5];

    humidity = ((float)raw_humidity / 1048576.0f) * 100.0f;
    temperature = (((float)raw_temperature / 1048576.0f) * 200.0f) - 50.0f;

    // Sanity check
    if (humidity < 0.0f) humidity = 0.0f;
    if (humidity > 100.0f) humidity = 100.0f;

    return true;
}
