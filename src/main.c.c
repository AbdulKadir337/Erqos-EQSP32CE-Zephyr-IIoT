
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/sys/atomic.h>

#include <eqsp32/eqsp32.h>

#define MODBUS_BAUDRATE       9600U
#define MODBUS_SLAVE_ID       1U
#define MODBUS_POLL_MS        10000U
#define MODBUS_TIMEOUT_MS     1000U

#define MODBUS_REQUEST_SIZE   8U
#define MODBUS_RESPONSE_SIZE  9U

#define SPARKPLUG_BUFFER_SIZE 256U

/* Existing Sparkplug B encoders */
size_t sparkplug_encode(
    uint16_t register0,
    uint16_t register1,
    uint64_t timestamp_ms,
    uint8_t seq,
    uint8_t *buffer,
    size_t buffer_size);

size_t sparkplug_encode_nbirth(
    uint16_t register0,
    uint16_t register1,
    uint64_t timestamp_ms,
    uint64_t bd_seq,
    uint8_t *buffer,
    size_t buffer_size);

/* Modbus hardware */
static const struct device *const field_uart =
    DEVICE_DT_GET(DT_ALIAS(eqsp32_serial));

static struct eqsp32_pin_ref rs485_dir;

/* Sparkplug B test state */
static uint8_t sparkplug_buffer[SPARKPLUG_BUFFER_SIZE];
static uint8_t sparkplug_seq = 0;
static bool nbirth_test_done = false;

/* Ethernet event state */
static struct net_mgmt_event_callback link_callback;
static struct net_mgmt_event_callback address_callback;

static atomic_t link_came_up;
static atomic_t link_went_down;
static atomic_t address_arrived;

/* Ethernet: display the configured IPv4 address */
static void print_ethernet_address(struct net_if *iface)
{
    char buffer[NET_IPV4_ADDR_LEN];
    struct net_if_ipv4 *ipv4 = iface->config.ip.ipv4;

    if (ipv4 == NULL) {
        printk("Ethernet: no IPv4 configuration yet\n");
        return;
    }

    for (int i = 0; i < NET_IF_MAX_IPV4_ADDR; ++i) {
        struct net_if_addr *unicast =
            &ipv4->unicast[i].ipv4;

        if (!unicast->is_used ||
            unicast->addr_type != NET_ADDR_MANUAL) {
            continue;
        }

        printk("Ethernet IP: %s\n",
               net_addr_ntop(
                   AF_INET,
                   &unicast->address.in_addr,
                   buffer,
                   sizeof(buffer)));
        return;
    }

    printk("Ethernet: static IPv4 address not found\n");
}

/*
 * Keep callbacks short.
 * The main thread will print the event messages.
 */
static void on_link_event(
    struct net_mgmt_event_callback *cb,
    uint64_t event,
    struct net_if *iface)
{
    ARG_UNUSED(cb);
    ARG_UNUSED(iface);

    if (event == NET_EVENT_IF_UP) {
        atomic_set(&link_came_up, 1);
    } else if (event == NET_EVENT_IF_DOWN) {
        atomic_set(&link_went_down, 1);
    }
}

static void on_address_event(
    struct net_mgmt_event_callback *cb,
    uint64_t event,
    struct net_if *iface)
{
    ARG_UNUSED(cb);
    ARG_UNUSED(iface);

    if (event == NET_EVENT_IPV4_ADDR_ADD) {
        atomic_set(&address_arrived, 1);
    }
}

/* Print Ethernet events from the main thread */
static void check_ethernet_events(struct net_if *iface)
{
    if (atomic_cas(&link_came_up, 1, 0)) {
        printk("Ethernet: interface UP\n");
    }

    if (atomic_cas(&link_went_down, 1, 0)) {
        printk("Ethernet: interface DOWN\n");
    }

    if (atomic_cas(&address_arrived, 1, 0)) {
        printk("Ethernet: IPv4 address added\n");
        print_ethernet_address(iface);
    }
}

/* Initialize the EQSP32 Ethernet interface */
static struct net_if *ethernet_init(void)
{
    if (!device_is_ready(
            DEVICE_DT_GET(DT_ALIAS(eqsp32_ethernet)))) {
        printk("Ethernet controller is not ready\n");
        return NULL;
    }

    struct net_if *iface = net_if_get_default();

    if (iface == NULL) {
        printk("No Ethernet network interface found\n");
        return NULL;
    }

    net_mgmt_init_event_callback(
        &link_callback,
        on_link_event,
        NET_EVENT_IF_UP | NET_EVENT_IF_DOWN);

    net_mgmt_add_event_callback(&link_callback);

    net_mgmt_init_event_callback(
        &address_callback,
        on_address_event,
        NET_EVENT_IPV4_ADDR_ADD);

    net_mgmt_add_event_callback(&address_callback);

    /* Configure a static address for the direct PC-to-PLC cable. */
    struct in_addr address;
    struct in_addr netmask;

    if (net_addr_pton(AF_INET, "192.168.50.2", &address) < 0 ||
        net_addr_pton(AF_INET, "255.255.255.0", &netmask) < 0) {
        printk("Ethernet: invalid static IPv4 configuration\n");
        return NULL;
    }

    if (net_if_ipv4_addr_add(iface, &address, NET_ADDR_MANUAL, 0) == NULL) {
        printk("Ethernet: failed to add static IPv4 address\n");
        return NULL;
    }

    net_if_ipv4_set_netmask_by_addr(iface, &address, &netmask);
    printk("Ethernet: static IP 192.168.50.2/24 configured\n");
    print_ethernet_address(iface);

    return iface;
}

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

/* Print an encoded Sparkplug B payload as hexadecimal */
static void print_sparkplug_hex(size_t length)
{
    for (size_t i = 0; i < length; i++) {
        printk("%02X", sparkplug_buffer[i]);
    }

    printk("\n");
}

/*
 * Local Sparkplug B encoding test.
 *
 * Timestamp 0 is deliberately used as a placeholder.
 * These messages must not be published to MQTT.
 */
static void test_sparkplug(
    uint16_t value1,
    uint16_t value2)
{
    const uint64_t timestamp_ms = 0;
    size_t encoded_size;

    if (!nbirth_test_done) {
        encoded_size = sparkplug_encode_nbirth(
            value1,
            value2,
            timestamp_ms,
            0,
            sparkplug_buffer,
            sizeof(sparkplug_buffer));

        if (encoded_size == 0) {
            printk("NBIRTH encoding failed\n");
            return;
        }

        printk("NBIRTH encoded: %u bytes\n",
               (unsigned int)encoded_size);

        printk("NBIRTH HEX: ");
        print_sparkplug_hex(encoded_size);

        nbirth_test_done = true;
        sparkplug_seq = 1;
    }

    encoded_size = sparkplug_encode(
        value1,
        value2,
        timestamp_ms,
        sparkplug_seq,
        sparkplug_buffer,
        sizeof(sparkplug_buffer));

    if (encoded_size == 0) {
        printk("Sparkplug B DATA encoding failed\n");
        return;
    }

    printk(
        "Sparkplug B DATA encoded: %u bytes, seq=%u\n",
        (unsigned int)encoded_size,
        (unsigned int)sparkplug_seq);

    printk("Sparkplug B DATA HEX: ");
    print_sparkplug_hex(encoded_size);

    sparkplug_seq++;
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
        printk("RS485 transmit error: %d\n", ret);
        return;
    }

    ret = receive_response(response);

    if (ret != 0) {
        printk("Modbus timeout: no complete response\n");
        return;
    }

    uint16_t received_crc =
        (uint16_t)response[7] |
        ((uint16_t)response[8] << 8);

    uint16_t calculated_crc =
        modbus_crc(response, 7);

    if (received_crc != calculated_crc) {
        printk("Modbus CRC error\n");
        return;
    }

    if (response[0] != MODBUS_SLAVE_ID ||
        response[1] != 0x03 ||
        response[2] != 4) {
        printk("Unexpected Modbus response\n");
        return;
    }

    uint16_t value1 =
        ((uint16_t)response[3] << 8) |
        response[4];

    uint16_t value2 =
        ((uint16_t)response[5] << 8) |
        response[6];

    printk(
        "Modbus OK: register 0 = %u, register 1 = %u\n",
        value1,
        value2);

    test_sparkplug(value1, value2);
}

int main(void)
{
    printk(
        "\nEQSP32 Modbus RTU + Sparkplug B + Ethernet starting...\n");

    int ret = eqsp32_init();

    if (ret != 0 || !eqsp32_is_ready()) {
        printk(
            "EQSP32 initialization failed: %d\n",
            ret);
        return -EIO;
    }

    if (!device_is_ready(field_uart)) {
        printk("Field UART is not ready\n");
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
        printk(
            "UART configuration failed: %d\n",
            ret);
        return ret;
    }

    ret = eqsp32_get_pin(
        EQSP32_PIN_RS485_EN,
        &rs485_dir);

    if (ret != 0) {
        printk(
            "RS485 pin acquisition failed: %d\n",
            ret);
        return ret;
    }

    ret = gpio_pin_configure_dt(
        &rs485_dir.gpio,
        GPIO_OUTPUT_INACTIVE);

    if (ret != 0) {
        printk(
            "RS485 direction configuration failed: %d\n",
            ret);
        return ret;
    }

    printk("RS485 ready: 9600 baud, 8N1\n");
    printk("Modbus slave ID: 1\n");
    printk("Reading two holding registers every 10 seconds\n");

    /* Start Ethernet with a static IPv4 address */
    struct net_if *ethernet_iface = ethernet_init();

    if (ethernet_iface == NULL) {
        printk("Ethernet initialization failed\n");
        return -ENODEV;
    }

    printk("NBIRTH and DATA local encoding tests enabled\n");

    while (true) {
        check_ethernet_events(ethernet_iface);
        poll_modbus();
        check_ethernet_events(ethernet_iface);

        k_msleep(MODBUS_POLL_MS);
    }

    return 0;
}
