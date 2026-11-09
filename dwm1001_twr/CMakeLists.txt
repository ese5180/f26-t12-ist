cmake_minimum_required(VERSION 3.20.0)
# Shared OTA + Memfault layer; must be included before find_package(Zephyr).
# Pass -DFLEET=OFF together with --no-sysbuild for a cable-only dev build.
include(${CMAKE_CURRENT_LIST_DIR}/../fleet/fleet.cmake)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(dwm1001_twr)
# The role is a Kconfig choice so it reaches the app with and without sysbuild:
# -DCONFIG_TWR_ROLE_RESPONDER=y selects the responder.
if(CONFIG_TWR_ROLE_INITIATOR)
  target_compile_definitions(app PRIVATE TWR_INITIATOR=1)
  set(FLEET_SOFTWARE_TYPE "invisible-spike-tape-initiator")
else()
  target_compile_definitions(app PRIVATE TWR_INITIATOR=0)
  set(FLEET_SOFTWARE_TYPE "invisible-spike-tape-responder")
endif()
target_include_directories(app PRIVATE src vendor/decadriver)
target_sources(app PRIVATE src/main.c src/dw_port.c
  vendor/decadriver/deca_device.c vendor/decadriver/deca_params_init.c)
fleet_add_to_app()
