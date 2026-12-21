#ifndef APP_MODBUS_H
#define APP_MODBUS_H

#include <stdint.h>

#define MODBUS_POLL_MS 10000U

/* Measurement transferred to the network thread. */
struct modbus_measurement {
    uint16_t register0;
    uint16_t register1;
    int64_t acquired_uptime_ms;
};

/* Initialize UART and RS485 hardware. */
int modbus_init(void);

/* Start the independent acquisition thread. */
void modbus_start(void);

/* Retrieve a measurement without blocking. */
int modbus_get_measurement(
    struct modbus_measurement *measurement);

#endif /* APP_MODBUS_H */