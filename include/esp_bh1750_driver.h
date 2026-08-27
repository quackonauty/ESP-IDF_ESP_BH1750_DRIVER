#pragma once

#include <stdint.h>
#include <sdkconfig.h>

#include <driver/i2c_master.h>
#include <esp_err.h>

/* =========================================================================
 * Data structures
 * ====================================================================== */

typedef struct
{
    float lux; /* lx — ambient light level */
} bh1750_data_t;

typedef struct
{
    i2c_master_dev_handle_t dev;
} bh1750_handle_t;

/* =========================================================================
 * Public API
 * ====================================================================== */

/**
 * @brief Initialise a BH1750 on a shared I2C bus.
 *
 * The BH1750 has no chip-ID register to verify, so init instead confirms
 * presence with a no-error I2C transaction (the power-on opcode itself),
 * then applies the resolution/mode/measurement-time settings from Kconfig.
 * The I2C bus must already be initialised by the caller.
 *
 * Two BH1750 units can share the same bus: tie one ADDR pin low (0x23)
 * and the other high (0x5C), then call this once per unit with its own
 * address and its own handle. CONFIG_ESP_BH1750_DRIVER_ADDR is only the
 * suggested default for the common single-sensor case — pass it
 * explicitly, or pass 0x23/0x5C directly.
 *
 * @param bus  Initialised master bus handle (may be shared with other devices).
 * @param addr 7-bit I2C address of this unit (0x23 or 0x5C).
 * @param out  Handle to populate; must point to caller-allocated storage.
 * @return ESP_OK on success, or an error code on failure.
 */
esp_err_t bh1750_init(i2c_master_bus_handle_t bus, uint8_t addr, bh1750_handle_t *out);

/**
 * @brief Deinitialise the BH1750.
 *
 * Removes the registered I2C device from the master bus.
 * The handle must not be used after this call.
 *
 * @param h Pointer to an initialised handle.
 * @return ESP_OK or an ESP-IDF driver error code.
 */
esp_err_t bh1750_deinit(bh1750_handle_t *h);

/**
 * @brief Read the current ambient light level.
 *
 * In a Continuous resolution mode this reads the latest sample the sensor
 * is already cycling through in the background. In a One-Time resolution
 * mode the sensor powers down after every measurement, so this re-triggers
 * a single conversion and waits (time-based — the BH1750 has no status
 * register to poll) the conversion time for the configured resolution
 * before reading.
 *
 * @param h   Initialised BH1750 handle.
 * @param out Output structure to fill.
 * @return ESP_OK on success, or an ESP-IDF I2C driver error code.
 */
esp_err_t bh1750_read(bh1750_handle_t *h, bh1750_data_t *out);
