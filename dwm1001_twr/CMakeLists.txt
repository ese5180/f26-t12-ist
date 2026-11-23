cmake_minimum_required(VERSION 3.20.0)
# dwm1001_twr: the ranging firmware, one image per role (hub, anchor, tag).
#
# Shared OTA + Memfault layer; must be included before find_package(Zephyr).
# Pass -DFLEET=OFF together with --no-sysbuild for a cable-only dev build.
include(${CMAKE_CURRENT_LIST_DIR}/../fleet/fleet.cmake)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(dwm1001_twr)

# The radio is found through the uwb0 devicetree alias, set by
# boards/<board>.overlay. Fail here, with a clear message, on a board that
# has none, instead of naming boards in the code.
dt_alias(_twr_uwb0 PROPERTY "uwb0")
if(NOT DEFINED _twr_uwb0)
  message(FATAL_ERROR "dwm1001_twr: no 'uwb0' devicetree alias for board '${BOARD}'. "
                      "Add dwm1001_twr/boards/<board>.overlay pointing uwb0 at the DW1000 "
                      "(see boards/decawave_dwm1001_dev.overlay).")
endif()

# The role is a Kconfig choice (see Kconfig) so it reaches the app with and
# without sysbuild. Each role reports its own nRF Cloud Software Type, so it
# has its own OTA release track and a hub image is never offered to a tag.
if(CONFIG_TWR_ROLE_HUB)
  set(TWR_ROLE hub)
elseif(CONFIG_TWR_ROLE_ANCHOR)
  set(TWR_ROLE anchor)
elseif(CONFIG_TWR_ROLE_TAG)
  set(TWR_ROLE tag)
else()
  message(FATAL_ERROR "dwm1001_twr: no role selected")
endif()
message(STATUS "dwm1001_twr role: ${TWR_ROLE}")
set(FLEET_SOFTWARE_TYPE "ist-${TWR_ROLE}")

target_include_directories(app PRIVATE src vendor/decadriver)
target_sources(app PRIVATE
  src/main.c
  src/uwb_radio.c
  src/uwb_node.c
  src/dw_port.c
  vendor/decadriver/deca_device.c
  vendor/decadriver/deca_params_init.c)
if(CONFIG_TWR_ROLE_HUB)
  target_sources(app PRIVATE src/hub.c)
endif()
if(CONFIG_TWR_GUIDE)
  target_sources(app PRIVATE src/leds.c)
endif()
if(CONFIG_TWR_MOTION AND CONFIG_TWR_ROLE_TAG)
  target_sources(app PRIVATE src/motion.c)
endif()
if(CONFIG_TWR_GUIDE_MARK_BUTTON)
  target_sources(app PRIVATE src/mark_button.c)
endif()
if(CONFIG_TWR_HUB_BLE)
  target_sources(app PRIVATE src/hub_ble.c)
endif()
fleet_add_to_app()
