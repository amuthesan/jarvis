#pragma once

#include <cstdint>
#include <driver/i2c_master.h>
#include <esp_err.h>

class Bmp280 {
public:
    static constexpr uint8_t DEFAULT_I2C_ADDR_LOW  = 0x76; // SDO -> GND
    static constexpr uint8_t DEFAULT_I2C_ADDR_HIGH = 0x77; // SDO -> VDD

    Bmp280(i2c_master_bus_handle_t bus_handle, uint8_t dev_addr = 0);
    ~Bmp280();

    bool Init();
    bool Read(float& temperature, float& pressure, float& altitude);
    bool IsAvailable() const { return initialized_; }

    static float CalculateAltitude(float pressure_hpa, float sea_level_hpa = 1013.25f);

private:
    struct CalibrationData {
        uint16_t dig_T1;
        int16_t  dig_T2;
        int16_t  dig_T3;
        uint16_t dig_P1;
        int16_t  dig_P2;
        int16_t  dig_P3;
        int16_t  dig_P4;
        int16_t  dig_P5;
        int16_t  dig_P6;
        int16_t  dig_P7;
        int16_t  dig_P8;
        int16_t  dig_P9;
    };

    i2c_master_bus_handle_t bus_handle_ = nullptr;
    i2c_master_dev_handle_t dev_handle_ = nullptr;
    uint8_t dev_addr_ = 0;
    bool initialized_ = false;
    CalibrationData calib_ = {};
    int32_t t_fine_ = 0;

    esp_err_t ReadRegister(uint8_t reg, uint8_t* data, size_t len);
    esp_err_t WriteRegister(uint8_t reg, uint8_t data);
    bool ReadCalibrationData();
    int32_t CompensateTemperature(int32_t adc_T);
    uint32_t CompensatePressure(int32_t adc_P);
};
