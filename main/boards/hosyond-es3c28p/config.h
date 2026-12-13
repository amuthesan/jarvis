#ifndef _BOARD_CONFIG_H_
#define _BOARD_CONFIG_H_

#include <driver/gpio.h>

#define AUDIO_INPUT_SAMPLE_RATE  24000
#define AUDIO_OUTPUT_SAMPLE_RATE 24000

#define AUDIO_I2S_GPIO_MCLK GPIO_NUM_4
#define AUDIO_I2S_GPIO_WS   GPIO_NUM_7
#define AUDIO_I2S_GPIO_BCLK GPIO_NUM_5
#define AUDIO_I2S_GPIO_DIN  GPIO_NUM_6
#define AUDIO_I2S_GPIO_DOUT GPIO_NUM_8

#define AUDIO_CODEC_USE_PCA9557
#define AUDIO_CODEC_PA_PIN       GPIO_NUM_NC
#define AUDIO_CODEC_I2C_SCL_PIN  GPIO_NUM_15
#define AUDIO_CODEC_I2C_SDA_PIN  GPIO_NUM_16
#define AUDIO_CODEC_ES8311_ADDR  ES8311_CODEC_DEFAULT_ADDR

// GPIO 1 pulled LOW to enable the onboard NS4168 audio amplifier
#define AUDIO_PA_ENABLE_PIN      GPIO_NUM_1

// WS2812 RGB LED on GPIO 42
#define BUILTIN_LED_GPIO         GPIO_NUM_42

// Boot Button on GPIO 0
#define BOOT_BUTTON_GPIO         GPIO_NUM_0
#define VOLUME_UP_BUTTON_GPIO    GPIO_NUM_NC
#define VOLUME_DOWN_BUTTON_GPIO  GPIO_NUM_NC

// ILI9341V Display (2.8" IPS 320x240)
#define DISPLAY_SPI_SCK_PIN      GPIO_NUM_12
#define DISPLAY_SPI_MOSI_PIN     GPIO_NUM_11
#define DISPLAY_DC_PIN           GPIO_NUM_46
#define DISPLAY_SPI_CS_PIN       GPIO_NUM_10

#define DISPLAY_WIDTH            320
#define DISPLAY_HEIGHT           240
#define DISPLAY_MIRROR_X         false
#define DISPLAY_MIRROR_Y         true
#define DISPLAY_SWAP_XY          true

#define DISPLAY_OFFSET_X         0
#define DISPLAY_OFFSET_Y         0

#define DISPLAY_BACKLIGHT_PIN    GPIO_NUM_45
#define DISPLAY_BACKLIGHT_OUTPUT_INVERT false

// FT6336 Capacitive Touch (ES3C28P)
#define TOUCH_I2C_SCL_PIN        GPIO_NUM_15
#define TOUCH_I2C_SDA_PIN        GPIO_NUM_16
#define TOUCH_INT_PIN            GPIO_NUM_17
#define TOUCH_RST_PIN            GPIO_NUM_18

// Battery Level Monitoring (ADC on IO9, R1=200k, R2=200k)
#define BATTERY_ADC_PIN          GPIO_NUM_9
#define BATTERY_ADC_UNIT         ADC_UNIT_1
#define BATTERY_ADC_CHANNEL      ADC_CHANNEL_8
#define BATTERY_RESISTOR_UPPER   200000.0f
#define BATTERY_RESISTOR_LOWER   200000.0f

// Backlight Dimming Inactivity Timeout Configuration
#define BACKLIGHT_IDLE_TIMEOUT_SECS 20
#define BACKLIGHT_DIM_BRIGHTNESS    15
#define BACKLIGHT_ACTIVE_BRIGHTNESS 100

// External Environmental Sensors (AHT20 & BMP280 combo PCB module)
// Connected to IO2 (SDA) and IO3 (SCL) via dedicated I2C bus
#define SENSOR_I2C_USE_SHARED_BUS   false
#define SENSOR_I2C_SDA_PIN          GPIO_NUM_2
#define SENSOR_I2C_SCL_PIN          GPIO_NUM_3

#endif // _BOARD_CONFIG_H_



