/**
 * Target:      ESP32 (esp32_devkitc/esp32/procpu)
 * Framework:   Zephyr RTOS (v4.5.0)
 * Peripherals: BH1750 (0x23), 1602 LCD (0x27), Dual Framework LEDs, Linear-Speed Buzzer (1000-4000 lx)
 */

#include <stdio.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(esp32_zephyr_lux, LOG_LEVEL_INF);

// Devicetree Controllers (GPIO 0-31 and I2C0 on SDA=21, SCL=22)
static const struct device *gpio_dev = DEVICE_DT_GET(DT_NODELABEL(gpio0));
static const struct device *i2c_dev  = DEVICE_DT_GET(DT_NODELABEL(i2c0));

// Indicator LEDs & Buzzer Pins
#define LED_IDF_PIN         25       // LOW in Zephyr build, HIGH in ESP-IDF build
#define LED_ZEPHYR_PIN      26       // HIGH in Zephyr build, LOW in ESP-IDF build
#define BUZZER_PIN          27       // Active buzzer alarm output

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

/* --- Low-Level LCD (PCF8574) Helpers --- */
static int lcd_write_nibble(uint8_t nibble, uint8_t mode)
{
    uint8_t data    = (nibble & 0xF0) | mode | LCD_BACKLIGHT;
    uint8_t en_high = data | LCD_EN;
    uint8_t en_low  = data & ~LCD_EN;
    int ret;

    ret = i2c_write(i2c_dev, &data, 1, LCD_ADDR);
    if (ret != 0) {
        return ret;
    }
    k_busy_wait(20);
    i2c_write(i2c_dev, &en_high, 1, LCD_ADDR);
    k_busy_wait(80);
    i2c_write(i2c_dev, &en_low, 1, LCD_ADDR);
    k_busy_wait(150);
    return 0;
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
        k_msleep(3);
    }
}

static int lcd_init(void)
{
    // Wait 150 ms so the 5V LCD controller finishes power-on reset
    k_msleep(150);

    int ret = lcd_write_nibble(0x30, 0);
    if (ret != 0) {
        return ret;
    }
    k_msleep(5);
    lcd_write_nibble(0x30, 0);
    k_busy_wait(200);
    lcd_write_nibble(0x30, 0);
    k_busy_wait(200);
    lcd_write_nibble(0x20, 0); // Switch to 4-bit mode
    k_msleep(5);

    lcd_cmd(0x28); // 2 lines, 5x8 font
    lcd_cmd(0x0C); // Display ON, cursor OFF
    lcd_cmd(0x06); // Auto-increment cursor
    lcd_cmd(0x01); // Clear display
    return 0;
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
int main(void)
{
    if (!device_is_ready(gpio_dev) || !device_is_ready(i2c_dev)) {
        LOG_ERR("GPIO or I2C controller not ready!");
        return -1;
    }

    // 1. Configure Indicator LEDs & Buzzer (IDF LED = OFF, Zephyr LED = ON)
    gpio_pin_configure(gpio_dev, LED_IDF_PIN, GPIO_OUTPUT_INACTIVE);
    gpio_pin_configure(gpio_dev, LED_ZEPHYR_PIN, GPIO_OUTPUT_ACTIVE);
    gpio_pin_configure(gpio_dev, BUZZER_PIN, GPIO_OUTPUT_INACTIVE);

    // 2. Initialize 1602 LCD on 0x27
    int lcd_ret = lcd_init();
    if (lcd_ret != 0) {
        LOG_ERR("1602 LCD failed to respond at 0x%02X (err=%d)", LCD_ADDR, lcd_ret);
    } else {
        LOG_INF("1602 LCD initialized at 0x%02X", LCD_ADDR);
        lcd_set_cursor(0, 0);
        lcd_print("ESP32 Zephyr");
    }

    // 3. Wake up BH1750 & Start Continuous High-Res Mode
    uint8_t cmd_on = BH1750_POWER_ON;
    uint8_t cmd_mode = BH1750_CONT_HIRES;
    if (i2c_write(i2c_dev, &cmd_on, 1, BH1750_ADDR) != 0 ||
        i2c_write(i2c_dev, &cmd_mode, 1, BH1750_ADDR) != 0) {
        LOG_ERR("BH1750 did not respond at 0x%02X", BH1750_ADDR);
        if (lcd_ret == 0) {
            lcd_set_cursor(0, 1);
            lcd_print("BH1750 Not Found");
        }
    }

    k_msleep(180);

    uint8_t raw[2];
    char val_buf[24];
    char line_buf[17];

    while (1) {
        if (i2c_read(i2c_dev, raw, 2, BH1750_ADDR) == 0) {
            uint16_t raw_val = ((uint16_t)raw[0] << 8) | raw[1];
            float lux = raw_val / 1.2f;

            if (lcd_ret == 0) {
                snprintf(val_buf, sizeof(val_buf), "Lux: %.1f lx", (double)lux);
                snprintf(line_buf, sizeof(line_buf), "%-16.16s", val_buf);
                lcd_set_cursor(0, 1);
                lcd_print(line_buf);
            }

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

                LOG_WRN("[Zephyr] Lux: %.1f lx | Speed: %.1f Hz (%u ms)",
                        (double)lux, (double)rate_hz, cycle_ms);

                gpio_pin_set(gpio_dev, BUZZER_PIN, 1);
                k_msleep(on_ms);
                gpio_pin_set(gpio_dev, BUZZER_PIN, 0);
                k_msleep(off_ms);
            } else {
                LOG_INF("[ESP32 Zephyr] Lux: %.1f lx", (double)lux);
                gpio_pin_set(gpio_dev, BUZZER_PIN, 0);
                k_msleep(500);
            }
        } else {
            gpio_pin_set(gpio_dev, BUZZER_PIN, 0);
            LOG_WRN("Waiting for BH1750...");
            k_msleep(500);
        }
    }

    return 0;
}
