#pragma once

#include <cstdint>
#include <driver/i2c_master.h>
#include <esp_err.h>

class Aht20 {
public:
    static constexpr uint8_t DEFAULT_I2C_ADDR = 0x38;

    Aht20(i2c_master_bus_handle_t bus_handle, uint8_t dev_addr = DEFAULT_I2C_ADDR);
    ~Aht20();

    bool Init();
    bool Read(float& temperature, float& humidity);
    bool IsAvailable() const { return initialized_; }

private:
    i2c_master_bus_handle_t bus_handle_ = nullptr;
    i2c_master_dev_handle_t dev_handle_ = nullptr;
    uint8_t dev_addr_ = DEFAULT_I2C_ADDR;
    bool initialized_ = false;

    esp_err_t ReadStatus(uint8_t& status);
    esp_err_t TriggerMeasurement();
    esp_err_t ReadRawData(uint8_t* buffer, size_t len);
};
