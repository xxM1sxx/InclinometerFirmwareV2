cmake_minimum_required(VERSION 3.13)
project(wt61_single_library LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(wt61_single
    src/wt61.cpp
    src/platform/serial/serial_port.cpp
    src/modules/wt61/wt61_commands.cpp
    src/modules/wt61/wt61_parser.cpp
    src/modules/wt61/wt61_protocol.cpp
)

target_include_directories(wt61_single PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(wt61_single PRIVATE -Wall -Wextra -Wpedantic)
endif()

option(WT61_SINGLE_BUILD_EXAMPLE "Build WT61 single library example" ON)

if(WT61_SINGLE_BUILD_EXAMPLE)
    add_executable(wt61_single_example
        examples/wt61_library_example.cpp
    )

    target_link_libraries(wt61_single_example PRIVATE
        wt61_single
    )
endif()
