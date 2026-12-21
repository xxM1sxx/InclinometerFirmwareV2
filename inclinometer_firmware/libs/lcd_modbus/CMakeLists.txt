cmake_minimum_required(VERSION 3.10)
project(lcd_modbus_lib LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# libmodbus sources (bundled)
set(LIBMODBUS_DIR "${CMAKE_CURRENT_SOURCE_DIR}/libmodbus")

add_library(modbus STATIC
    ${LIBMODBUS_DIR}/modbus.c
    ${LIBMODBUS_DIR}/modbus-data.c
    ${LIBMODBUS_DIR}/modbus-rtu.c
)
target_include_directories(modbus PUBLIC ${LIBMODBUS_DIR})
target_compile_definitions(modbus PRIVATE _POSIX_C_SOURCE=199309L)

# LCD Modbus Display library
add_library(lcd_modbus_display STATIC
    src/lcd_modbus_display.cpp
)
target_include_directories(lcd_modbus_display PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(lcd_modbus_display PUBLIC modbus)

# Example application (only when built standalone)
option(LCD_MODBUS_BUILD_EXAMPLE "Build LCD Modbus example" OFF)
if(LCD_MODBUS_BUILD_EXAMPLE)
    add_executable(lcd_example examples/example_basic.cpp)
    target_link_libraries(lcd_example PRIVATE lcd_modbus_display)
endif()
