cmake_minimum_required(VERSION 3.20)
project(istcal LANGUAGES CXX)

# istcal and istgui run on the team's Windows PCs only: Bluetooth and HTTPS go
# through WinRT, USB through the Win32 serial API, the window through Win32 and
# Direct3D 11. Build with MSVC (host\build.cmd sets it up).
if(NOT MSVC)
  message(FATAL_ERROR "istcal builds with MSVC on Windows only: run host\build.cmd")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_compile_options(/permissive- /utf-8 /EHsc /Zc:__cplusplus /bigobj)
add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)

# Warnings for our own code (not for Dear ImGui).
function(ist_warnings target)
  target_compile_options(${target} PRIVATE /W4)
endfunction()

add_library(ist STATIC
  src/app.cpp
  src/cbor.cpp
  src/cli.cpp
  src/devices.cpp
  src/scenes.cpp
  src/json.cpp
  src/link.cpp
  src/link_ble.cpp
  src/link_serial.cpp
  src/mcuboot.cpp
  src/ota.cpp
  src/protocol.cpp
  src/sim.cpp
  src/sha256.cpp
  src/smp.cpp
  src/smp_ble.cpp
  src/smp_sim.cpp
  src/solve.cpp
  src/upload.cpp
  src/util.cpp)
target_include_directories(ist PUBLIC src)
ist_warnings(ist)
# setupapi: the COM port list; windowsapp: WinRT (Bluetooth LE, HTTPS).
target_link_libraries(ist PUBLIC setupapi windowsapp)

add_executable(istcal src/main.cpp)
target_link_libraries(istcal PRIVATE ist)
ist_warnings(istcal)

# The GUI's worker and state: no GUI toolkit, so the tests use it too.
add_library(istgui_core STATIC gui/controller.cpp gui/ota_worker.cpp)
target_include_directories(istgui_core PUBLIC gui)
target_link_libraries(istgui_core PUBLIC ist)
ist_warnings(istgui_core)

enable_testing()
add_executable(ist_tests
  tests/test_main.cpp
  tests/test_protocol.cpp
  tests/test_solve.cpp
  tests/test_link.cpp
  tests/test_end_to_end.cpp
  tests/test_devices.cpp
  tests/test_scenes.cpp
  tests/test_gui.cpp
  tests/test_ota.cpp)
target_link_libraries(ist_tests PRIVATE istgui_core)
ist_warnings(ist_tests)
add_test(NAME ist_tests COMMAND ist_tests)

# ---- istgui: the window (Dear ImGui on Win32 + Direct3D 11) ----
option(IST_GUI "build istgui, the window" ON)
set(IST_IMGUI_DIR "" CACHE PATH "a Dear ImGui source tree to use instead of downloading it")

if(IST_GUI)
  if(IST_IMGUI_DIR)
    set(imgui_SOURCE_DIR "${IST_IMGUI_DIR}")
  else()
    include(FetchContent)
    FetchContent_Declare(imgui
      URL https://github.com/ocornut/imgui/archive/refs/tags/v1.91.9b.tar.gz
      URL_HASH SHA256=8e1bbc76c71d74fef2fb85db7e7ca8eba13d6a86623c54992b60162db554ffdb
      DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
    FetchContent_MakeAvailable(imgui)
  endif()
  set(_im "${imgui_SOURCE_DIR}")
  add_library(imgui STATIC
    ${_im}/imgui.cpp ${_im}/imgui_draw.cpp ${_im}/imgui_tables.cpp ${_im}/imgui_widgets.cpp
    ${_im}/misc/cpp/imgui_stdlib.cpp)
  target_include_directories(imgui PUBLIC ${_im} ${_im}/backends)
  target_sources(imgui PRIVATE ${_im}/backends/imgui_impl_win32.cpp ${_im}/backends/imgui_impl_dx11.cpp)
  target_link_libraries(imgui PUBLIC d3d11 dxgi d3dcompiler dwmapi comdlg32)

  add_executable(istgui gui/ui.cpp gui/ota_window.cpp gui/main_win32.cpp)
  target_link_libraries(istgui PRIVATE istgui_core imgui)
  ist_warnings(istgui)
  # A window, no console; main() stays the entry point.
  set_target_properties(istgui PROPERTIES WIN32_EXECUTABLE ON)
  target_link_options(istgui PRIVATE /ENTRY:mainCRTStartup)
endif()
