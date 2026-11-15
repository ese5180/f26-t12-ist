cmake_minimum_required(VERSION 3.20)
project(istcal LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8 /EHsc /Zc:__cplusplus /bigobj)
  add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
else()
  add_compile_options(-Wall -Wextra)
endif()

add_library(ist STATIC
  src/app.cpp
  src/cli.cpp
  src/json.cpp
  src/link.cpp
  src/link_ble.cpp
  src/link_serial.cpp
  src/protocol.cpp
  src/sim.cpp
  src/solve.cpp
  src/util.cpp)
target_include_directories(ist PUBLIC src)

if(WIN32)
  target_link_libraries(ist PUBLIC setupapi)
  # Bluetooth through WinRT needs MSVC and the Windows SDK's C++/WinRT headers.
  if(MSVC)
    target_compile_definitions(ist PRIVATE IST_HAVE_WINRT)
    target_link_libraries(ist PUBLIC windowsapp)
  endif()
else()
  find_package(Threads REQUIRED)
  target_link_libraries(ist PUBLIC Threads::Threads)
endif()

add_executable(istcal src/main.cpp)
target_link_libraries(istcal PRIVATE ist)

enable_testing()
add_executable(ist_tests
  tests/test_main.cpp
  tests/test_protocol.cpp
  tests/test_solve.cpp
  tests/test_link.cpp
  tests/test_end_to_end.cpp)
target_link_libraries(ist_tests PRIVATE ist)
add_test(NAME ist_tests COMMAND ist_tests)
