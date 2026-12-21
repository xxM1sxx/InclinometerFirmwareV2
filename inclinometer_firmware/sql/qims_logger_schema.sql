-- =====================================================================
-- QIMS Inclinometer - skema database SQLite
-- Target file: /home/user/Apps/qims_logger.db
--
-- Cara import:
--     sqlite3 /home/user/Apps/qims_logger.db < qims_logger_schema.sql
--
-- Aman dijalankan berulang kali (idempoten):
--   * CREATE TABLE IF NOT EXISTS  -> tidak menimpa tabel yang sudah ada
--   * INSERT OR IGNORE            -> hanya membuat baris id=1 bila belum ada
--   * Tidak ada DROP / DELETE di file ini. Data lama tidak akan hilang.
--
-- Baris id=1 pada setiap tabel WAJIB ada. Firmware memakai
-- "UPDATE ... WHERE id=1" untuk semua penulisan; kalau barisnya hilang,
-- setiap penulisan mengenai 0 baris dan web menampilkan null.
-- =====================================================================

PRAGMA journal_mode = WAL;   -- firmware menulis sementara PHP membaca
PRAGMA foreign_keys = ON;
PRAGMA user_version = 3;     -- harus sama dengan QIMS_SCHEMA_VERSION di db_bootstrap.php

-- Migrasi kolom baru pada DB lama (ALTER TABLE ... ADD COLUMN) tidak bisa
-- idempoten di SQL biasa; db_bootstrap.php milik web adalah migrator-nya.

-- ---------------------------------------------------------------------
-- 1. logger_settings - konfigurasi perangkat (dipakai web + firmware)
--
-- PENTING - URUTAN KOLOM TIDAK BOLEH DIUBAH.
-- home.php membaca tabel ini secara posisional ($data_setting[10],
-- [12], [18], [19], [24], [25], [26]), bukan berdasarkan nama kolom.
-- Menyisipkan kolom di tengah akan menggeser semua pembacaan itu.
--
-- Kolom reserved_col_20..23 adalah slot warisan dari database lama yang
-- tidak dipakai kode manapun di repo ini. Slot tersebut dipertahankan
-- semata-mata agar timezone tetap di indeks 24, jenis_apps di 25, dan
-- ip_vhms di 26. Jangan dihapus tanpa memperbaiki home.php lebih dulu.
-- ---------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS logger_settings (
    id                       INTEGER PRIMARY KEY,  -- 0
    ip_address_logger        TEXT    DEFAULT '192.168.1.100',  -- 1
    subnetmask_logger        TEXT    DEFAULT '255.255.255.0',  -- 2
    gateway_logger           TEXT    DEFAULT '192.168.1.1',    -- 3
    baudrate1                INTEGER DEFAULT 9600,   -- 4
    baudrate2                INTEGER DEFAULT 9600,   -- 5
    baudrate_modbus          INTEGER DEFAULT 38400,  -- 6
    comport1                 TEXT    DEFAULT '/dev/ttyS1',  -- 7
    comport2                 TEXT    DEFAULT '/dev/ttyS2',  -- 8
    comport_modbus           TEXT    DEFAULT '/dev/ttyS4',  -- 9
    serial_number            TEXT    DEFAULT '',     -- 10
    logfile_day_rotation     INTEGER DEFAULT 12,     -- 11 (dipakai firmware sebagai BULAN, lihat catatan bawah)
    version_firmware         TEXT    DEFAULT '',     -- 12 (ditulis firmware saat start)
    unitname                 TEXT    DEFAULT 'INCLINOMETER',  -- 13
    ip_address_logger_alias  TEXT    DEFAULT '',     -- 14
    subnetmask_logger_alias  TEXT    DEFAULT '',     -- 15
    gateway_logger_alias     TEXT    DEFAULT '',     -- 16
    ip_address_ntp           TEXT    DEFAULT '',     -- 17
    reboot_time              TEXT    DEFAULT '00:00',  -- 18
    ip_address_server        TEXT    DEFAULT '',     -- 19
    reserved_col_20          TEXT    DEFAULT '',     -- 20 (legacy, tidak dipakai)
    reserved_col_21          TEXT    DEFAULT '',     -- 21 (legacy, tidak dipakai)
    reserved_col_22          TEXT    DEFAULT '',     -- 22 (legacy, tidak dipakai)
    reserved_col_23          TEXT    DEFAULT '',     -- 23 (legacy, tidak dipakai)
    timezone                 INTEGER DEFAULT 7,      -- 24
    jenis_apps               TEXT    DEFAULT 'INCLINOMETER',  -- 25
    ip_vhms                  TEXT    DEFAULT '',     -- 26
    schedule_reboot_enable   INTEGER DEFAULT 0,      -- 27
    syslog_rotate_count      INTEGER DEFAULT 7,      -- 28
    syslog_rotate_frequency  TEXT    DEFAULT 'daily',-- 29
    syslog_max_size          TEXT    DEFAULT '',     -- 30
    syslog_compress          INTEGER DEFAULT 1,      -- 31
    syslog_delaycompress     INTEGER DEFAULT 1,      -- 32
    syslog_missingok         INTEGER DEFAULT 1,      -- 33
    syslog_notifempty        INTEGER DEFAULT 1       -- 34
);

INSERT OR IGNORE INTO logger_settings (id) VALUES (1);

-- ---------------------------------------------------------------------
-- 2. TBL_INCLINO_SETTINGS - parameter kalibrasi & identitas unit
--
-- Dibaca firmware di Database::loadSettings() dan ditulis dari web
-- (save_data.php, ws_server.php). Diakses berdasarkan NAMA kolom di
-- kedua sisi, jadi urutan di sini boleh berubah - nama tidak boleh.
-- ---------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS TBL_INCLINO_SETTINGS (
    id                       INTEGER PRIMARY KEY,
    sensor_a                 TEXT    DEFAULT '/dev/ttyS1',
    sensor_b                 TEXT    DEFAULT '/dev/ttyS2',
    warning_percent          REAL    DEFAULT 80.0,   -- % dari ambang danger -> zona warning
    pitch_diam               REAL    DEFAULT 10.0,   -- ambang danger saat STATIONARY (derajat)
    roll_diam                REAL    DEFAULT 10.0,
    incline_diam             REAL    DEFAULT 10.0,
    pitch_travel             REAL    DEFAULT 15.0,   -- ambang danger saat TRAVELING (derajat)
    roll_travel              REAL    DEFAULT 15.0,
    incline_travel           REAL    DEFAULT 15.0,
    vdiv_ratio               REAL    DEFAULT 22.2,   -- rasio pembagi tegangan ADC
    voltage_threshold        REAL    DEFAULT 12.0,   -- ambang tegangan deteksi traveling
    tilt_threshold_time_sec  INTEGER DEFAULT 0,      -- durasi minimum sebelum event miring dicatat
    travel_threshold_time_sec INTEGER DEFAULT 0,     -- durasi minimum sebelum event travel dicatat
    unit_id_char             TEXT    DEFAULT 'CE',
    unit_id_number           INTEGER DEFAULT 1,
    brand                    TEXT    DEFAULT '',
    unit_type                TEXT    DEFAULT '',
    tenant                   TEXT    DEFAULT 'tenant0',  -- segmen topik MQTT
    site                     TEXT    DEFAULT 'site0'     -- segmen topik MQTT
);

INSERT OR IGNORE INTO TBL_INCLINO_SETTINGS (id) VALUES (1);

-- ---------------------------------------------------------------------
-- 3. TBL_INCLINO_REALTIME - snapshot terkini + jalur perintah web
--
-- Satu baris saja (id=1), ditimpa terus oleh firmware.
--
-- PENTING - URUTAN KOLOM TIDAK BOLEH DIUBAH.
-- api_realtime.php dan home.php membaca posisional ($data[3] .. $data[17]),
-- dan hm_total_seconds HARUS tetap di indeks 17.
--
-- hm_total_seconds tidak boleh NULL: firmware kini menolak menulis HM
-- kalau nilai tersimpan tidak terbaca, justru supaya jam kerja tidak
-- tertimpa nol. NULL akan membuat firmware berhenti menulis HM sama sekali.
-- ---------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS TBL_INCLINO_REALTIME (
    id                INTEGER PRIMARY KEY,           -- 0
    sensor1_ok        INTEGER NOT NULL DEFAULT 0,    -- 1
    sensor2_ok        INTEGER NOT NULL DEFAULT 0,    -- 2
    pitch             REAL    NOT NULL DEFAULT 0.0,  -- 3
    roll              REAL    NOT NULL DEFAULT 0.0,  -- 4
    incline           REAL    NOT NULL DEFAULT 0.0,  -- 5
    temperature       REAL    NOT NULL DEFAULT 0.0,  -- 6
    heading           REAL    NOT NULL DEFAULT 0.0,  -- 7
    traveling         INTEGER NOT NULL DEFAULT 0,    -- 8
    pitch_zone        TEXT    NOT NULL DEFAULT 'Safe',  -- 9
    roll_zone         TEXT    NOT NULL DEFAULT 'Safe',  -- 10
    incline_zone      TEXT    NOT NULL DEFAULT 'Safe',  -- 11
    event_zone        TEXT    NOT NULL DEFAULT 'Safe',  -- 12
    timestamp         TEXT    NOT NULL DEFAULT '',   -- 13
    adc_voltage       REAL    NOT NULL DEFAULT 0.0,  -- 14
    actual_voltage    REAL    NOT NULL DEFAULT 0.0,  -- 15
    command           TEXT    NOT NULL DEFAULT '',   -- 16 (web menulis, firmware membaca lalu mengosongkan)
    hm_total_seconds  INTEGER NOT NULL DEFAULT 0,    -- 17 (hour meter, JANGAN NULL)
    event_count       INTEGER NOT NULL DEFAULT 0,     -- 18
    tilt_event_count  INTEGER NOT NULL DEFAULT 0      -- 19 (event miring count, mirror dari text log)
);

INSERT OR IGNORE INTO TBL_INCLINO_REALTIME (id) VALUES (1);

-- ---------------------------------------------------------------------
-- 4. TBL_MQTT_SETTING - broker MQTT
--
-- Firmware hanya membaca Mqtt_ipbroker dan Mqtt_port. Kolom lainnya
-- dipakai halaman web. Dibaca posisional oleh home.php ($data_mqtt_setting[1..5]),
-- jadi urutan kolom tetap.
-- ---------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS TBL_MQTT_SETTING (
    id             INTEGER PRIMARY KEY,   -- 0
    Mqtt_ipbroker  TEXT    DEFAULT '',    -- 1
    Mqtt_port      INTEGER DEFAULT 8883,  -- 2
    Mqtt_username  TEXT    DEFAULT '',    -- 3
    Mqtt_password  TEXT    DEFAULT '',    -- 4
    Mqtt_topic     TEXT    DEFAULT '',    -- 5
    Mqtt_interval  INTEGER DEFAULT 60     -- 6
);

INSERT OR IGNORE INTO TBL_MQTT_SETTING (id) VALUES (1);

-- Antrian MQTT (outbox) TIDAK ada di sini: firmware membuat sendiri
-- /home/user/Apps/mqtt_outbox.db (MqttOutbox::open).

-- =====================================================================
-- Perbaikan database lama
--
-- Dijalankan otomatis saat import dan aman untuk database yang sudah
-- berisi data. Bagian inilah yang menutup penyebab "HM null":
-- baris id=1 yang hilang, dan nilai NULL pada kolom numerik.
-- =====================================================================

UPDATE TBL_INCLINO_REALTIME SET hm_total_seconds = 0 WHERE hm_total_seconds IS NULL;
UPDATE TBL_INCLINO_REALTIME SET event_count      = 0 WHERE event_count IS NULL;
UPDATE TBL_INCLINO_REALTIME SET command          = '' WHERE command IS NULL;
UPDATE TBL_INCLINO_REALTIME SET timestamp        = '' WHERE timestamp IS NULL;

UPDATE TBL_INCLINO_SETTINGS SET tenant = 'tenant0' WHERE tenant IS NULL OR tenant = '';
UPDATE TBL_INCLINO_SETTINGS SET site   = 'site0'   WHERE site   IS NULL OR site   = '';
UPDATE TBL_INCLINO_SETTINGS SET unit_id_char = 'CE' WHERE unit_id_char IS NULL OR unit_id_char = '';

UPDATE logger_settings SET logfile_day_rotation = 12 WHERE logfile_day_rotation IS NULL;

-- =====================================================================
-- Catatan
--
-- 1. logfile_day_rotation dibaca firmware lewat Database::loadLogRotation()
--    dan dipakai sebagai jumlah BULAN retensi, bukan hari, meskipun namanya
--    "day". Nilai 12 berarti log lebih lama dari 12 bulan akan dihapus.
--    Nilai 0 mematikan rotasi. Nama kolom dibiarkan apa adanya supaya
--    halaman web yang sudah ada tetap jalan.
--
-- 2. Verifikasi setelah import:
--       sqlite3 /home/user/Apps/qims_logger.db \
--         "SELECT id, hm_total_seconds, event_count FROM TBL_INCLINO_REALTIME;"
--    Harus mengembalikan tepat satu baris dengan id=1. Kalau kosong,
--    firmware tidak akan pernah bisa menyimpan HM.
--
-- 3. Hak akses file: user firmware dan user web server (www-data) sama-sama
--    perlu izin tulis ke file .db DAN ke direktorinya (WAL membuat file
--    -wal dan -shm di direktori yang sama).
--       sudo chown user:www-data /home/user/Apps/qims_logger.db
--       sudo chmod 664 /home/user/Apps/qims_logger.db
--       sudo chmod 775 /home/user/Apps
-- =====================================================================
