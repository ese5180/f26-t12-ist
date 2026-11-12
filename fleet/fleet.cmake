# Shared OTA + Memfault fleet-management layer for apps on the DWM1001-DEV
# (Zephyr board decawave_dwm1001_dev), the only supported target.
#
# Usage in an application CMakeLists.txt:
#
#   include(${CMAKE_CURRENT_LIST_DIR}/../fleet/fleet.cmake)  # before find_package
#   find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
#   project(my_app)
#   fleet_add_to_app()                                        # after project
#
# Every image shipped over the air must be built with FLEET=ON (the default):
# it carries the MCUmgr BLE transport that receives the next update, the
# Memfault SDK, and the coredump partition. Pass -DFLEET=OFF (with
# --no-sysbuild) for a cable-flashed development build without any of it.
#
# Optional: set FLEET_SOFTWARE_TYPE before fleet_add_to_app() to give the app
# its own Memfault release track (default "invisible-spike-tape").
#
# SPDX-License-Identifier: Apache-2.0

if(NOT DEFINED FLEET)
  set(FLEET ON)
endif()

set(FLEET_DIR ${CMAKE_CURRENT_LIST_DIR})

# The DWM1001-DEV is the only target: fleet.overlay and the slot-size trims
# assume its flash layout. Checked here, before find_package(Zephyr) parses
# the devicetree, so a wrong board gets this message instead of a DTS error.
# Under sysbuild the image learns its board from the sysbuild cache later on.
if(DEFINED BOARD)
  set(_fleet_board ${BOARD})
elseif(DEFINED SYSBUILD_CACHE AND EXISTS "${SYSBUILD_CACHE}")
  file(STRINGS "${SYSBUILD_CACHE}" _fleet_board REGEX "^BOARD:STRING=")
  string(REGEX REPLACE "^BOARD:STRING=" "" _fleet_board "${_fleet_board}")
else()
  set(_fleet_board $ENV{BOARD})
endif()
if(NOT _fleet_board MATCHES "^decawave_dwm1001_dev(/|$)")
  message(FATAL_ERROR "Only the DWM1001-DEV is supported: build with board "
                      "target decawave_dwm1001_dev (got '${_fleet_board}').")
endif()

if(FLEET)
  list(APPEND EXTRA_CONF_FILE ${FLEET_DIR}/fleet.conf)
  list(APPEND EXTRA_DTC_OVERLAY_FILE ${FLEET_DIR}/fleet.overlay)
endif()

function(fleet_add_to_app)
  target_include_directories(app PRIVATE ${FLEET_DIR}/include)
  if(NOT FLEET)
    return()
  endif()

  # Memfault finds its user configuration files on the global include path.
  zephyr_include_directories(${FLEET_DIR}/config)

  if(NOT DEFINED FLEET_SOFTWARE_TYPE)
    set(FLEET_SOFTWARE_TYPE "invisible-spike-tape")
  endif()
  target_compile_definitions(app PRIVATE
    FLEET_ENABLED=1
    "FLEET_SOFTWARE_TYPE=\"${FLEET_SOFTWARE_TYPE}\"")

  target_sources(app PRIVATE
    ${FLEET_DIR}/src/fleet_management.c
    ${FLEET_DIR}/src/fleet_bluetooth.c
    ${FLEET_DIR}/src/fleet_calibration.c)
endfunction()
