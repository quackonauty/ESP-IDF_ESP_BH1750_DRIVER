# ESP BH1750 Driver

| Supported Targets | ESP32 | ESP32-C2 | ESP32-C3 | ESP32-C5 | ESP32-C6 | ESP32-C61 | ESP32-H2 | ESP32-S3 |
| ----------------- | ----- | -------- | -------- | -------- | -------- | --------- | -------- | -------- |

![Version](https://img.shields.io/badge/version-1.0.1-orange)

A lightweight BH1750 driver for ESP-IDF. Reads ambient light in lux over I2C, with resolution, measurement time, and mode (Continuous / One-Time) configurable via Kconfig.

Built from the ground up targeting **ESP-IDF v6.0**, with backward compatibility for v5.1+.

---

## Requirements

- **ESP-IDF**: v5.1+ (v6.0 recommended)

---

## Hardware Compatibility

The BH1750 has no chip-ID register to verify at init time. Instead, `bh1750_init()` sends the power-on opcode as a no-error I2C sanity check — it only succeeds if a device actually ACKs at the configured address:

| Chip detected | Init check |
|----------------|------------|
| BH1750         | Power-on opcode (`0x01`) ACKs at the target address |

---

## Installation

### Step 1: Add Component

```bash
idf.py add-dependency --git https://github.com/quackonauty/ESP-IDF_ESP_BH1750_DRIVER.git --git-ref 1.0.1 esp_bh1750_driver
```

Or in `main/idf_component.yml`:

```yaml
dependencies:
  esp_bh1750_driver:
    git: https://github.com/quackonauty/ESP-IDF_ESP_BH1750_DRIVER.git
    version: 1.0.1
```

Then:

```bash
idf.py update-dependencies
idf.py build
```

### Step 2: Hardware Setup

| Sensor | Address | Condition |
|--------|---------|-----------|
| BH1750 | `0x23`  | ADDR pin low or floating (default) — configurable via Kconfig |
| BH1750 | `0x5C`  | ADDR pin high |

Initialize an `i2c_master_bus_handle_t` and pass it to `bh1750_init()`.

### Step 3: Kconfig Configuration

```bash
idf.py menuconfig
```

Navigate to: **Component config → ESP BH1750 Driver**

| Option | Default | Description |
|--------|---------|-------------|
| BH1750 I2C address | 0x23 | 0x23 (ADDR low/floating) or 0x5C (ADDR high) |
| I2C SCL clock speed (Hz) | 400000 | 100000–400000 |
| I2C transaction timeout (ms) | 100 | 10–1000 |
| Measurement mode | Continuous | Continuous (background cycling) or One-Time (one-shot per read) |
| Resolution | High | See table below |
| Measurement time register (MTreg) | 69 | 31–254. Scales sensitivity and conversion time |
| Log level | Info | Component verbosity |

**Resolution:**

| Setting | Resolution | Conversion time |
|---------|------------|------------------|
| Low   | 4 lx   | ~16 ms typ / 24 ms max |
| High  | 1 lx   | ~120 ms typ / 180 ms max — recommended default |
| High2 | 0.5 lx | ~120 ms typ / 180 ms max |

> Times shown are at the default MTreg (69). `bh1750_read()` re-scales both the wait time and the lux formula for a non-default MTreg.

**Measurement mode:**

| Mode | Behavior | Best for |
|------|----------|----------|
| Continuous | Sensor free-runs; `bh1750_read()` just reads the latest sample | Frequent polling, lowest read latency |
| One-Time | Sensor powers down between reads; `bh1750_read()` triggers one conversion and waits (time-based, bounded by the resolution's max conversion time) before reading | Infrequent reads, lowest average power |

---

## Quick Start

```c
#include <driver/i2c_master.h>
#include <esp_bh1750_driver.h>

static const i2c_master_bus_config_t i2c_bus_cfg = {
    .i2c_port                     = I2C_NUM_0,
    .scl_io_num                   = GPIO_NUM_22,
    .sda_io_num                   = GPIO_NUM_21,
    .clk_source                   = I2C_CLK_SRC_DEFAULT,
    .glitch_ignore_cnt            = 7,
    .flags.enable_internal_pullup = true,
};

void app_main(void)
{
    i2c_master_bus_handle_t bus;
    ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_bus_cfg, &bus));

    bh1750_handle_t bh;
    ESP_ERROR_CHECK(bh1750_init(bus, CONFIG_ESP_BH1750_DRIVER_ADDR, &bh));

    bh1750_data_t light;
    ESP_ERROR_CHECK(bh1750_read(&bh, &light));
    printf("Lux: %.1f lx\n", light.lux);
}
```

---

## Sharing the I2C Bus

The driver adds its device to an existing bus handle. Other devices (e.g. an SSD1306 display, or a BMP280) can share the same bus:

```c
i2c_master_bus_handle_t bus;
ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_bus_cfg, &bus));

// OLED on the same bus
i2c_ssd1306_handle_t oled;
ESP_ERROR_CHECK(i2c_ssd1306_init(bus, &oled));

// BH1750 on the same bus
bh1750_handle_t bh;
ESP_ERROR_CHECK(bh1750_init(bus, CONFIG_ESP_BH1750_DRIVER_ADDR, &bh));
```

---

## Two BH1750 Units on One Bus

Since each unit gets its own `bh1750_handle_t` (own I2C device handle), you can run two on the same bus by wiring one ADDR pin low and the other high, then calling `bh1750_init()` once per unit with its own address:

```c
i2c_master_bus_handle_t bus;
ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_bus_cfg, &bus));

bh1750_handle_t bh_indoor;  // ADDR low
ESP_ERROR_CHECK(bh1750_init(bus, 0x23, &bh_indoor));

bh1750_handle_t bh_outdoor; // ADDR high
ESP_ERROR_CHECK(bh1750_init(bus, 0x5C, &bh_outdoor));

bh1750_data_t indoor, outdoor;
ESP_ERROR_CHECK(bh1750_read(&bh_indoor, &indoor));
ESP_ERROR_CHECK(bh1750_read(&bh_outdoor, &outdoor));
```

> All Kconfig settings (mode, resolution, MTreg) are compile-time and shared by both units — you can't configure them independently per instance. If you need that, open an issue.

---

## Lux Accuracy

The lux conversion follows the datasheet formula at the default measurement time register (MTreg = 69):

```
lux = raw / 1.2
```

High-Resolution Mode2 additionally halves the result (it reports the same raw range at double the resolution). Raising or lowering `CONFIG_ESP_BH1750_DRIVER_MTREG` scales both sensitivity and conversion time linearly, and is re-scaled into the formula:

```
lux = (raw / 1.2) × (69 / MTreg) / resolution_divider
```

Raise MTreg to see through a dark optical window (e.g. a smoked acrylic enclosure); lower it to avoid saturating under very bright light. The 16-bit raw value clips at 65535 regardless of MTreg, so very bright scenes still need a lower MTreg (or the Low resolution mode) to stay in range.

---

## API Reference

### Initialization

| Function | Description |
|----------|-------------|
| `bh1750_init(bus, addr, out)` | Sanity-probe via the power-on opcode, apply Kconfig settings, populate handle. Cleans up on failure |
| `bh1750_deinit(h)` | Remove the registered I2C device from the bus. Handle must not be used after this call |

### Reading

| Function | Description |
|----------|-------------|
| `bh1750_read(h, out)` | Read ambient light (lux). In One-Time mode, triggers and waits for a conversion first |

### Data structures

| Struct | Fields |
|--------|--------|
| `bh1750_data_t` | `lux` (lx) |

---

## Troubleshooting

**`Power-on probe failed at 0xXX`** — No device ACKed at that address. Check wiring, I2C pull-ups, and that the ADDR pin matches the configured address (`0x23` for low/floating, `0x5C` for high).

**`Add device failed`** — I2C bus not initialized before calling `bh1750_init()`, or address conflict with another device.

**Readings always 0 lx, or stuck at a stale value in One-Time mode** — The wait before reading is shorter than the sensor's actual conversion time. This should not happen with the default margin, but if you've lowered `CONFIG_ESP_BH1750_DRIVER_I2C_TIMEOUT_MS` or are running on a very congested bus, check that `bh1750_read()` isn't returning early on a transient I2C error before the wait completes.

**Readings saturate (stuck near 65535 raw / max lux)** — Direct sunlight or a very bright source. Lower `CONFIG_ESP_BH1750_DRIVER_MTREG` (down to 31) or switch to the Low resolution mode, both of which reduce sensitivity.

**Readings are noisy or reads collide with other bus traffic** — In Continuous mode, avoid sending other opcodes to this device between reads. In One-Time mode, each `bh1750_read()` is a fresh trigger-then-wait-then-read sequence, so it is unaffected by other bus traffic in between calls.

---

## Changelog

### 1.0.1

- Fix: `set_measurement_time()` is now called unconditionally in `bh1750_init()` instead of only when `CONFIG_ESP_BH1750_DRIVER_MTREG` differs from the default (69), which caused an `unused-function` warning at the default setting. Sending the default MTreg explicitly is harmless and keeps the sensor's MTreg in a known state regardless of prior configuration.

### 1.0.0

Initial release. Built targeting ESP-IDF v6.0 with backward compatibility for v5.1+.

- Uses `i2c_master.h` (ESP-IDF v5.1+ or v6.0+) — the deprecated `i2c.h` driver is not supported.
- Uses `esp_driver_i2c` as explicit CMake dependency — compatible with ESP-IDF v6.0, where the umbrella `driver` component no longer pulls in I2C transitively, and with v5.1+.
- No chip-ID register on this sensor — init instead verifies presence via a no-error I2C sanity probe (the power-on opcode).
- Resolution configurable via Kconfig (Low 4 lx, High 1 lx, High2 0.5 lx).
- Continuous and One-Time measurement modes, selectable via Kconfig; One-Time mode triggers and time-waits for each read (no status register to poll).
- Measurement time register (MTreg) configurable via Kconfig (31–254, default 69), re-scaled into both the lux formula and the One-Time mode conversion wait.
- I2C address is an explicit runtime argument to `bh1750_init()` (not read internally from Kconfig), so two BH1750 units can share one bus (0x23 + 0x5C) from day one — `CONFIG_ESP_BH1750_DRIVER_ADDR` remains as the suggested default for the single-sensor case.
- Component log level configurable independently of the global IDF log level.
- Shares a caller-provided `i2c_master_bus_handle_t` — compatible with multi-device buses.

---

## License

Apache License 2.0. See [LICENSE](LICENSE) for details.

## Issues & Contributing

- **Issues**: [GitHub Issues](https://github.com/quackonauty/ESP-IDF_ESP_BH1750_DRIVER/issues)
- **Repository**: [https://github.com/quackonauty/ESP-IDF_ESP_BH1750_DRIVER](https://github.com/quackonauty/ESP-IDF_ESP_BH1750_DRIVER)
