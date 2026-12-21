# WT61 Single Library

Folder ini adalah library mandiri untuk membaca sensor WT61. Folder ini sudah membawa semua file yang dibutuhkan: serial port, protocol frame, parser, command, dan facade `wt61::Sensor`.

Artinya folder `wt61_single_library` bisa diberikan ke orang lain tanpa membawa folder aplikasi utama.

Program utama cukup include:

```cpp
#include "wt61.hpp"
```

## Example Interaktif

Example bawaan bisa dipakai user untuk coba-coba membaca semua data dan mengirim command.

Build dari folder `wt61_single_library`:

```bash
cmake -S . -B build
cmake --build build
```

Jalankan satu sensor:

```bash
./build/wt61_single_example /dev/ttyUSB0
```

Jalankan dua sensor:

```bash
./build/wt61_single_example /dev/ttyUSB0 /dev/ttyUSB1
```

Command saat program berjalan:

```text
help
all
z
z 1
z all
acc
acc all
h 0
v 1
quit
```

## Contoh Membaca Data Lengkap Dari Kode Sendiri

```cpp
#include "wt61.hpp"

#include <iostream>

int main() {
    wt61::Config config;
    config.device = "/dev/ttyUSB0";
    config.baudRate = 9600;

    wt61::Sensor sensor(config);
    sensor.open();

    while (true) {
        auto sample = sensor.readSample();
        if (!sample.has_value()) {
            continue;
        }

        std::cout << "roll=" << sample->angle.rollDeg
                  << " pitch=" << sample->angle.pitchDeg
                  << " incline=" << sample->inclineDeg
                  << " heading=" << sample->headingDeg
                  << " gyro_x=" << sample->angularVelocity.wxDegPerSec
                  << " gyro_y=" << sample->angularVelocity.wyDegPerSec
                  << " gyro_z=" << sample->angularVelocity.wzDegPerSec
                  << " suhu=" << sample->acceleration.temperatureC
                  << '\n';
    }
}
```

## Membaca Satu Parameter

```cpp
auto incline = sensor.readValue(wt61::Parameter::InclineDeg);
if (incline.has_value()) {
    std::cout << "incline=" << *incline << '\n';
}
```

Parameter yang tersedia:

- `wt61::Parameter::RollDeg`
- `wt61::Parameter::PitchDeg`
- `wt61::Parameter::YawDeg`
- `wt61::Parameter::InclineDeg`
- `wt61::Parameter::HeadingDeg`
- `wt61::Parameter::TemperatureC`
- `wt61::Parameter::AxG`
- `wt61::Parameter::AyG`
- `wt61::Parameter::AzG`
- `wt61::Parameter::WxDegPerSec`
- `wt61::Parameter::WyDegPerSec`
- `wt61::Parameter::WzDegPerSec`

Ada juga fungsi langsung kalau tidak mau memakai enum:

```cpp
auto roll = sensor.readRollDeg();
auto pitch = sensor.readPitchDeg();
auto incline = sensor.readInclineDeg();
auto heading = sensor.readHeadingDeg();
auto suhu = sensor.readTemperatureC();
auto ax = sensor.readAccelerationXG();
auto ay = sensor.readAccelerationYG();
auto az = sensor.readAccelerationZG();
auto gyroX = sensor.readGyroXDegPerSec();
auto gyroY = sensor.readGyroYDegPerSec();
auto gyroZ = sensor.readGyroZDegPerSec();
```

Versi `read...()` membaca serial lebih dulu. Kalau ingin mengambil data terakhir tanpa melakukan read baru, pakai versi `latest...()`:

```cpp
auto lastGyroX = sensor.latestGyroXDegPerSec();
auto lastHeading = sensor.latestHeadingDeg();
```

## Memakai Dua Sensor

Bisa. Buat dua `Config` dengan device path berbeda, lalu buat dua object `wt61::Sensor`.

```cpp
wt61::Config configA;
configA.device = "/dev/ttyUSB0";

wt61::Config configB;
configB.device = "/dev/ttyUSB1";

wt61::Sensor sensorA(configA);
wt61::Sensor sensorB(configB);

sensorA.open();
sensorB.open();

while (true) {
    auto sampleA = sensorA.readSample();
    auto sampleB = sensorB.readSample();

    if (sampleA.has_value()) {
        std::cout << "A incline=" << sampleA->inclineDeg << '\n';
    }

    if (sampleB.has_value()) {
        std::cout << "B incline=" << sampleB->inclineDeg << '\n';
    }
}
```

Masing-masing object punya serial port, rolling buffer, dan data terakhir sendiri. Untuk pembacaan rate tinggi, dua sensor bisa dibaca di thread berbeda.

## Command Sensor

```cpp
sensor.zeroZAxis();
sensor.calibrateAcceleration();
sensor.setHorizontalInstallation();
sensor.setVerticalInstallation();
```

Atau:

```cpp
sensor.sendCommand(wt61::Command::ZAxisZero);
sensor.sendCommand(wt61::Command::AccelerationCalibration);
sensor.sendCommand(wt61::Command::HorizontalInstallation);
sensor.sendCommand(wt61::Command::VerticalInstallation);
```

## Build Folder Ini Saja

Masuk ke folder `wt61_single_library`, lalu jalankan:

```bash
cmake -S . -B build
cmake --build build
```

Executable contoh:

```bash
./build/wt61_single_example
```

Catatan: kode serial memakai POSIX `termios`, jadi target build naturalnya Linux/Raspberry Pi.

## Struktur Library

```text
wt61_single_library/
  CMakeLists.txt
  README.md
  include/
    wt61.hpp
    app/app_config.hpp
    modules/wt61/wt61_commands.hpp
    modules/wt61/wt61_parser.hpp
    modules/wt61/wt61_protocol.hpp
    platform/serial/serial_port.hpp
  src/
    wt61.cpp
    modules/wt61/wt61_commands.cpp
    modules/wt61/wt61_parser.cpp
    modules/wt61/wt61_protocol.cpp
    platform/serial/serial_port.cpp
  examples/
    wt61_library_example.cpp
```

File yang perlu dipakai user dari luar hanya:

```cpp
#include "wt61.hpp"
```

File lain tetap ada di dalam library, tetapi sifatnya internal.

## Dipakai Dari Project CMake Lain

Jika folder `wt61_single_library` diletakkan di dalam project lain:

```cmake
add_subdirectory(wt61_single_library)

add_executable(my_app
    src/main.cpp
)

target_link_libraries(my_app PRIVATE
    wt61_single
)
```

Lalu di `src/main.cpp`:

```cpp
#include "wt61.hpp"
```

## Dokumentasi API Lengkap

Lihat [docs/API.md](docs/API.md) untuk daftar semua method, fungsi tiap method, contoh command, dan deklarasi lebih dari satu sensor.
