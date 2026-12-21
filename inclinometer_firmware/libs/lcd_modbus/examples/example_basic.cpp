/**
 * @file example_basic.cpp
 * @brief Basic example using LcdModbusDisplay library
 *
 * Demonstrates how to use the library in your firmware.
 * Build: mkdir build && cd build && cmake .. && make
 * Run:   sudo ./lcd_example
 */

#include "lcd_modbus_display.h"

#include <cstdio>
#include <csignal>
#include <chrono>
#include <thread>

static volatile bool running = true;

void signal_handler(int) { running = false; }

int main()
{
    signal(SIGINT, signal_handler);
    signal(SIGTERM, signal_handler);

    // --- Configuration ---
    DisplayConfig config;
    config.serial_port = "/dev/ttyO4";   // UART4 (P9_13 TX, P9_11 RX)
    config.baudrate    = 38400;
    config.slave_id    = 3;
    config.gpio_de_pin = 115;            // P9_27 for DE control (-1 to disable)
    config.inter_frame_ms = 100;         // 100ms between frames
    config.debug       = false;

    // --- Initialize ---
    LcdModbusDisplay display;

    if (!display.init(config)) {
        fprintf(stderr, "Failed to init display: %s\n", display.getLastError().c_str());
        return 1;
    }

    printf("Display connected on %s (slave %d)\n", config.serial_port.c_str(), config.slave_id);

    // --- Example 1: Send all data at once ---
    {
        DisplayData data;
        data.id_char1 = 'C';
        data.id_char2 = 'E';
        data.id_number = 2007;
        data.pitch_x10 = 55;       // +5.5 degrees
        data.roll_x10 = -32;       // -3.2 degrees
        data.incline_x10 = 20;     // 2.0 degrees
        data.event = 0;
        data.day = 22;
        data.month = 7;
        data.year = 2025;
        data.hour = 10;
        data.minute = 50;
        data.seconds = 30;
        data.hourmeter_hours = 99999;

        if (display.sendData(data)) {
            printf("[OK] Full data sent\n");
        } else {
            printf("[ERR] %s\n", display.getLastError().c_str());
        }
    }

    std::this_thread::sleep_for(std::chrono::seconds(2));

    // --- Example 2: Update only angles (faster, less bus traffic) ---
    int count = 0;
    while (running && count < 10) {
        int16_t pitch = (count * 10) - 50;  // -50 to +40 (x10 = -5.0 to +4.0 deg)
        int16_t roll = count * 5;            // 0 to 45 (x10 = 0 to 4.5 deg)
        uint16_t incline = count * 20;       // 0 to 180 (x10 = 0 to 18.0 deg)

        if (display.sendAngleData(pitch, roll, incline)) {
            printf("[OK] Angles: pitch=%.1f roll=%.1f incline=%.1f\n",
                   pitch / 10.0, roll / 10.0, incline / 10.0);
        }

        std::this_thread::sleep_for(std::chrono::seconds(1));
        count++;
    }

    // --- Example 3: Update date/time ---
    if (running) {
        display.sendDateTime(15, 3, 2025, 14, 30, 0);
        printf("[OK] DateTime updated\n");
    }

    // --- Example 4: Update hourmeter ---
    if (running) {
        display.sendHourmeter(12345);
        printf("[OK] Hourmeter: 12345 hrs\n");
    }

    // --- Cleanup ---
    display.close();
    printf("Done.\n");

    return 0;
}
