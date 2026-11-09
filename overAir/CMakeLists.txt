cmake_minimum_required(VERSION 3.28.0)
# overAir: Bluetooth LE over-the-air firmware update demo for the nRF52832.
#
# Based on the Zephyr mcumgr smp_svr sample.
#
# Copyright (c) 2017 Open Source Foundries Limited
#
# SPDX-License-Identifier: Apache-2.0

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(overAir)

zephyr_include_directories(config)

target_sources(app PRIVATE src/main.c src/fleet_management.c)
target_sources_ifdef(CONFIG_MCUMGR_TRANSPORT_BT app PRIVATE src/bluetooth.c)
