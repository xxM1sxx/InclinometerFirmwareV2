# WT61 Single Library API

Dokumen ini menjelaskan semua tipe dan method publik yang dipakai user dari `wt61.hpp`.

## Header Utama

```cpp
#include "wt61.hpp"
```

Semua API publik berada di namespace:

```cpp
wt61
```

## `wt61::Config`

`wt61::Config` adalah alias dari konfigurasi internal library. Dipakai untuk menentukan device serial, baud rate, ukuran read, timeout, dan startup command.

Contoh:

```cpp
wt61::Config config;
config.device = "/dev/ttyUSB0";
config.baudRate = 9600;
config.chunkSize = 32;
config.timeoutMs = 100;
```

Field penting:

| Field | Default | Fungsi |
| --- | --- | --- |
| `device` | `/dev/ttyUSB0` | Path serial device. |
| `baudRate` | `9600` | Baud rate sensor. |
| `chunkSize` | `32` | Maksimal byte yang dibaca sekali read. |
| `timeoutMs` | `100` | Timeout read serial. |
| `sendZAxisZeroOnStart` | `false` | Kirim zero Z-axis saat `open()`. |
| `sendAccelerationCalibrationOnStart` | `false` | Kirim kalibrasi acceleration saat `open()`. |
| `installationMode` | `None` | Kirim mode pemasangan saat `open()`. |
| `printHex`, `printBinary`, `printAscii`, `printFrameRaw`, `printParsed`, `maxChunks` | bervariasi | Field lama dari aplikasi utama. Facade library tidak memakai field print secara langsung. |

## `wt61::Sensor`

Class utama untuk membuka sensor, membaca data, dan mengirim command.

### Constructor

```cpp
explicit Sensor(Config config = {});
```

Membuat object sensor. Constructor belum membuka port serial. Port dibuka dengan `open()`.

```cpp
wt61::Config config;
config.device = "/dev/ttyUSB0";

wt61::Sensor sensor(config);
sensor.open();
```

### `open()`

```cpp
void open();
```

Membuka port serial sesuai `config.device` dan `config.baudRate`. Jika startup command diaktifkan di config, command tersebut dikirim setelah port terbuka.

### `close()`

```cpp
void close();
```

Menutup port serial. Destructor `Sensor` juga memanggil `close()`, tetapi memanggil manual tetap boleh.

### `isOpen()`

```cpp
bool isOpen() const noexcept;
```

Mengembalikan `true` jika serial port sedang terbuka.

### `config()`

```cpp
const Config& config() const noexcept;
```

Mengambil konfigurasi yang dipakai sensor.

## Membaca Data

### `readSample()`

```cpp
std::optional<wt61::Sample> readSample();
```

Membaca byte dari serial, mengekstrak frame WT61, lalu mengembalikan sample terbaru jika data lengkap sudah tersedia.

Return `std::nullopt` jika:

- belum ada byte masuk,
- frame belum lengkap,
- atau data acceleration, gyro, dan angle belum semuanya tersedia.

Contoh:

```cpp
auto sample = sensor.readSample();
if (sample.has_value()) {
    double roll = sample->angle.rollDeg;
    double gyroX = sample->angularVelocity.wxDegPerSec;
}
```

### `latestSample()`

```cpp
std::optional<wt61::Sample> latestSample() const;
```

Mengambil sample lengkap terakhir tanpa membaca serial baru.

Pakai ini jika loop utama sudah rutin memanggil `readSample()`, lalu bagian lain hanya ingin melihat data terakhir.

## `wt61::Sample`

`Sample` berisi data lengkap terakhir:

```cpp
struct Sample {
    AccelerationData acceleration;
    AngularVelocityData angularVelocity;
    AngleData angle;
    double inclineDeg;
    double headingDeg;
    std::chrono::steady_clock::time_point updatedAt;
};
```

Field penting:

| Field | Isi |
| --- | --- |
| `sample.angle.rollDeg` | Roll dalam derajat. |
| `sample.angle.pitchDeg` | Pitch dalam derajat. |
| `sample.angle.yawDeg` | Yaw raw dari sensor dalam derajat. |
| `sample.inclineDeg` | Kemiringan gabungan roll/pitch. |
| `sample.headingDeg` | Heading 0..360 derajat. |
| `sample.acceleration.axG` | Acceleration X dalam g. |
| `sample.acceleration.ayG` | Acceleration Y dalam g. |
| `sample.acceleration.azG` | Acceleration Z dalam g. |
| `sample.acceleration.temperatureC` | Suhu dalam Celsius. |
| `sample.angularVelocity.wxDegPerSec` | Gyro X dalam deg/s. |
| `sample.angularVelocity.wyDegPerSec` | Gyro Y dalam deg/s. |
| `sample.angularVelocity.wzDegPerSec` | Gyro Z dalam deg/s. |
| `sample.updatedAt` | Waktu sample lengkap dibuat. |

## Membaca Satu Parameter

Ada dua cara:

1. Pakai enum `wt61::Parameter`.
2. Pakai method langsung seperti `readGyroXDegPerSec()`.

### `readValue()`

```cpp
std::optional<double> readValue(Parameter parameter);
```

Membaca serial terlebih dahulu, lalu mengembalikan parameter yang diminta jika sample lengkap tersedia.

```cpp
auto heading = sensor.readValue(wt61::Parameter::HeadingDeg);
```

### `latestValue()`

```cpp
std::optional<double> latestValue(Parameter parameter) const;
```

Mengambil parameter dari sample terakhir tanpa membaca serial baru.

```cpp
auto lastHeading = sensor.latestValue(wt61::Parameter::HeadingDeg);
```

### Daftar `wt61::Parameter`

| Parameter | Fungsi |
| --- | --- |
| `RollDeg` | Roll dalam derajat. |
| `PitchDeg` | Pitch dalam derajat. |
| `YawDeg` | Yaw raw sensor dalam derajat. |
| `InclineDeg` | Kemiringan gabungan roll/pitch. |
| `HeadingDeg` | Heading 0..360 derajat. |
| `TemperatureC` | Suhu sensor. |
| `AxG` | Acceleration X dalam g. |
| `AyG` | Acceleration Y dalam g. |
| `AzG` | Acceleration Z dalam g. |
| `WxDegPerSec` | Gyro X dalam deg/s. |
| `WyDegPerSec` | Gyro Y dalam deg/s. |
| `WzDegPerSec` | Gyro Z dalam deg/s. |

## Method Langsung Untuk Parameter

Method `read...()` membaca serial dulu:

| Method | Return |
| --- | --- |
| `readRollDeg()` | Roll derajat. |
| `readPitchDeg()` | Pitch derajat. |
| `readYawDeg()` | Yaw raw sensor derajat. |
| `readInclineDeg()` | Incline derajat. |
| `readHeadingDeg()` | Heading derajat. |
| `readTemperatureC()` | Suhu Celsius. |
| `readAccelerationXG()` | Acceleration X g. |
| `readAccelerationYG()` | Acceleration Y g. |
| `readAccelerationZG()` | Acceleration Z g. |
| `readGyroXDegPerSec()` | Gyro X deg/s. |
| `readGyroYDegPerSec()` | Gyro Y deg/s. |
| `readGyroZDegPerSec()` | Gyro Z deg/s. |

Method `latest...()` mengambil data terakhir tanpa read baru:

| Method | Return |
| --- | --- |
| `latestRollDeg()` | Roll derajat. |
| `latestPitchDeg()` | Pitch derajat. |
| `latestYawDeg()` | Yaw raw sensor derajat. |
| `latestInclineDeg()` | Incline derajat. |
| `latestHeadingDeg()` | Heading derajat. |
| `latestTemperatureC()` | Suhu Celsius. |
| `latestAccelerationXG()` | Acceleration X g. |
| `latestAccelerationYG()` | Acceleration Y g. |
| `latestAccelerationZG()` | Acceleration Z g. |
| `latestGyroXDegPerSec()` | Gyro X deg/s. |
| `latestGyroYDegPerSec()` | Gyro Y deg/s. |
| `latestGyroZDegPerSec()` | Gyro Z deg/s. |

Contoh:

```cpp
auto gyroX = sensor.readGyroXDegPerSec();
if (gyroX.has_value()) {
    std::cout << "gyroX=" << *gyroX << " deg/s\n";
}
```

## Command Sensor

### `sendCommand()`

```cpp
void sendCommand(Command command);
```

Mengirim command generic ke sensor.

```cpp
sensor.sendCommand(wt61::Command::ZAxisZero);
```

### Method Command Langsung

| Method | Command WT61 | Fungsi |
| --- | --- | --- |
| `zeroZAxis()` | `FF AA 52` | Zero Z-axis/yaw. |
| `calibrateAcceleration()` | `FF AA 67` | Kalibrasi acceleration. |
| `setHorizontalInstallation()` | `FF AA 65` | Set mode pemasangan horizontal. |
| `setVerticalInstallation()` | `FF AA 66` | Set mode pemasangan vertical. |

Contoh:

```cpp
sensor.zeroZAxis();
sensor.calibrateAcceleration();
```

## Deklarasi Lebih Dari Satu Sensor

Setiap object `wt61::Sensor` mewakili satu serial port. Untuk memakai dua sensor, buat dua config dan dua object.

```cpp
wt61::Config configA;
configA.device = "/dev/ttyUSB0";
configA.baudRate = 9600;

wt61::Config configB;
configB.device = "/dev/ttyUSB1";
configB.baudRate = 9600;

wt61::Sensor sensorA(configA);
wt61::Sensor sensorB(configB);

sensorA.open();
sensorB.open();
```

Loop sederhana:

```cpp
while (true) {
    auto sampleA = sensorA.readSample();
    auto sampleB = sensorB.readSample();

    if (sampleA.has_value()) {
        std::cout << "A heading=" << sampleA->headingDeg << '\n';
    }

    if (sampleB.has_value()) {
        std::cout << "B heading=" << sampleB->headingDeg << '\n';
    }
}
```

Command juga bisa diarahkan per object:

```cpp
sensorA.zeroZAxis();
sensorB.calibrateAcceleration();
```

Untuk rate tinggi, setiap sensor boleh dibaca di thread berbeda. Jika memakai thread, hindari mengakses object sensor yang sama dari dua thread tanpa proteksi tambahan.

## Example Interaktif

File:

```text
examples/wt61_library_example.cpp
```

Build:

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

Command di dalam program:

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
