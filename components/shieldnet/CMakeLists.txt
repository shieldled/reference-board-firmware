# Copyright (c) 2025-2026 BlackShield LDA
# SPDX-License-Identifier: Apache-2.0
#
# libshieldnet (device role) as an ESP-IDF component. The library is the
# libshieldnet submodule; its source lists come from its shieldnet.cmake.
set(SHIELDNET_DIR ${CMAKE_CURRENT_LIST_DIR}/libshieldnet)
if(NOT EXISTS ${SHIELDNET_DIR}/shieldnet.cmake)
    message(FATAL_ERROR "libshieldnet is missing: run `git submodule update --init`")
endif()
include(${SHIELDNET_DIR}/shieldnet.cmake)

idf_component_register(
    SRCS
        ${SHIELDNET_SOURCES}
        ${SHIELDNET_VENDOR_SOURCES}
        ${SHIELDNET_ROOT}/port/shieldnet_os_freertos.c
    INCLUDE_DIRS
        ${SHIELDNET_INCLUDE_DIRS}
    PRIV_INCLUDE_DIRS
        ${SHIELDNET_ROOT}/src
    REQUIRES libsodium
    PRIV_REQUIRES esp_timer freertos log
)

# Route the library's logging through ESP_LOG. Overridable constants are set
# here, PUBLIC, so every translation unit (the firmware's ops included) sees the
# same value (libshieldnet README, "Integrator obligations"):
#   SN_SEND_QUEUE_MAX 6144: transport 11's value for a constrained board. The
#   device only sends small responses; inbound frames are bounded by rcv_wnd.
target_compile_definitions(${COMPONENT_LIB} PUBLIC SHIELDNET_LOG_ESP_IDF SN_SEND_QUEUE_MAX=6144)
