# ESP32 Lux Implementation — ESP-IDF & Zephyr RTOS

Dual-framework (ESP-IDF v6.1 & Zephyr RTOS v4.5.0) ambient light monitor for ESP32 featuring a BH1750 sensor, 1602 I2C LCD, framework indicator LEDs, and a 1000–4000 lux linear variable-speed buzzer alarm.

Both applications implement the same hardware behavior in embedded C with framework-native GPIO, I2C, timing and logging APIs. Flash one application at a time; the LCD and indicator LEDs identify which firmware is running.

**Project topics:** `esp32`, `esp-idf`, `zephyr-rtos`, `bh1750`, `i2c`, `lcd1602`, `embedded-c`, `rtos`.

## Repository branches

| Branch | Framework | Purpose |
|---|---|---|
| [`main`](https://github.com/algerleigh-ageas/-esp32-lux-monitor-idf-zephyr/tree/main) | Both frameworks | Combined project and architecture comparison |
| [`idf`](https://github.com/algerleigh-ageas/-esp32-lux-monitor-idf-zephyr/tree/idf) | ESP-IDF v6.1 | Standalone ESP-IDF application |
| [`zephyr`](https://github.com/algerleigh-ageas/-esp32-lux-monitor-idf-zephyr/tree/zephyr) | Zephyr RTOS v4.5.0 | Standalone Zephyr application |

Flash only one implementation at a time. Both use the same hardware connections. The dedicated branches place the corresponding application at the repository root, so no framework subdirectory needs to be entered before building.

### Clone the desired implementation

```bash
git clone --branch idf --single-branch https://github.com/algerleigh-ageas/-esp32-lux-monitor-idf-zephyr.git esp32-lux-idf
git clone --branch zephyr --single-branch https://github.com/algerleigh-ageas/-esp32-lux-monitor-idf-zephyr.git esp32-lux-zephyr
```

The build instructions further below use the combined `main` layout. For a standalone clone, follow the corresponding branch README instead.

## Repository layout (main branch)

```text
.
├── README.md
├── .gitignore
├── esp-idf/
│   ├── CMakeLists.txt
│   └── main/
│       ├── CMakeLists.txt
│       └── main.c
└── zephyr/
    ├── CMakeLists.txt
    ├── prj.conf
    ├── app.overlay
    └── src/
        └── main.c
```

## Hardware

- ESP32-D0WDQ6, silicon revision v1.1; ESP32 DevKitC-compatible development board.
- BH1750 digital ambient light sensor at 7-bit I2C address `0x23` (ADDR low).
- 16×2 HD44780-compatible LCD with PCF8574 backpack at `0x27`.
- Two active-high LEDs, each with a 220–330 Ω series resistor.
- Active buzzer with suitable drive circuitry.
- Bidirectional I2C level shifter for the 3.3 V ESP32/sensor and 5 V LCD domains, appropriate pull-ups, common ground, and jumper wires.

### Wiring

| Peripheral | Pin / signal | ESP32 or supply |
|---|---|---|
| BH1750 | VCC | 3.3 V |
| BH1750 | GND | GND |
| BH1750 | SDA | GPIO 21 (3.3 V side) |
| BH1750 | SCL | GPIO 22 (3.3 V side) |
| BH1750 | ADDR | GND / low for 0x23 |
| LCD backpack | VCC | 5 V / VIN (verified 5 V rail) |
| LCD backpack | GND | GND |
| LCD backpack | SDA | GPIO 21 through bidirectional level shifter |
| LCD backpack | SCL | GPIO 22 through bidirectional level shifter |
| ESP-IDF LED | Anode | GPIO 25 through 220–330 Ω resistor |
| ESP-IDF LED | Cathode | GND |
| Zephyr LED | Anode | GPIO 26 through 220–330 Ω resistor |
| Zephyr LED | Cathode | GND |
| Active buzzer | Control | GPIO 27 (active high; use driver as needed) |
| Active buzzer | Supply and ground | Rated supply and common GND |

**Electrical precautions:** Do not connect 5 V I2C pull-ups directly to the ESP32 or BH1750. Use an open-drain bidirectional level shifter with pull-ups to the corresponding supply on each side. Slowing the I2C clock does not correct voltage-level incompatibility. Check the LCD backpack and sensor module for onboard pull-ups. Use a transistor/MOSFET driver and suitable protection for a buzzer that exceeds GPIO current or voltage limits; do not power a 5 V buzzer directly from an ESP32 GPIO. Switch off power before changing wiring.

### Framework indicators

| Output | ESP-IDF | Zephyr |
|---|---|---|
| GPIO 25 (ESP-IDF LED) | HIGH / ON | LOW / OFF |
| GPIO 26 (Zephyr LED) | LOW / OFF | HIGH / ON |
| LCD row 0 | ESP32 IDF | ESP32 Zephyr |
| LCD row 1 | `Lux: <value> lx` | `Lux: <value> lx` |

## Application workflow

```mermaid
flowchart TD
    A[Start ESP32] --> B[Configure GPIO and I2C]
    B --> C[Initialize LCD and show framework]
    C --> D[Start BH1750 continuous high-resolution mode]
    D --> E[Read two sensor bytes]
    E --> F{Read successful?}
    F -- No --> G[Silence buzzer and log warning]
    G --> H[Wait 500 ms]
    F -- Yes --> I[Convert raw reading to lux]
    I --> J[Update LCD when available]
    J --> K{Lux at least 1000?}
    K -- No --> L[Keep buzzer off]
    L --> H
    K -- Yes --> M[Clamp lux at 4000 and compute beep period]
    M --> N[Turn buzzer on then off for calculated delays]
    N --> E
    H --> E
```

The startup sequence differs slightly between frameworks. ESP-IDF scans the bus and initializes the LCD; Zephyr checks controller readiness and reports a failed initial LCD transaction. Both silence the buzzer on failed BH1750 reads.

## Measurement and alarm behavior

The firmware sends BH1750 power-on command `0x01`, then continuous high-resolution mode `0x10`. After a 180 ms initial measurement wait, it reads two bytes, combines them in big-endian order, and computes lux as `raw / 1.2f`. The LCD displays one decimal place and pads the second row to 16 characters. A read failure silences the buzzer and logs a warning.

The buzzer is active: GPIO 27 gates its internal tone on and off. The frequency below is the **beep repetition rate**, not the audible carrier frequency.

For lux L >= 1000:

```text
clamped_lux = min(L, 4000)
ratio       = (clamped_lux - 1000) / 3000
rate_hz     = 2 + 10 * ratio
cycle_ms    = floor(1000 / rate_hz)
on_ms       = min(floor(cycle_ms / 2), 100)
off_ms      = cycle_ms - on_ms
```

Below 1000 lx the output remains LOW and the loop sleeps for 500 ms.

| Light (lx) | Nominal rate (Hz) | Programmed cycle (ms) | ON (ms) | OFF (ms) |
|---:|---:|---:|---:|---:|
| Below 1000 | 0 | — | 0 | Silent |
| 1000 | 2.0 | 500 | 100 | 400 |
| 1500 | 3.67 | 272 | 100 | 172 |
| 2000 | 5.33 | 187 | 93 | 94 |
| 2500 | 7.0 | 142 | 71 | 71 |
| 3000 | 8.67 | 115 | 57 | 58 |
| 3500 | 10.33 | 96 | 48 | 48 |
| 4000+ | 12.0 | 83 | 41 | 42 |

These are nominal calculated delays, not measured beep rates. Each iteration also performs sensor I2C reads, LCD writes and logging. This overhead and RTOS tick quantization can make actual rates slower, especially at 20 kHz. The supplied firmware intentionally uses a sequential loop rather than a hardware timer or independent buzzer thread. If exact rates are required, decouple the buzzer timing and measure the GPIO waveform.

## Architecture comparison

| Feature | ESP-IDF v6.1 | Zephyr RTOS v4.5.0 |
|---|---|---|
| Application entry | `app_main()` | `main()` |
| GPIO | Native `driver/gpio.h` | `zephyr/drivers/gpio.h` |
| I2C | Native `driver/i2c_master.h`, I2C0 | Devicetree `i2c0`, `i2c_read/write` |
| Configured I2C rate | 20 kHz per device | 100 kHz in overlay (standard-mode setting for ESP32 Zephyr driver) |
| Pin configuration | Explicit GPIO 21 / 22 | Board Devicetree/pinctrl defaults |
| Bus discovery | Startup address scan | Device readiness and transaction checks |
| LCD startup delay | 50 ms requested | 150 ms |
| LCD EN/data waits | `esp_rom_delay_us()` | `k_busy_wait()` |
| Scheduler delay | FreeRTOS `vTaskDelay()` | `k_msleep()` |
| Logs | `ESP_LOGI/W/E` | `LOG_INF/WRN/ERR` |
| Build | CMake + `idf.py` | CMake + Kconfig + Devicetree + `west` |

Both LCD drivers implement the PCF8574-to-HD44780 4-bit interface directly: RS = bit 0, EN = bit 2, backlight = bit 3, and D4–D7 = bits 4–7. The ESP-IDF 20 kHz setting and explicit enable timing are intended to reduce communication errors observed with the LCD setup; use safe voltage translation regardless of bus speed.

## Build, flash and monitor on Windows

Install the appropriate framework and ESP32 toolchain first. Commands below assume COM18; use Device Manager to identify the actual serial port and close any other serial monitor before flashing.

### ESP-IDF v6.1

Open the ESP-IDF command prompt or PowerShell environment with ESP-IDF exported. From the repository root:

```powershell
cd esp-idf
idf.py set-target esp32
idf.py -p COM18 -b 115200 build flash monitor
```

The project uses `esp_driver_i2c`, `esp_driver_gpio` and `esp_timer` as declared component dependencies. It uses the native I2C master API with internal pull-ups enabled; proper external pull-ups remain recommended.

### Zephyr RTOS v4.5.0

Use an initialized Zephyr workspace with the matching source revision, SDK, Python environment and west installed. Ensure the application is accessible from that environment and Espressif HAL blobs are installed (run `west blobs fetch hal_espressif` from the workspace if needed). From the repository root in the configured Zephyr environment:

```powershell
cd zephyr
west build -p always -b esp32_devkitc/esp32/procpu
west flash --esp-device COM18 --baud-rate 57600 --esp-no-stub
west espressif monitor -p COM18
```

The overlay enables `i2c0` at 100000 Hz; the board definition supplies the SDA/SCL pinctrl. Check the generated Devicetree if using a different board. The application enables GPIO, I2C and logging in `prj.conf`, along with:
- `CONFIG_SOC_ESP32_USE_UNSUPPORTED_REVISION=y`: allows the specified silicon revision v1.1; does not guarantee vendor support.
- `CONFIG_CBPRINTF_FP_SUPPORT=y`: enables floating-point formatting support.
- The 150 ms LCD startup delay allows the 5 V LCD power-on reset to complete.

**Flashing tip:** If USB serial brownouts occur due to LCD backlight load during flashing (including stub startup), power off, temporarily disconnect the LCD VIN/5 V supply and isolate its I2C connection if necessary to avoid back-powering, then flash at the stated baud rate without a stub. Power off again, reconnect the LCD and power-cycle before testing.

## Troubleshooting

| Symptom | Checks |
|---|---|
| LCD blank or shows blocks | Adjust contrast potentiometer; verify 5 V supply, common ground, address, backpack bit mapping and safe level shifting. |
| LCD shows corrupted characters | Inspect I2C pull-ups, voltage domains, cable length and enable timing. Preserve the framework-specific clock settings. |
| BH1750 missing | Check address 0x23 (ADDR low) or 0x5C (ADDR high), 3.3 V supply, wiring and pull-ups. The ESP-IDF startup scan should detect the sensor and LCD. |
| Incorrect LCD address | Confirm 0x27 or 0x3F and adjust LCD_ADDR if necessary. |
| No buzzer | Verify active-high active buzzer, driver and GPIO 27; test above 1000 lx. |
| Buzzer slower than nominal | LCD and sensor transaction overhead, logging and RTOS tick rounding affect the sequential loop; measure GPIO 27 with a scope or logic analyzer. |
| Wrong indicator | Confirm GPIO 25/26 polarity and firmware flashed. |
| Zephyr rejects silicon revision | Confirm the unsupported-revision Kconfig setting was accepted in the generated configuration. |
| Flash timeout / brownout | Close serial monitor, check COM port and USB cable, use a stable supply and the LCD disconnection procedure above. Use BOOT/EN if needed for download mode. |
| LCD or sensor unplugged during use | Reconnect safely with power off and reboot; the supplied code does not fully reinitialize failed devices dynamically. |

## Functional validation checklist

- [ ] Build both projects with the specified SDK versions.
- [ ] Flash ESP-IDF; verify GPIO 25 ON, GPIO 26 OFF and LCD row 0.
- [ ] Flash Zephyr; verify GPIO 25 OFF, GPIO 26 ON and LCD row 0.
- [ ] Verify BH1750 measurements and LCD row 1 against a reference light meter if available.
- [ ] Confirm silence below 1000 lx and increasing beep rate from 1000 to 4000 lx.
- [ ] Confirm saturation at 4000+ lx and measure actual periods.
- [ ] Confirm sensor read failure drives the buzzer LOW.

## References

- [ESP-IDF v6.1 I2C driver documentation](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/peripherals/i2c.html)
- [ESP32-DevKitC hardware guide](https://docs.espressif.com/projects/esp-dev-kits/en/latest/esp32/esp32-devkitc/user_guide.html)
- [Zephyr ESP32 DevKitC board documentation](https://docs.zephyrproject.org/latest/boards/espressif/esp32_devkitc/doc/index.html)

The firmware and configuration are supplied project sources. This repository publication does not certify successful compilation, flashing, electrical compatibility or measured alarm performance; complete the validation checklist on the physical board.
