#define LOG_LOCAL_LEVEL CONFIG_ESP_BH1750_DRIVER_LOG_LEVEL

#include "esp_bh1750_driver.h"

#include <string.h>

#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

static const char *const TAG = "ESP_BH1750_DRIVER";

/* =========================================================================
 * Opcodes (Bosch-style register-less protocol — a single command byte,
 * no register address, no data byte)
 * ====================================================================== */

#define BH1750_OPCODE_POWER_DOWN 0x00
#define BH1750_OPCODE_POWER_ON 0x01
#define BH1750_OPCODE_RESET 0x07 /* Only effective while powered on */

#define BH1750_OPCODE_CONT_H_RES 0x10  /* Continuous, 1 lx,   120 ms typ */
#define BH1750_OPCODE_CONT_H_RES2 0x11 /* Continuous, 0.5 lx, 120 ms typ */
#define BH1750_OPCODE_CONT_L_RES 0x13  /* Continuous, 4 lx,   16 ms typ  */

#define BH1750_OPCODE_ONE_H_RES 0x20  /* One-Time, 1 lx,   120 ms typ */
#define BH1750_OPCODE_ONE_H_RES2 0x21 /* One-Time, 0.5 lx, 120 ms typ */
#define BH1750_OPCODE_ONE_L_RES 0x23  /* One-Time, 4 lx,   16 ms typ  */

#define BH1750_OPCODE_MTREG_HIGH_BIT 0x40 /* 0b01000_MT[7:5] */
#define BH1750_OPCODE_MTREG_LOW_BIT 0x60  /* 0b011_MT[4:0]   */

#define BH1750_MTREG_DEFAULT 69
#define BH1750_MTREG_MIN 31
#define BH1750_MTREG_MAX 254

/* =========================================================================
 * Kconfig-derived measurement settings
 * ====================================================================== */

#if CONFIG_ESP_BH1750_DRIVER_RESOLUTION_LOW
#define BH1750_MEAS_TIME_MS_MAX 24 /* Datasheet max, at the default MTreg */
#define BH1750_RES_DIVIDER 1.0f
#if CONFIG_ESP_BH1750_DRIVER_MODE_ONE_TIME
#define BH1750_MEASURE_CMD BH1750_OPCODE_ONE_L_RES
#else
#define BH1750_MEASURE_CMD BH1750_OPCODE_CONT_L_RES
#endif
#elif CONFIG_ESP_BH1750_DRIVER_RESOLUTION_HIGH2
#define BH1750_MEAS_TIME_MS_MAX 180 /* Datasheet max, at the default MTreg */
#define BH1750_RES_DIVIDER 2.0f
#if CONFIG_ESP_BH1750_DRIVER_MODE_ONE_TIME
#define BH1750_MEASURE_CMD BH1750_OPCODE_ONE_H_RES2
#else
#define BH1750_MEASURE_CMD BH1750_OPCODE_CONT_H_RES2
#endif
#else /* HIGH — recommended default */
#define BH1750_MEAS_TIME_MS_MAX 180 /* Datasheet max, at the default MTreg */
#define BH1750_RES_DIVIDER 1.0f
#if CONFIG_ESP_BH1750_DRIVER_MODE_ONE_TIME
#define BH1750_MEASURE_CMD BH1750_OPCODE_ONE_H_RES
#else
#define BH1750_MEASURE_CMD BH1750_OPCODE_CONT_H_RES
#endif
#endif

/* Conversion time scales linearly with MTreg (datasheet §7); re-scale the
 * datasheet's max time (quoted at the default MTreg=69) to the configured
 * MTreg, then add a small margin on top of the datasheet max. */
#define BH1750_WAIT_MS ((BH1750_MEAS_TIME_MS_MAX * CONFIG_ESP_BH1750_DRIVER_MTREG) / BH1750_MTREG_DEFAULT + 5)

/* =========================================================================
 * I2C helpers
 * ====================================================================== */

static esp_err_t send_opcode(i2c_master_dev_handle_t dev, uint8_t opcode)
{
    return i2c_master_transmit(dev, &opcode, 1, pdMS_TO_TICKS(CONFIG_ESP_BH1750_DRIVER_I2C_TIMEOUT_MS));
}

static esp_err_t read_measurement(i2c_master_dev_handle_t dev, uint16_t *raw)
{
    uint8_t buf[2];
    esp_err_t ret = i2c_master_receive(dev, buf, sizeof(buf), pdMS_TO_TICKS(CONFIG_ESP_BH1750_DRIVER_I2C_TIMEOUT_MS));
    if (ret != ESP_OK)
        return ret;

    *raw = (uint16_t)((buf[0] << 8) | buf[1]);
    return ESP_OK;
}

/* =========================================================================
 * Measurement time register
 * ====================================================================== */

static esp_err_t set_measurement_time(i2c_master_dev_handle_t dev, uint8_t mtreg)
{
    esp_err_t ret;

    ret = send_opcode(dev, BH1750_OPCODE_MTREG_HIGH_BIT | (mtreg >> 5));
    if (ret != ESP_OK)
        return ret;

    return send_opcode(dev, BH1750_OPCODE_MTREG_LOW_BIT | (mtreg & 0x1F));
}

/* =========================================================================
 * Public API
 * ====================================================================== */

esp_err_t bh1750_init(i2c_master_bus_handle_t bus, uint8_t addr, bh1750_handle_t *out)
{
    memset(out, 0, sizeof(*out));
    esp_err_t ret;

    const i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = CONFIG_ESP_BH1750_DRIVER_I2C_SCL_SPEED_HZ,
    };

    ret = i2c_master_bus_add_device(bus, &dev_cfg, &out->dev);
    if (ret != ESP_OK)
    {
        ESP_LOGE(TAG, "Add device failed: %s", esp_err_to_name(ret));
        return ret;
    }

    /* No chip-ID register exists on this sensor — the power-on opcode
     * doubles as the init sanity check: it only succeeds (ACK) if a
     * device is actually present at this address. */
    ret = send_opcode(out->dev, BH1750_OPCODE_POWER_ON);
    if (ret != ESP_OK)
    {
        ESP_LOGE(TAG, "Power-on probe failed at 0x%02X: %s", addr, esp_err_to_name(ret));
        goto cleanup;
    }

    ret = send_opcode(out->dev, BH1750_OPCODE_RESET);
    if (ret != ESP_OK)
        goto cleanup;

    /* Always sent, even at the default (69) — harmless, and keeps the
     * sensor's MTreg in a known state regardless of prior configuration. */
    ret = set_measurement_time(out->dev, CONFIG_ESP_BH1750_DRIVER_MTREG);
    if (ret != ESP_OK)
        goto cleanup;

#if !CONFIG_ESP_BH1750_DRIVER_MODE_ONE_TIME
    /* Continuous mode: start it now so the first bh1750_read() doesn't
     * race the sensor's first conversion. */
    ret = send_opcode(out->dev, BH1750_MEASURE_CMD);
    if (ret != ESP_OK)
        goto cleanup;
    vTaskDelay(pdMS_TO_TICKS(BH1750_WAIT_MS));
#endif

    ESP_LOGI(TAG, "BH1750 ready at 0x%02X", addr);
    return ESP_OK;

cleanup:
    bh1750_deinit(out); /* safe — deinit checks for a NULL device handle */
    return ret;
}

esp_err_t bh1750_deinit(bh1750_handle_t *h)
{
    esp_err_t ret = ESP_OK;

    if (h->dev)
    {
        ret = i2c_master_bus_rm_device(h->dev);
        h->dev = NULL;
    }
    return ret;
}

esp_err_t bh1750_read(bh1750_handle_t *h, bh1750_data_t *out)
{
    esp_err_t ret;

#if CONFIG_ESP_BH1750_DRIVER_MODE_ONE_TIME
    /* One-Time mode: the sensor powers down after each measurement —
     * trigger one and wait the (MTreg-scaled) conversion time. There is
     * no status register, so the wait is time-based, not poll-based. */
    ret = send_opcode(h->dev, BH1750_MEASURE_CMD);
    if (ret != ESP_OK)
        return ret;
    vTaskDelay(pdMS_TO_TICKS(BH1750_WAIT_MS));
#endif /* CONFIG_ESP_BH1750_DRIVER_MODE_ONE_TIME */

    uint16_t raw;
    ret = read_measurement(h->dev, &raw);
    if (ret != ESP_OK)
        return ret;

    /* Lux conversion — datasheet §6: lux = raw / 1.2 at the default
     * MTreg (69); re-scaling by 69/MTreg accounts for a non-default
     * measurement time, and H-Resolution Mode2 additionally halves the
     * result (it reports the same raw range at double the resolution). */
    out->lux = ((float)raw / 1.2f) * ((float)BH1750_MTREG_DEFAULT / (float)CONFIG_ESP_BH1750_DRIVER_MTREG) / BH1750_RES_DIVIDER;

    return ESP_OK;
}
