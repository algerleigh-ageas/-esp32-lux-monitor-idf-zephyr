/**
 * Target:      ESP32 (esp32)
 * Framework:   ESP-IDF (v6.1)
 * Peripherals: BH1750 (0x23), 1602 LCD (0x27), Dual Framework LEDs, Linear-Speed Buzzer (1000-4000 lx)
 */

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "esp_rom_sys.h"

static const char *TAG = "ESP32_IDF_LUX";

// Shared I2C Pins (Standard ESP32)
#define I2C_SDA_PIN         GPIO_NUM_21
#define I2C_SCL_PIN         GPIO_NUM_22
#define I2C_FREQ_HZ         20000    // 20 kHz prevents 3.3V->5V LCD bit errors

// Indicator LEDs & Buzzer Pins
#define LED_IDF_PIN         GPIO_NUM_25  // HIGH in ESP-IDF build, LOW in Zephyr build
#define LED_ZEPHYR_PIN      GPIO_NUM_26  // LOW in ESP-IDF build, HIGH in Zephyr build
#define BUZZER_PIN          GPIO_NUM_27  // Active buzzer alarm output

// Linear Beep Speed Thresholds (2.0 Hz at 1000 lx -> 12.0 Hz at 4000+ lx)
#define LUX_MIN_THRESHOLD   1000.0f  // Buzzer starts beeping at 1000 lx
#define LUX_MAX_THRESHOLD   4000.0f  // Maximum beep speed reached at 4000 lx
#define BUZZ_MIN_HZ         2.0f     // 2.0 beeps/sec at 1000 lx (500 ms cycle)
#define BUZZ_MAX_HZ         12.0f    // 12.0 beeps/sec at 4000 lx (83 ms cycle)

// Device I2C Addresses
#define BH1750_ADDR         0x23     // Change to 0x5C if ADDR pin is tied to 3.3V
#define LCD_ADDR            0x27     // Change to 0x3F if your backpack uses 0x3F

// BH1750 Opcodes
#define BH1750_POWER_ON     0x01
#define BH1750_CONT_HIRES   0x10

// PCF8574 -> HD44780 Bit Mapping
#define LCD_RS              0x01
#define LCD_EN              0x04
#define LCD_BACKLIGHT       0x08

static i2c_master_dev_handle_t bh1750_handle;
static i2c_master_dev_handle_t lcd_handle;

/* --- Low-Level LCD (PCF8574) Helpers --- */
static void lcd_write_nibble(uint8_t nibble, uint8_t mode)
{
    uint8_t data    = (nibble & 0xF0) | mode | LCD_BACKLIGHT;
    uint8_t en_high = data | LCD_EN;
    uint8_t en_low  = data & ~LCD_EN;

    // Set data lines first, then pulse Enable cleanly
    i2c_master_transmit(lcd_handle, &data, 1, 100);
    esp_rom_delay_us(10);
    i2c_master_transmit(lcd_handle, &en_high, 1, 100);
    esp_rom_delay_us(50);
    i2c_master_transmit(lcd_handle, &en_low, 1, 100);
    esp_rom_delay_us(100);
}

static void lcd_send_byte(uint8_t val, uint8_t mode)
{
    lcd_write_nibble(val & 0xF0, mode);
    lcd_write_nibble((val << 4) & 0xF0, mode);
}

static void lcd_cmd(uint8_t cmd)
{
    lcd_send_byte(cmd, 0);
    if (cmd == 0x01 || cmd == 0x02) {
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}

static void lcd_init(void)
{
    vTaskDelay(pdMS_TO_TICKS(50)); // Wait for LCD power-up
    lcd_write_nibble(0x30, 0);
    vTaskDelay(pdMS_TO_TICKS(5));
    lcd_write_nibble(0x30, 0);
    esp_rom_delay_us(150);
    lcd_write_nibble(0x30, 0);
    esp_rom_delay_us(150);
    lcd_write_nibble(0x20, 0);     // Switch to 4-bit mode
    vTaskDelay(pdMS_TO_TICKS(5));

    lcd_cmd(0x28); // 2 lines, 5x8 font
    lcd_cmd(0x0C); // Display ON, cursor OFF
    lcd_cmd(0x06); // Auto-increment cursor
    lcd_cmd(0x01); // Clear display
}

static void lcd_set_cursor(uint8_t col, uint8_t row)
{
    uint8_t row_offsets[] = { 0x00, 0x40 };
    lcd_cmd(0x80 | (col + row_offsets[row]));
}

static void lcd_print(const char *str)
{
    while (*str) {
        lcd_send_byte((uint8_t)(*str++), LCD_RS);
    }
}

/* --- Main Application --- */
void app_main(void)
{
    // 1. Configure Framework Indicator LEDs & Buzzer (IDF LED = ON, Zephyr LED = OFF)
    gpio_reset_pin(LED_IDF_PIN);
    gpio_reset_pin(LED_ZEPHYR_PIN);
    gpio_reset_pin(BUZZER_PIN);

    gpio_set_direction(LED_IDF_PIN, GPIO_MODE_OUTPUT);
    gpio_set_direction(LED_ZEPHYR_PIN, GPIO_MODE_OUTPUT);
    gpio_set_direction(BUZZER_PIN, GPIO_MODE_OUTPUT);

    gpio_set_level(LED_IDF_PIN, 1);
    gpio_set_level(LED_ZEPHYR_PIN, 0);
    gpio_set_level(BUZZER_PIN, 0);

    // 2. Reset & Initialize Shared I2C Master Bus
    gpio_reset_pin(I2C_SDA_PIN);
    gpio_reset_pin(I2C_SCL_PIN);

    i2c_master_bus_config_t bus_cfg = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = I2C_NUM_0,
        .scl_io_num = I2C_SCL_PIN,
        .sda_io_num = I2C_SDA_PIN,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus_handle;
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &bus_handle));

    // 3. Scan the I2C bus to verify connected devices
    ESP_LOGI(TAG, "Scanning I2C bus on SDA=%d, SCL=%d...", I2C_SDA_PIN, I2C_SCL_PIN);
    for (uint8_t addr = 0x03; addr <= 0x77; addr++) {
        if (i2c_master_probe(bus_handle, addr, 50) == ESP_OK) {
            ESP_LOGI(TAG, "Found I2C device at address: 0x%02X", addr);
        }
    }

    // 4. Attach BH1750 and 1602 LCD to Bus
    i2c_device_config_t bh1750_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = BH1750_ADDR,
        .scl_speed_hz = I2C_FREQ_HZ,
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus_handle, &bh1750_cfg, &bh1750_handle));

    i2c_device_config_t lcd_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = LCD_ADDR,
        .scl_speed_hz = I2C_FREQ_HZ,
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus_handle, &lcd_cfg, &lcd_handle));

    // 5. Initialize LCD and identify ESP-IDF firmware on Row 0
    lcd_init();
    lcd_set_cursor(0, 0);
    lcd_print("ESP32 IDF");

    // 6. Wake up BH1750 & Start Continuous High-Res Mode
    uint8_t cmd_on = BH1750_POWER_ON;
    uint8_t cmd_mode = BH1750_CONT_HIRES;
    if (i2c_master_transmit(bh1750_handle, &cmd_on, 1, 100) != ESP_OK ||
        i2c_master_transmit(bh1750_handle, &cmd_mode, 1, 100) != ESP_OK) {
        ESP_LOGE(TAG, "BH1750 did not respond at 0x%02X", BH1750_ADDR);
        lcd_set_cursor(0, 1);
        lcd_print("BH1750 Not Found");
    }

    vTaskDelay(pdMS_TO_TICKS(180)); // First high-res measurement takes ~120-180ms

    uint8_t raw[2];
    char val_buf[24];
    char line_buf[17];

    while (1) {
        if (i2c_master_receive(bh1750_handle, raw, 2, 100) == ESP_OK) {
            uint16_t raw_val = ((uint16_t)raw[0] << 8) | raw[1];
            float lux = raw_val / 1.2f;

            snprintf(val_buf, sizeof(val_buf), "Lux: %.1f lx", lux);
            snprintf(line_buf, sizeof(line_buf), "%-16.16s", val_buf);
            lcd_set_cursor(0, 1);
            lcd_print(line_buf);

            if (lux >= LUX_MIN_THRESHOLD) {
                // Clamp at 4000 lux and compute normalized ratio (0.0 -> 1.0)
                float clamped_lux = (lux > LUX_MAX_THRESHOLD) ? LUX_MAX_THRESHOLD : lux;
                float ratio = (clamped_lux - LUX_MIN_THRESHOLD) /
                              (LUX_MAX_THRESHOLD - LUX_MIN_THRESHOLD);

                // Linearly scale beep frequency (Hz), then convert to cycle period (ms)
                float rate_hz = BUZZ_MIN_HZ + (ratio * (BUZZ_MAX_HZ - BUZZ_MIN_HZ));
                uint32_t cycle_ms = (uint32_t)(1000.0f / rate_hz);
                uint32_t on_ms = (cycle_ms / 2 > 100) ? 100 : (cycle_ms / 2);
                uint32_t off_ms = cycle_ms - on_ms;

                ESP_LOGW(TAG, "[IDF] Lux: %.1f lx | Speed: %.1f Hz (%lu ms)",
                         lux, rate_hz, (unsigned long)cycle_ms);

                gpio_set_level(BUZZER_PIN, 1);
                vTaskDelay(pdMS_TO_TICKS(on_ms));
                gpio_set_level(BUZZER_PIN, 0);
                vTaskDelay(pdMS_TO_TICKS(off_ms));
            } else {
                ESP_LOGI(TAG, "[ESP32 IDF] Lux: %.1f lx", lux);
                gpio_set_level(BUZZER_PIN, 0);
                vTaskDelay(pdMS_TO_TICKS(500));
            }
        } else {
            gpio_set_level(BUZZER_PIN, 0);
            ESP_LOGW(TAG, "Waiting for BH1750...");
            vTaskDelay(pdMS_TO_TICKS(500));
        }
    }
}
