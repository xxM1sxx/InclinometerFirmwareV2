# Qimtronics Inclinometer Firmware

Project ini adalah kerangka firmware embedded Linux untuk BeagleBone Green.
Kode utama membaca dua sensor WT61C melalui dua port serial dan menyediakan
logic merge sensor, threshold safe/warning/danger, dan command runtime untuk
dikirim ke dua sensor sekaligus.

Library disalin ke dalam folder ini agar firmware utama terpisah dari folder
eksperimen awal:

```text
inclinometer_firmware/
  CMakeLists.txt
  include/
    inclinometer/
      digital_outputs.hpp
      merge_logic.hpp
      version.hpp
  src/
    digital_outputs.cpp
    main.cpp
    merge_logic.cpp
  libs/
    wt61_single/
    vimo_gpio/        library GPIO untuk digital output
  cmake/toolchains/
  scripts/
  systemd/
```

## Build Di BeagleBone

```bash
cd inclinometer_firmware
cmake -S . -B build
cmake --build build
```

Jalankan dengan dua sensor:

```bash
sudo ./build/inclinometer_fw --sensor-a /dev/ttyUSB0 --sensor-b /dev/ttyUSB1
```

Program perlu `sudo` saat digital output aktif karena GPIO memakai
`/sys/class/gpio`. Untuk test sensor saja tanpa DO:

```bash
./build/inclinometer_fw --sensor-a /dev/ttyUSB0 --sensor-b /dev/ttyUSB1 --disable-do
```

Output data berbentuk CSV:

```text
time_ms,sensor_1_status,sensor_2_status,pitch_zone_status,roll_zone_status,incline_zone_status,event_zone_status,pitch_resume_deg,roll_resume_deg,incline_resume_deg,heading_resume_deg,temperature_resume_c
```

Nilai `pitch_resume_deg`, `roll_resume_deg`, `incline_resume_deg`,
`heading_resume_deg`, dan `temperature_resume_c` adalah hasil merge dua sensor.
Status zone dihitung dari resume pitch, roll, dan incline. Jika dua sensor OK,
bobot default 50:50. Jika hanya satu sensor OK, firmware otomatis memakai sensor
yang masih mengirim data.

## Opsi Runtime

```text
--sensor-a <dev>       Serial sensor A, default /dev/ttyUSB0
--sensor-b <dev>       Serial sensor B, default /dev/ttyUSB1
--baud <rate>          Baud rate WT61C, default 9600
--timeout-ms <ms>      Timeout baca serial per sensor, default 20
--sensor-stale-ms <ms> Sensor ERROR jika tidak update selama ms, default 1000
--interval-ms <ms>     Interval output data, default 200
--loop-sleep-ms <ms>   Jeda loop utama, default 5
--sensor-factor <0..1> Bobot sensor A saat dua sensor OK, default 0.5
--warning-percent <p>  Batas warning percent dari danger, default 80
--pitch-danger <deg>   Threshold danger pitch, default 10
--roll-danger <deg>    Threshold danger roll, default 10
--incline-danger <deg> Threshold danger incline, default 10
--disable-do           Nonaktifkan digital output untuk test tanpa GPIO
--zero-on-start        Kirim zero Z-axis saat start
--horizontal           Set WT61 mode horizontal saat start
--vertical             Set WT61 mode vertical saat start
```

## Digital Output

DO dikendalikan dari `event_zone_status`:

```text
SAFE    -> lampu hijau ON
WARNING -> lampu kuning ON
DANGER  -> buzzer, strobo, lampu merah ON
```

Mapping GPIO Linux:

```text
Buzzer      GPIO 76  P8_39
Strobo      GPIO 77  P8_40
Lamp kuning GPIO 69  P8_09
Lamp merah  GPIO 68  P8_10
Lamp hijau  GPIO 4   P9_18
```

Contoh mengubah threshold:

```bash
sudo ./build/inclinometer_fw \
  --sensor-a /dev/ttyUSB0 \
  --sensor-b /dev/ttyUSB1 \
  --pitch-danger 12 \
  --roll-danger 10 \
  --incline-danger 15 \
  --warning-percent 80
```

## Command Runtime

Ketik command berikut saat program berjalan. Semua command dikirim ke dua sensor:

```text
help   tampilkan bantuan
all    tampilkan snapshot resume/merge terakhir
z      zero Z-axis dua sensor
acc    kalibrasi acceleration dua sensor
h      set horizontal installation dua sensor
v      set vertical installation dua sensor
quit   keluar program
```

## Cross Compile Opsional

Jika memakai toolchain ARM dari PC Linux:

```bash
cmake -S . -B build-arm \
  -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/beaglebone-gcc.cmake
cmake --build build-arm
```

Sesuaikan nama compiler di `cmake/toolchains/beaglebone-gcc.cmake` jika toolchain
yang dipakai berbeda.

## Catatan BeagleBone Green

- WT61C biasanya muncul sebagai `/dev/ttyUSB0`, `/dev/ttyUSB1`, atau UART board
  seperti `/dev/ttyS1` tergantung wiring dan device tree overlay.
- Untuk akses serial tanpa `sudo`, user Linux perlu masuk grup yang sesuai,
  biasanya `dialout`.
- Untuk digital output, jalankan dengan `sudo` atau pastikan permission GPIO
  sudah diatur oleh sistem.
