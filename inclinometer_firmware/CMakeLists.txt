cmake_minimum_required(VERSION 3.13)

project(qimtronics_inclinometer_firmware LANGUAGES C CXX)

# Cross-compile BeagleBone: cmake -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/beaglebone-gcc.cmake ...
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

option(INCLINO_SANITIZE "ASan+UBSan dev build" OFF)

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(INCLINOMETER_BUILD_WT61_EXAMPLE "Build copied WT61 example program" OFF)

set(WT61_SINGLE_BUILD_EXAMPLE ${INCLINOMETER_BUILD_WT61_EXAMPLE} CACHE BOOL "" FORCE)
add_subdirectory(libs/wt61_single)

# LCD Modbus Display library
add_subdirectory(libs/lcd_modbus)

add_library(vimo_gpio STATIC
    libs/vimo_gpio/vimo_gpio.c
    libs/vimo_gpio/vimo_adc.c
)

target_include_directories(vimo_gpio PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/libs/vimo_gpio
)

add_executable(inclinometer_fw
    src/main.cpp
    src/merge_logic.cpp
    src/digital_outputs.cpp
    src/traveling_input.cpp
    src/traveling_logger.cpp
    src/tilt_logger.cpp
    src/log_rotation.cpp
    src/mqtt_publisher.cpp
    src/mqtt_outbox.cpp
    src/database.cpp
)

target_include_directories(inclinometer_fw PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(inclinometer_fw PRIVATE
    wt61_single
    vimo_gpio
    lcd_modbus_display
    sqlite3
    mosquitto
    pthread
)

if(UNIX AND NOT APPLE)
    target_link_libraries(inclinometer_fw PRIVATE rt)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(inclinometer_fw PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(INCLINO_SANITIZE)
    target_compile_options(inclinometer_fw PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(inclinometer_fw PRIVATE -fsanitize=address,undefined)
endif()

set(INCLINO_GIT_HASH "")
find_package(Git QUIET)
if(GIT_FOUND)
    execute_process(COMMAND ${GIT_EXECUTABLE} rev-parse --short HEAD
        WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
        OUTPUT_VARIABLE _git_hash OUTPUT_STRIP_TRAILING_WHITESPACE
        RESULT_VARIABLE _git_rc ERROR_QUIET)
    if(_git_rc EQUAL 0 AND _git_hash)
        set(INCLINO_GIT_HASH "${_git_hash}")
    endif()
endif()
# Tanpa git (mis. build dari tarball di board): jangan tempel sufiks, versi tetap "1.1.0".
if(INCLINO_GIT_HASH)
    target_compile_definitions(inclinometer_fw PRIVATE FIRMWARE_GIT_HASH=${INCLINO_GIT_HASH})
endif()

install(TARGETS inclinometer_fw
    RUNTIME DESTINATION bin
)
