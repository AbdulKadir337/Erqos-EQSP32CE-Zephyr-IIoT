#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <eqsp32/eqsp32.h>

#include "modbus.h"

LOG_MODULE_REGISTER(app_modbus, LOG_LEVEL_INF);

#define MODBUS_BAUDRATE       9600U
#define MODBUS_SLAVE_ID       1U
#define MODBUS_TIMEOUT_MS     1000U

#define MODBUS_REQUEST_SIZE   8U
#define MODBUS_RESPONSE_SIZE  9U

#define MODBUS_THREAD_STACK_SIZE 2048
#define MODBUS_THREAD_PRIORITY 5

/* Modbus hardware */
static const struct device *const field_uart =
    DEVICE_DT_GET(DT_ALIAS(eqsp32_serial));

static struct eqsp32_pin_ref rs485_dir;

/* Modbus application thread */
K_THREAD_STACK_DEFINE(modbus_thread_stack,
                      MODBUS_THREAD_STACK_SIZE);

static struct k_thread modbus_thread_data;

/* Bounded, thread-safe measurement queue */
K_MSGQ_DEFINE(modbus_measurement_queue,
              sizeof(struct modbus_measurement),
              1,
              8);

/* Standard Modbus RTU CRC-16 */
static uint16_t modbus_crc(
    const uint8_t *data,
    size_t length)
{
    uint16_t crc = 0xFFFF;

    for (size_t i = 0; i < length; i++) {
        crc ^= data[i];

        for (int bit = 0; bit < 8; bit++) {
            if (crc & 1U) {
                crc = (crc >> 1) ^ 0xA001;
            } else {
                crc >>= 1;
            }
        }
    }

    return crc;
}

/* Read two holding registers starting at address 0 */
static void build_request(
    uint8_t request[MODBUS_REQUEST_SIZE])
{
    request[0] = MODBUS_SLAVE_ID;
    request[1] = 0x03;
    request[2] = 0x00;
    request[3] = 0x00;
    request[4] = 0x00;
    request[5] = 0x02;

    uint16_t crc = modbus_crc(request, 6);

    request[6] = (uint8_t)(crc & 0xFF);
    request[7] = (uint8_t)(crc >> 8);
}

/* Transmit the Modbus request and release RS485 */
static int send_request(
    const uint8_t *request,
    size_t length)
{
    int ret = gpio_pin_set_dt(&rs485_dir.gpio, 1);

    if (ret != 0) {
        return ret;
    }

    for (size_t i = 0; i < length; i++) {
        uart_poll_out(field_uart, request[i]);
    }

    /* Preserve our previously tested RS485 timing */
    k_msleep(9);

    return gpio_pin_set_dt(&rs485_dir.gpio, 0);
}

/* Receive the expected nine-byte response */
static int receive_response(
    uint8_t response[MODBUS_RESPONSE_SIZE])
{
    size_t received = 0;
    int64_t deadline =
        k_uptime_get() + MODBUS_TIMEOUT_MS;

    while (received < MODBUS_RESPONSE_SIZE &&
           k_uptime_get() < deadline) {

        unsigned char byte;

        if (uart_poll_in(field_uart, &byte) == 0) {
            response[received++] = byte;
        } else {
            k_msleep(1);
        }
    }

    if (received != MODBUS_RESPONSE_SIZE) {
        return -ETIMEDOUT;
    }

    return 0;
}



/* Poll the Modbus slave */
static void poll_modbus(void)
{
    uint8_t request[MODBUS_REQUEST_SIZE];
    uint8_t response[MODBUS_RESPONSE_SIZE];

    build_request(request);

    /* Discard stale received bytes */
    unsigned char stale;

    while (uart_poll_in(field_uart, &stale) == 0) {
    }

    int ret = send_request(request, sizeof(request));

    if (ret != 0) {
        LOG_ERR("RS485 transmit error: %d", ret);
        return;
    }

    ret = receive_response(response);

    if (ret != 0) {
        LOG_WRN("Modbus timeout: no complete response");
        return;
    }

    uint16_t received_crc =
        (uint16_t)response[7] |
        ((uint16_t)response[8] << 8);

    uint16_t calculated_crc =
        modbus_crc(response, 7);

    if (received_crc != calculated_crc) {
        LOG_ERR("Modbus CRC error");
        return;
    }

    if (response[0] != MODBUS_SLAVE_ID ||
        response[1] != 0x03 ||
        response[2] != 4) {
        LOG_WRN("Unexpected Modbus response");
        return;
    }

    uint16_t value1 =
        ((uint16_t)response[3] << 8) |
        response[4];

    uint16_t value2 =
        ((uint16_t)response[5] << 8) |
        response[6];

    LOG_INF(
        "Modbus OK: register 0 = %u, register 1 = %u",
        value1,
        value2);

    struct modbus_measurement measurement = {
        .register0 = value1,
        .register1 = value2,
        .acquired_uptime_ms = k_uptime_get(),
    };

    /* Keep only the latest valid measurement. */
    if (k_msgq_put(&modbus_measurement_queue,
                   &measurement, K_NO_WAIT) != 0) {
        k_msgq_purge(&modbus_measurement_queue);
        k_msgq_put(&modbus_measurement_queue,
                   &measurement, K_NO_WAIT);
    }
}
/* Independent Modbus data acquisition thread */
static void modbus_thread(void *arg1, void *arg2, void *arg3)
{
    ARG_UNUSED(arg1);
    ARG_UNUSED(arg2);
    ARG_UNUSED(arg3);

    LOG_INF("Modbus application thread started");

    while (true) {
        int64_t next_poll = k_uptime_get() + MODBUS_POLL_MS;

        poll_modbus();

        int64_t remaining = next_poll - k_uptime_get();

        if (remaining > 0) {
            k_msleep((int32_t)remaining);
        } else {
            k_msleep(1);
        }
    }
}


/* Initialize UART and RS485 hardware */
int modbus_init(void)
{
    int ret;
    if (!device_is_ready(field_uart)) {
        LOG_ERR("Field UART is not ready");
        return -ENODEV;
    }

    struct uart_config uart_cfg = {
        .baudrate = MODBUS_BAUDRATE,
        .parity = UART_CFG_PARITY_NONE,
        .stop_bits = UART_CFG_STOP_BITS_1,
        .data_bits = UART_CFG_DATA_BITS_8,
        .flow_ctrl = UART_CFG_FLOW_CTRL_NONE,
    };

    ret = uart_configure(field_uart, &uart_cfg);

    if (ret != 0) {
        LOG_ERR("UART configuration failed: %d",
            ret);
        return ret;
    }

    ret = eqsp32_get_pin(
        EQSP32_PIN_RS485_EN,
        &rs485_dir);

    if (ret != 0) {
        LOG_ERR("RS485 pin acquisition failed: %d",
            ret);
        return ret;
    }

    ret = gpio_pin_configure_dt(
        &rs485_dir.gpio,
        GPIO_OUTPUT_INACTIVE);

    if (ret != 0) {
        LOG_ERR("RS485 direction configuration failed: %d",
            ret);
        return ret;
    }

    LOG_INF("RS485 ready: 9600 baud, 8N1");
    LOG_INF("Modbus slave ID: 1");
    LOG_INF("Reading two holding registers every 10 seconds");

    return 0;
}


/* Start the independent Modbus acquisition thread */
void modbus_start(void)
{
    k_thread_create(
        &modbus_thread_data,
        modbus_thread_stack,
        K_THREAD_STACK_SIZEOF(modbus_thread_stack),
        modbus_thread,
        NULL, NULL, NULL,
        MODBUS_THREAD_PRIORITY,
        0,
        K_NO_WAIT);
}

/* Retrieve the latest measurement without blocking */
int modbus_get_measurement(
    struct modbus_measurement *measurement)
{
    return k_msgq_get(
        &modbus_measurement_queue,
        measurement,
        K_NO_WAIT);
}


