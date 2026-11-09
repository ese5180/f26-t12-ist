cmake_minimum_required(VERSION 3.28.0)
# overAir: Bluetooth LE over-the-air firmware update demo for the nRF52832.
#
# Based on the Zephyr mcumgr smp_svr sample.
#
# Copyright (c) 2017 Open Source Foundries Limited
#
# SPDX-License-Identifier: Apache-2.0

# Shared OTA + Memfault layer; must be included before find_package(Zephyr).
include(${CMAKE_CURRENT_LIST_DIR}/../fleet/fleet.cmake)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(overAir)

target_sources(app PRIVATE src/main.c)
fleet_add_to_app()
