# Shared OTA + Memfault fleet-management layer.
#
# Usage in an application CMakeLists.txt:
#
#   include(${CMAKE_CURRENT_LIST_DIR}/../fleet/fleet.cmake)  # before find_package
#   find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
#   project(my_app)
#   set(FLEET_SOFTWARE_TYPE "my-app")                         # optional
#   fleet_add_to_app()                                        # after project
#
# Every image shipped over the air must be built with FLEET=ON (the default):
# it carries the MCUmgr BLE transport that receives the next update, the
# Memfault SDK, and the coredump partition. Pass -DFLEET=OFF (with
# --no-sysbuild) for a cable-flashed development build without any of it.
#
# FLEET_SOFTWARE_TYPE is the Memfault/nRF Cloud release track the image
# reports (default "ist"). An app may set it in its
# CMakeLists.txt, or it can come from the command line; under sysbuild the
# image only sees it with the image-name prefix, e.g.
# -DoverAir_FLEET_SOFTWARE_TYPE=ist-hub.
#
# Board layer: boards/<board>.overlay defines the coredump and settings
# partitions for the board being built. A board without one stops the build.
#
# SPDX-License-Identifier: Apache-2.0

if(NOT DEFINED FLEET)
  set(FLEET ON)
endif()

set(FLEET_DIR ${CMAKE_CURRENT_LIST_DIR})

if(FLEET)
  # Find the board before find_package(Zephyr) parses the devicetree, so a
  # board without a layer gets this message instead of a DTS error. Under
  # sysbuild the image learns its board from the sysbuild cache.
  if(DEFINED BOARD)
    set(_fleet_board ${BOARD})
  elseif(DEFINED SYSBUILD_CACHE AND EXISTS "${SYSBUILD_CACHE}")
    file(STRINGS "${SYSBUILD_CACHE}" _fleet_board REGEX "^BOARD:STRING=")
    string(REGEX REPLACE "^BOARD:STRING=" "" _fleet_board "${_fleet_board}")
  else()
    set(_fleet_board $ENV{BOARD})
  endif()

  # Name the layer like Zephyr's own boards/ overlays: the full target with
  # '/' turned into '_' (decawave_dwm1001_dev_nrf52832.overlay) first, then
  # the plain board name (decawave_dwm1001_dev.overlay).
  string(REPLACE "/" "_" _fleet_board_full "${_fleet_board}")
  string(REGEX REPLACE "/.*$" "" _fleet_board_name "${_fleet_board}")
  set(FLEET_BOARD_LAYER "")
  foreach(_name ${_fleet_board_full} ${_fleet_board_name})
    if(_name AND EXISTS "${FLEET_DIR}/boards/${_name}.overlay")
      set(FLEET_BOARD_LAYER "${FLEET_DIR}/boards/${_name}.overlay")
      break()
    endif()
  endforeach()
  if(NOT FLEET_BOARD_LAYER)
    message(FATAL_ERROR
      "fleet: no board layer for '${_fleet_board}'. Build with board target "
      "decawave_dwm1001_dev, or add fleet/boards/<board>.overlay for the new "
      "board (see fleet/README.md, Board layer). Builds with -DFLEET=OFF "
      "need no layer.")
  endif()

  list(APPEND EXTRA_CONF_FILE ${FLEET_DIR}/fleet.conf)
  list(APPEND EXTRA_DTC_OVERLAY_FILE ${FLEET_BOARD_LAYER} ${FLEET_DIR}/fleet.overlay)
endif()

function(fleet_add_to_app)
  target_include_directories(app PRIVATE ${FLEET_DIR}/include)
  if(NOT FLEET)
    message(STATUS "fleet: OFF (no MCUboot, OTA or Memfault in this image)")
    return()
  endif()

  # Memfault finds its user configuration files on the global include path.
  zephyr_include_directories(${FLEET_DIR}/config)

  if(NOT DEFINED FLEET_SOFTWARE_TYPE OR "${FLEET_SOFTWARE_TYPE}" STREQUAL "")
    set(FLEET_SOFTWARE_TYPE "ist")
  endif()
  if(NOT FLEET_SOFTWARE_TYPE MATCHES "^[A-Za-z0-9._-]+$")
    message(FATAL_ERROR "fleet: FLEET_SOFTWARE_TYPE '${FLEET_SOFTWARE_TYPE}' "
                        "may only contain letters, digits, '.', '_' and '-'.")
  endif()
  message(STATUS "fleet: software type ${FLEET_SOFTWARE_TYPE}, "
                 "board layer ${FLEET_BOARD_LAYER}")

  target_compile_definitions(app PRIVATE
    FLEET_ENABLED=1
    "FLEET_SOFTWARE_TYPE=\"${FLEET_SOFTWARE_TYPE}\"")

  target_sources(app PRIVATE
    ${FLEET_DIR}/src/fleet_management.c
    ${FLEET_DIR}/src/fleet_bluetooth.c
    ${FLEET_DIR}/src/fleet_calibration.c)
endfunction()
