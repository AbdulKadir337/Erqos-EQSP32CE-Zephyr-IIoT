cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})

project(eqsp32_modbus_gateway)

# Modular application source files
target_sources(app PRIVATE
    src/main.c
    src/modbus.c
    src/network.c
    src/mqtt_client.c
    src/sparkplug_encoder.c
    src/sparkplug_b.pb.c
)

target_include_directories(app PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${ZEPHYR_BINARY_DIR}/include/generated
)

# Generate the embedded TLS CA certificate
generate_inc_file_for_target(
    app
    ${CMAKE_CURRENT_SOURCE_DIR}/src/ca.crt
    ${ZEPHYR_BINARY_DIR}/include/generated/ca.crt.inc
)
