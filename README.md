# Erqos EQSP32CE – Zephyr RTOS Industrial IoT Gateway

<p align="center">
  <img src="docs/DIN-BILLEDFIL.png" alt="Erqos EQSP32CE Industrial IoT PLC" width="550">
</p>

Industrial IoT firmware developed for the **Erqos EQSP32CE** PLC running **Zephyr RTOS**. The system collects field data via **Modbus RTU** over RS-485 and securely transmits telemetry to a cloud IoT platform using **MQTT (Sparkplug B v1.0)** over **Ethernet with TLS**.

## System Requirements & Architecture

This implementation addresses the core operational and security requirements for reliable industrial communication:

* **Hardware & RTOS:** Built for the **Erqos EQSP32CE** ESP32-based industrial controller running **Zephyr RTOS**.
* **Wired Ethernet & Time Sync:** Uses the onboard W5500 Ethernet controller with static IPv4 configuration and **SNTP** clock synchronization for accurate Sparkplug B timestamps.
* **TLS Encrypted Transport:** Configured with **Mbed TLS** (ECDHE, ECDSA/RSA, AES-128-GCM-SHA256) and X.509 certificate validation for encrypted MQTT communication.
* **Modbus RTU Data Acquisition:** Independent RTOS thread polling Modbus slave holding registers over RS-485 (9600 baud, 8N1) every **10 seconds** with CRC-16 verification and thread-safe message queues (`k_msgq`).
* **Sparkplug B v1.0 Payload Encoding:** Encodes `NBIRTH`, `NDATA`, and `NDEATH` (Last Will) messages and handles `NCMD` Rebirth commands.
* **Reliability & Recovery:** Watchdog timer (`CONFIG_WATCHDOG`), reboot support (`CONFIG_REBOOT`), and automatic network/MQTT reconnection handling designed with **IEC 62443** and **EU Cyber Resilience Act (CRA)** principles in mind.

## Project Structure

```text
├── CMakeLists.txt
├── prj.conf                   # Zephyr Kconfig (W5500 Ethernet, Mbed TLS, SNTP, MQTT, Modbus, Watchdog)
├── README.md
├── docs/
│   └── DIN-BILLEDFIL.png      # Erqos EQSP32CE hardware overview
└── src/
    ├── main.c                 # Application entry point
    ├── modbus.c               # RS-485 UART setup, CRC-16, and 10s polling thread
    ├── modbus.h
    ├── network.c              # W5500 Ethernet initialization, IPv4, and SNTP sync
    ├── network.h
    ├── sparkplug_encoder.h    # Sparkplug B v1.0 payload encoder/decoder interface
    └── mqtt_credentials.h     # Broker authentication template
```

## Getting Started

1. **Configure Credentials:** Open `src/mqtt_credentials.h` and enter your cloud MQTT broker username and password (ensure real credentials are excluded from version control).
2. **Network Settings:** Update the static IPv4 address (`192.168.137.2/24`) and gateway (`192.168.137.1`) in `src/network.c` to match your network environment.
3. **Modbus Slave:** Connect your RS-485 Modbus RTU slave (configured to **Slave ID 1**, **9600 baud**, **8N1**) to the EQSP32CE serial terminals (`TxD 485A` / `RxD 485B`).
4. **Build & Flash:** Compile and flash the firmware using the Zephyr `west` build system targeting the EQSP32CE board.
