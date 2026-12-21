#include <errno.h>
#include <time.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/clock.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/net_ip.h>
#include <zephyr/net/net_mgmt.h>
#include <zephyr/net/sntp.h>

#include "network.h"
LOG_MODULE_REGISTER(app_network, LOG_LEVEL_INF);

#define SNTP_SERVER "162.159.200.1"
#define SNTP_TIMEOUT_MS 5000U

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
        LOG_WRN("Ethernet: no IPv4 configuration yet");
        return;
    }

    for (int i = 0; i < NET_IF_MAX_IPV4_ADDR; ++i) {
        struct net_if_addr *unicast =
            &ipv4->unicast[i].ipv4;

        if (!unicast->is_used ||
            unicast->addr_type != NET_ADDR_MANUAL) {
            continue;
        }

        LOG_INF("Ethernet IP: %s",
               net_addr_ntop(
                   AF_INET,
                   &unicast->address.in_addr,
                   buffer,
                   sizeof(buffer)));
        return;
    }

    LOG_WRN("Ethernet: static IPv4 address not found");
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
void check_ethernet_events(struct net_if *iface)
{
    if (atomic_cas(&link_came_up, 1, 0)) {
        LOG_INF("Ethernet: interface UP");
    }

    if (atomic_cas(&link_went_down, 1, 0)) {
        LOG_WRN("Ethernet: interface DOWN");
    }

    if (atomic_cas(&address_arrived, 1, 0)) {
        LOG_INF("Ethernet: IPv4 address added");
        print_ethernet_address(iface);
    }
}

/* Initialize the EQSP32 Ethernet interface */
struct net_if *app_ethernet_init(void)
{
    if (!device_is_ready(
            DEVICE_DT_GET(DT_ALIAS(eqsp32_ethernet)))) {
        LOG_ERR("Ethernet controller is not ready");
        return NULL;
    }

    struct net_if *iface = net_if_get_default();

    if (iface == NULL) {
        LOG_ERR("No Ethernet network interface found");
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

    if (net_addr_pton(AF_INET, "192.168.137.2", &address) < 0 ||
        net_addr_pton(AF_INET, "255.255.255.0", &netmask) < 0) {
        LOG_ERR("Ethernet: invalid static IPv4 configuration");
        return NULL;
    }

    if (net_if_ipv4_addr_add(iface,
    &((struct in_addr){ .s4_addr = { 192, 168, 137, 2 } }),
    NET_ADDR_MANUAL, 0) == NULL) {
    LOG_ERR("Ethernet: failed to add static IPv4 address");
    return NULL;
    }

    net_if_ipv4_set_netmask_by_addr(iface, &address, &netmask);
    net_if_ipv4_set_gw(iface, &((struct in_addr){ .s4_addr = { 192, 168, 137, 1 } }));
    LOG_INF("Ethernet: static IP 192.168.137.2/24 configured");
    print_ethernet_address(iface);

    return iface;
}

/* Synchronize the system clock using SNTP */
int synchronize_clock(void)
{
    struct sntp_time sntp_time;
    struct timespec ts;

    LOG_INF("SNTP: synchronizing clock...");

    int ret = sntp_simple(
        SNTP_SERVER,
        SNTP_TIMEOUT_MS,
        &sntp_time);

    if (ret != 0) {
        LOG_ERR("SNTP: synchronization failed: %d", ret);
        return ret;
    }

    ts.tv_sec = (time_t)sntp_time.seconds;
    ts.tv_nsec = 0;

    ret = sys_clock_settime(SYS_CLOCK_REALTIME, &ts);

    if (ret != 0) {
        LOG_ERR("SNTP: setting system clock failed");
        return -errno;
    }

    LOG_INF("SNTP: clock synchronized successfully");

    return 0;
}


