cmake_minimum_required(VERSION 3.20.0)
# overAir: the OTA bootloader app. Flashed once by cable together with
# MCUboot; it carries the fleet layer (Bluetooth SMP, Memfault, MDS), so every
# later image reaches the board over the air.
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

# Release track this board reports to nRF Cloud. Every board gets the same
# overAir build with the default "ist": its role comes with the first nRF
# Cloud update, a release of Software Type "ist" activated for the role's
# cohort (docs/guides/firmware-guide.md, Parts 2 and 4). A role's type can be
# forced, though the procedure does not use it:
#   -DoverAir_FLEET_SOFTWARE_TYPE=ist-hub     (sysbuild)
#   -DFLEET_SOFTWARE_TYPE=ist-hub             (--no-sysbuild)
#
# Under sysbuild, -D<image>_<VAR> does not reach the image's CMake cache: it is
# only in the sysbuild cache, which zephyr_get() reads. SYSBUILD LOCAL takes
# the overAir_ value first; for the main image it also accepts the unprefixed
# -DFLEET_SOFTWARE_TYPE. Without sysbuild it reads the ordinary cache value.
set(OVERAIR_SOFTWARE_TYPES
  ist
  ist-hub
  ist-anchor
  ist-tag)
zephyr_get(FLEET_SOFTWARE_TYPE SYSBUILD LOCAL)
if("${FLEET_SOFTWARE_TYPE}" STREQUAL "")
  set(FLEET_SOFTWARE_TYPE "ist")
endif()
if(NOT FLEET_SOFTWARE_TYPE IN_LIST OVERAIR_SOFTWARE_TYPES)
  string(REPLACE ";" ", " _types "${OVERAIR_SOFTWARE_TYPES}")
  message(FATAL_ERROR "overAir: unknown FLEET_SOFTWARE_TYPE '${FLEET_SOFTWARE_TYPE}'. "
                      "Use one of: ${_types}")
endif()
message(STATUS "overAir software type: ${FLEET_SOFTWARE_TYPE}")

target_sources(app PRIVATE src/main.c)
fleet_add_to_app()
