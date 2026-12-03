# ESP32 Lux Implementation — Zephyr RTOS v4.5.0

Standalone Zephyr RTOS v4.5.0 implementation of the ESP32 ambient light monitor. The project is at the repository root for direct building. The other framework is on the `idf` branch; `main` retains both original projects and the full comparison.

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
| LCD row 1 | Lux: <value> lx | Lux: <value> lx |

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
| <1000 | 0 | — | 0 | Silent |
| 1000 | 2.0 | 500 | 100 | 400 |
| 1500 | 3.67 | 272 | 100 | 172 |
| 2000 | 5.33 | 187 | 93 | 94 |
| 2500 | 7.0 | 142 | 71 | 71 |
| 3000 | 8.67 | 115 | 57 | 58 |
| 3500 | 10.33 | 96 | 48 | 48 |
| 4000+ | 12.0 | 83 | 41 | 42 |

These are nominal calculated delays, not measured beep rates. Each iteration also performs sensor I2C reads, LCD writes and logging. This overhead and RTOS tick quantization can make actual rates slower, especially at 20 kHz. The supplied firmware intentionally uses a sequential loop rather than a hardware timer or independent buzzer thread. If exact rates are required, decouple the buzzer timing and measure the GPIO waveform.


## Build, flash and monitor (Windows)

Use an initialized Zephyr v4.5.0 workspace with the matching toolchain, Python environment, west, and Espressif HAL blobs. Run the following from this branch's repository root in that environment.

```powershell
west build -p always -b esp32_devkitc/esp32/procpu
west flash --esp-device COM18 --baud-rate 57600 --esp-no-stub
west espressif monitor -p COM18
```

The overlay enables I2C0 at 100 kHz; board pinctrl supplies GPIO 21/22. GPIO 25 is OFF and GPIO 26 is ON. The application enables floating-point formatting and unsupported silicon revision support, and waits 150 ms for LCD power-up. If LCD current causes flash brownouts, power off, disconnect LCD VIN and isolate I2C as needed to avoid back-powering, flash, then power off, reconnect and power-cycle.

Replace COM18 with the actual serial port. Close other serial monitors before flashing.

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


## Validation

Build and flash on the target board. Check the framework LED states and LCD label, live light readings, silence below 1000 lx, increasing beep repetition rate above threshold, and safe buzzer shutdown on sensor read failure. Compilation and physical hardware testing are not certified by this repository publication.
