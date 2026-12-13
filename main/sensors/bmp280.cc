#include "bmp280.h"
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <cmath>

#define TAG "BMP280"

#define BMP280_REG_CHIP_ID      0xD0
#define BMP280_REG_RESET        0xE0
#define BMP280_REG_STATUS       0xF3
#define BMP280_REG_CTRL_MEAS    0xF4
#define BMP280_REG_CONFIG       0xF5
#define BMP280_REG_PRESS_MSB    0xF7
#define BMP280_REG_CALIB_START  0x88

#define BMP280_CHIP_ID1         0x58
#define BMP280_CHIP_ID2         0x56
#define BMP280_CHIP_ID3         0x57
#define BME280_CHIP_ID          0x60

Bmp280::Bmp280(i2c_master_bus_handle_t bus_handle, uint8_t dev_addr)
    : bus_handle_(bus_handle), dev_addr_(dev_addr) {
}

Bmp280::~Bmp280() {
    if (dev_handle_) {
        i2c_master_bus_rm_device(dev_handle_);
        dev_handle_ = nullptr;
    }
}

bool Bmp280::Init() {
    if (bus_handle_ == nullptr) {
        ESP_LOGE(TAG, "I2C bus handle is null");
        return false;
    }

    // Auto-detect address if not specified or check low/high
    uint8_t addrs_to_check[2];
    int num_addrs = 0;
    if (dev_addr_ != 0) {
        addrs_to_check[0] = dev_addr_;
        num_addrs = 1;
    } else {
        addrs_to_check[0] = DEFAULT_I2C_ADDR_LOW;  // 0x76
        addrs_to_check[1] = DEFAULT_I2C_ADDR_HIGH; // 0x77
        num_addrs = 2;
    }

    bool detected = false;
    for (int i = 0; i < num_addrs; ++i) {
        uint8_t addr = addrs_to_check[i];
        if (i2c_master_probe(bus_handle_, addr, 50) == ESP_OK) {
            dev_addr_ = addr;
            detected = true;
            break;
        }
    }

    if (!detected) {
        ESP_LOGI(TAG, "BMP280 probe: no device responded at 0x76 or 0x77");
        return false;
    }

    ESP_LOGI(TAG, "BMP280 responded at address 0x%02X", dev_addr_);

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

    // Verify chip ID
    uint8_t chip_id = 0;
    if (ReadRegister(BMP280_REG_CHIP_ID, &chip_id, 1) != ESP_OK) {
        ESP_LOGW(TAG, "Failed to read BMP280 chip ID");
        return false;
    }

    ESP_LOGI(TAG, "BMP280 read chip ID: 0x%02X", chip_id);

    if (chip_id != BMP280_CHIP_ID1 && chip_id != BMP280_CHIP_ID2 && 
        chip_id != BMP280_CHIP_ID3 && chip_id != BME280_CHIP_ID) {
        ESP_LOGW(TAG, "Unexpected BMP280 chip ID: 0x%02X", chip_id);
        return false;
    }

    // Soft reset
    WriteRegister(BMP280_REG_RESET, 0xB6);
    vTaskDelay(pdMS_TO_TICKS(10));

    // Read factory calibration data
    if (!ReadCalibrationData()) {
        ESP_LOGE(TAG, "Failed to read BMP280 calibration data");
        return false;
    }

    // Configure: normal mode, temp oversampling x2, pressure oversampling x16
    // ctrl_meas: osrs_t[7:5]=010 (x2), osrs_p[4:2]=101 (x16), mode[1:0]=11 (normal)
    uint8_t ctrl_meas = (0b010 << 5) | (0b101 << 2) | 0b11;
    WriteRegister(BMP280_REG_CTRL_MEAS, ctrl_meas);

    // config: t_sb[7:5]=001 (62.5ms), filter[4:2]=100 (coeff 16)
    uint8_t config = (0b001 << 5) | (0b100 << 2);
    WriteRegister(BMP280_REG_CONFIG, config);

    initialized_ = true;
    ESP_LOGI(TAG, "BMP280 initialized successfully at 0x%02X (Chip ID: 0x%02X)", dev_addr_, chip_id);
    return true;
}

esp_err_t Bmp280::ReadRegister(uint8_t reg, uint8_t* data, size_t len) {
    if (!dev_handle_) return ESP_ERR_INVALID_STATE;
    return i2c_master_transmit_receive(dev_handle_, &reg, 1, data, len, 50);
}

esp_err_t Bmp280::WriteRegister(uint8_t reg, uint8_t data) {
    if (!dev_handle_) return ESP_ERR_INVALID_STATE;
    uint8_t buf[2] = {reg, data};
    return i2c_master_transmit(dev_handle_, buf, 2, 50);
}

bool Bmp280::ReadCalibrationData() {
    uint8_t calib_buf[24] = {0};
    if (ReadRegister(BMP280_REG_CALIB_START, calib_buf, 24) != ESP_OK) {
        return false;
    }

    calib_.dig_T1 = (uint16_t)(calib_buf[1] << 8) | calib_buf[0];
    calib_.dig_T2 = (int16_t)(calib_buf[3] << 8) | calib_buf[2];
    calib_.dig_T3 = (int16_t)(calib_buf[5] << 8) | calib_buf[4];
    calib_.dig_P1 = (uint16_t)(calib_buf[7] << 8) | calib_buf[6];
    calib_.dig_P2 = (int16_t)(calib_buf[9] << 8) | calib_buf[8];
    calib_.dig_P3 = (int16_t)(calib_buf[11] << 8) | calib_buf[10];
    calib_.dig_P4 = (int16_t)(calib_buf[13] << 8) | calib_buf[12];
    calib_.dig_P5 = (int16_t)(calib_buf[15] << 8) | calib_buf[14];
    calib_.dig_P6 = (int16_t)(calib_buf[17] << 8) | calib_buf[16];
    calib_.dig_P7 = (int16_t)(calib_buf[19] << 8) | calib_buf[18];
    calib_.dig_P8 = (int16_t)(calib_buf[21] << 8) | calib_buf[20];
    calib_.dig_P9 = (int16_t)(calib_buf[23] << 8) | calib_buf[22];

    return true;
}

int32_t Bmp280::CompensateTemperature(int32_t adc_T) {
    int32_t var1 = ((((adc_T >> 3) - ((int32_t)calib_.dig_T1 << 1))) * ((int32_t)calib_.dig_T2)) >> 11;
    int32_t var2 = (((((adc_T >> 4) - ((int32_t)calib_.dig_T1)) *
                      ((adc_T >> 4) - ((int32_t)calib_.dig_T1))) >> 12) *
                    ((int32_t)calib_.dig_T3)) >> 14;
    t_fine_ = var1 + var2;
    int32_t T = (t_fine_ * 5 + 128) >> 8;
    return T; // 0.01 deg C
}

uint32_t Bmp280::CompensatePressure(int32_t adc_P) {
    int64_t var1 = ((int64_t)t_fine_) - 128000;
    int64_t var2 = var1 * var1 * (int64_t)calib_.dig_P6;
    var2 = var2 + ((var1 * (int64_t)calib_.dig_P5) << 17);
    var2 = var2 + (((int64_t)calib_.dig_P4) << 35);
    var1 = ((var1 * var1 * (int64_t)calib_.dig_P3) >> 8) + ((var1 * (int64_t)calib_.dig_P2) << 12);
    var1 = (((((int64_t)1) << 47) + var1)) * ((int64_t)calib_.dig_P1) >> 33;

    if (var1 == 0) {
        return 0; // Avoid divide by zero
    }

    int64_t p = 1048576 - adc_P;
    p = (((p << 31) - var2) * 3125) / var1;
    var1 = (((int64_t)calib_.dig_P9) * (p >> 13) * (p >> 13)) >> 25;
    var2 = (((int64_t)calib_.dig_P8) * p) >> 19;
    p = ((p + var1 + var2) >> 8) + (((int64_t)calib_.dig_P7) << 4);

    return (uint32_t)p; // Q24.8 format (256 counts = 1 Pa)
}

float Bmp280::CalculateAltitude(float pressure_hpa, float sea_level_hpa) {
    if (pressure_hpa <= 0.0f || sea_level_hpa <= 0.0f) {
        return 0.0f;
    }
    return 44330.0f * (1.0f - powf(pressure_hpa / sea_level_hpa, 0.190294957f));
}

bool Bmp280::Read(float& temperature, float& pressure, float& altitude) {
    if (!initialized_) {
        return false;
    }

    uint8_t data[6] = {0};
    if (ReadRegister(BMP280_REG_PRESS_MSB, data, 6) != ESP_OK) {
        ESP_LOGW(TAG, "Failed to read BMP280 data registers");
        return false;
    }

    int32_t adc_P = ((int32_t)data[0] << 12) | ((int32_t)data[1] << 4) | (data[2] >> 4);
    int32_t adc_T = ((int32_t)data[3] << 12) | ((int32_t)data[4] << 4) | (data[5] >> 4);

    int32_t temp_raw = CompensateTemperature(adc_T);
    temperature = (float)temp_raw / 100.0f;

    uint32_t press_raw = CompensatePressure(adc_P);
    if (press_raw == 0) {
        pressure = 0.0f;
        altitude = 0.0f;
        return false;
    }

    pressure = (float)press_raw / 25600.0f; // in hPa (millibars)
    altitude = CalculateAltitude(pressure);

    return true;
}
