# Erqos EQSP32CE – Zephyr RTOS IIoT Gateway

<p align="center">
  <img src="docs/eqsp32ce" alt="Erqos EQSP32CE PLC" width="550">
</p>

Firmware for the **Erqos EQSP32CE** controller built on **Zephyr RTOS**. Reads field registers via **Modbus RTU** (RS-485) and sends **Sparkplug B v1.0** telemetry over **MQTT with TLS** on wired Ethernet.

## Core Architecture

* **Controller & OS:** **Erqos EQSP32CE** industrial PLC running **Zephyr RTOS**.
* **Networking & Clock:** Onboard W5500 Ethernet with static IPv4 and **SNTP** time sync for accurate Sparkplug B timestamps.
* **Security:** **Mbed TLS** (ECDHE, ECDSA/RSA, AES-128-GCM-SHA256) with X.509 certificate verification.
* **Field Polling:** Dedicated RTOS thread reading Modbus holding registers over RS-485 (9600 baud, 8N1) every **10 seconds**, using CRC-16 checks and `k_msgq` queues.
* **Sparkplug B v1.0:** Builds `NBIRTH`, `NDATA`, and `NDEATH` payloads and decodes `NCMD` Rebirth messages.
* **Resilience:** Hardware watchdog (`CONFIG_WATCHDOG`), reboot handling (`CONFIG_REBOOT`), and reconnect logic aligned with **IEC 62443** and **CRA** practices.

## Repository Layout

```text
├── CMakeLists.txt
├── prj.conf
├── README.md
├── docs/
│   └── eqsp32ce
└── src/
    ├── main.c
    ├── modbus.c
    ├── modbus.h
    ├── network.c
    ├── network.h
    ├── sparkplug_encoder.h
    └── mqtt_credentials.h
```

## Quick Start

1. **Credentials:** Add your MQTT broker login in `src/mqtt_credentials.h` (keep real secrets out of Git).
2. **IPv4 Config:** Adjust the static IP (`192.168.137.2/24`) and gateway (`192.168.137.1`) in `src/network.c` as needed.
3. **RS-485 Wiring:** Wire your Modbus slave (**ID 1**, **9600 baud**, **8N1**) to `TxD 485A` and `RxD 485B`.
4. **Build:** Compile and flash using Zephyr's `west` tool for your EQSP32CE target.
