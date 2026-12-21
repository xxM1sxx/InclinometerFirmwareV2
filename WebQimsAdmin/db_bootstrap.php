<?php
/**
 * Bootstrap skema database QIMS Inclinometer.
 *
 * Dipanggil otomatis saat halaman web dibuka. Membuat tabel yang belum ada,
 * menambahkan kolom yang hilang, dan memastikan baris id=1 selalu tersedia.
 * Kalau semuanya sudah benar, fungsi ini keluar setelah satu query murah.
 *
 * Sumber kebenaran skema yang sama dengan sql/qims_logger_schema.sql di repo
 * firmware. Kalau salah satu diubah, ubah keduanya.
 *
 * Pemakaian:
 *     require_once 'db_bootstrap.php';
 *     ensure_database_schema();
 */

require_once __DIR__ . '/qims_db.php';

// Naikkan angka ini setiap kali definisi tabel di bawah berubah, supaya
// perangkat yang sudah terpasang menjalankan migrasi sekali lagi.
define('QIMS_SCHEMA_VERSION', 3);

/**
 * Definisi tabel. URUTAN KOLOM PENTING untuk logger_settings,
 * TBL_INCLINO_REALTIME, dan TBL_MQTT_SETTING karena home.php serta
 * api_realtime.php membacanya secara posisional, bukan per nama.
 */
function qims_schema_tables() {
    return array(
        'logger_settings' => array(
            array('id',                      'INTEGER PRIMARY KEY'),
            array('ip_address_logger',       "TEXT DEFAULT '192.168.1.100'"),
            array('subnetmask_logger',       "TEXT DEFAULT '255.255.255.0'"),
            array('gateway_logger',          "TEXT DEFAULT '192.168.1.1'"),
            array('baudrate1',               'INTEGER DEFAULT 9600'),
            array('baudrate2',               'INTEGER DEFAULT 9600'),
            array('baudrate_modbus',         'INTEGER DEFAULT 38400'),
            array('comport1',                "TEXT DEFAULT '/dev/ttyS1'"),
            array('comport2',                "TEXT DEFAULT '/dev/ttyS2'"),
            array('comport_modbus',          "TEXT DEFAULT '/dev/ttyS4'"),
            array('serial_number',           "TEXT DEFAULT ''"),
            array('logfile_day_rotation',    'INTEGER DEFAULT 12'),
            array('version_firmware',        "TEXT DEFAULT ''"),
            array('unitname',                "TEXT DEFAULT 'INCLINOMETER'"),
            array('ip_address_logger_alias', "TEXT DEFAULT ''"),
            array('subnetmask_logger_alias', "TEXT DEFAULT ''"),
            array('gateway_logger_alias',    "TEXT DEFAULT ''"),
            array('ip_address_ntp',          "TEXT DEFAULT ''"),
            array('reboot_time',             "TEXT DEFAULT '00:00'"),
            array('ip_address_server',       "TEXT DEFAULT ''"),
            array('reserved_col_20',         "TEXT DEFAULT ''"),
            array('reserved_col_21',         "TEXT DEFAULT ''"),
            array('reserved_col_22',         "TEXT DEFAULT ''"),
            array('reserved_col_23',         "TEXT DEFAULT ''"),
            array('timezone',                'INTEGER DEFAULT 7'),
            array('jenis_apps',              "TEXT DEFAULT 'INCLINOMETER'"),
            array('ip_vhms',                 "TEXT DEFAULT ''"),
            array('schedule_reboot_enable',  'INTEGER DEFAULT 0'),
            array('syslog_rotate_count',     'INTEGER DEFAULT 7'),
            array('syslog_rotate_frequency', "TEXT DEFAULT 'daily'"),
            array('syslog_max_size',         "TEXT DEFAULT ''"),
            array('syslog_compress',         'INTEGER DEFAULT 1'),
            array('syslog_delaycompress',    'INTEGER DEFAULT 1'),
            array('syslog_missingok',        'INTEGER DEFAULT 1'),
            array('syslog_notifempty',       'INTEGER DEFAULT 1'),
        ),
        'TBL_INCLINO_SETTINGS' => array(
            array('id',                        'INTEGER PRIMARY KEY'),
            array('sensor_a',                  "TEXT DEFAULT '/dev/ttyS1'"),
            array('sensor_b',                  "TEXT DEFAULT '/dev/ttyS2'"),
            array('warning_percent',           'REAL DEFAULT 80.0'),
            array('pitch_diam',                'REAL DEFAULT 10.0'),
            array('roll_diam',                 'REAL DEFAULT 10.0'),
            array('incline_diam',              'REAL DEFAULT 10.0'),
            array('pitch_travel',              'REAL DEFAULT 15.0'),
            array('roll_travel',               'REAL DEFAULT 15.0'),
            array('incline_travel',            'REAL DEFAULT 15.0'),
            array('vdiv_ratio',                'REAL DEFAULT 22.2'),
            array('voltage_threshold',         'REAL DEFAULT 12.0'),
            array('tilt_threshold_time_sec',   'INTEGER DEFAULT 0'),
            array('travel_threshold_time_sec', 'INTEGER DEFAULT 0'),
            array('unit_id_char',              "TEXT DEFAULT 'CE'"),
            array('unit_id_number',            'INTEGER DEFAULT 1'),
            array('brand',                     "TEXT DEFAULT ''"),
            array('unit_type',                 "TEXT DEFAULT ''"),
            array('tenant',                    "TEXT DEFAULT 'tenant0'"),
            array('site',                      "TEXT DEFAULT 'site0'"),
        ),
        'TBL_INCLINO_REALTIME' => array(
            array('id',               'INTEGER PRIMARY KEY'),
            array('sensor1_ok',       'INTEGER NOT NULL DEFAULT 0'),
            array('sensor2_ok',       'INTEGER NOT NULL DEFAULT 0'),
            array('pitch',            'REAL NOT NULL DEFAULT 0.0'),
            array('roll',             'REAL NOT NULL DEFAULT 0.0'),
            array('incline',          'REAL NOT NULL DEFAULT 0.0'),
            array('temperature',      'REAL NOT NULL DEFAULT 0.0'),
            array('heading',          'REAL NOT NULL DEFAULT 0.0'),
            array('traveling',        'INTEGER NOT NULL DEFAULT 0'),
            array('pitch_zone',       "TEXT NOT NULL DEFAULT 'Safe'"),
            array('roll_zone',        "TEXT NOT NULL DEFAULT 'Safe'"),
            array('incline_zone',     "TEXT NOT NULL DEFAULT 'Safe'"),
            array('event_zone',       "TEXT NOT NULL DEFAULT 'Safe'"),
            array('timestamp',        "TEXT NOT NULL DEFAULT ''"),
            array('adc_voltage',      'REAL NOT NULL DEFAULT 0.0'),
            array('actual_voltage',   'REAL NOT NULL DEFAULT 0.0'),
            array('command',          "TEXT NOT NULL DEFAULT ''"),
            array('hm_total_seconds', 'INTEGER NOT NULL DEFAULT 0'),
            array('event_count',      'INTEGER NOT NULL DEFAULT 0'),
            array('tilt_event_count', 'INTEGER NOT NULL DEFAULT 0'),
        ),
        'TBL_MQTT_SETTING' => array(
            array('id',            'INTEGER PRIMARY KEY'),
            array('Mqtt_ipbroker', "TEXT DEFAULT ''"),
            array('Mqtt_port',     'INTEGER DEFAULT 8883'),
            array('Mqtt_username', "TEXT DEFAULT ''"),
            array('Mqtt_password', "TEXT DEFAULT ''"),
            array('Mqtt_topic',    "TEXT DEFAULT ''"),
            array('Mqtt_interval', 'INTEGER DEFAULT 60'),
        ),
    );
}

/**
 * Tabel tanpa baris seed id=1 (AUTOINCREMENT / antrian).
 */
function qims_tables_without_seed() {
    return array();
}

/**
 * Kolom yang HARUS berada di indeks tertentu karena dibaca secara posisional.
 * Dicek setelah migrasi; ketidakcocokan dicatat ke error_log, tidak
 * menghentikan halaman.
 */
function qims_positional_invariants() {
    return array(
        'logger_settings' => array(
            10 => 'serial_number',    12 => 'version_firmware',
            13 => 'unitname',         18 => 'reboot_time',
            19 => 'ip_address_server', 24 => 'timezone',
            25 => 'jenis_apps',       26 => 'ip_vhms',
        ),
        'TBL_INCLINO_REALTIME' => array(
            3 => 'pitch', 13 => 'timestamp', 17 => 'hm_total_seconds',
        ),
        'TBL_MQTT_SETTING' => array(
            1 => 'Mqtt_ipbroker', 2 => 'Mqtt_port', 5 => 'Mqtt_topic',
        ),
    );
}

/**
 * Pastikan skema database lengkap. Aman dipanggil berkali-kali dan dari
 * beberapa request sekaligus.
 *
 * @param string|null $db_path Path database, default QIMS_DB_PATH
 * @return bool true kalau skema siap dipakai
 */
function ensure_database_schema($db_path = null) {
    if ($db_path === null) {
        $db_path = QIMS_DB_PATH;
    }

    try {
        // Tidak boleh membuat DB: path kustom (uji) dibuka READWRITE juga.
        if ($db_path === QIMS_DB_PATH) {
            $db = qims_db(5000);
        } elseif (is_file($db_path)) {
            $db = new SQLite3($db_path, SQLITE3_OPEN_READWRITE);
        } else {
            throw new Exception('db_missing');
        }
    } catch (Exception $e) {
        error_log('[qims] tidak bisa membuka database ' . $db_path . ': ' . $e->getMessage());
        return false;
    }

    try {
        // Tanpa ini SQLite3::exec() hanya mengembalikan false dan memunculkan
        // warning, sehingga blok catch di bawah tidak pernah tereksekusi dan
        // transaksi yang gagal akan menggantung.
        $db->enableExceptions(true);
        $db->busyTimeout(5000);

        // Jalur cepat: versi skema terbaru DAN keempat baris id=1 masih ada.
        // Pengecekan baris tidak boleh dilewati: baris bisa terhapus jauh
        // setelah migrasi (aksi web yang salah, sqlite3 manual), dan versi
        // skema tetap terbaru. Tanpa cek ini bug "HM null" bisa kambuh dan
        // bootstrap justru tidak pernah memperbaikinya.
        $version = intval($db->querySingle('PRAGMA user_version'));
        if ($version >= QIMS_SCHEMA_VERSION && qims_seed_rows_present($db)) {
            $db->close();
            return true;
        }

        $db->exec('PRAGMA journal_mode=WAL');
        $db->exec('BEGIN IMMEDIATE');

        $no_seed = qims_tables_without_seed();

        foreach (qims_schema_tables() as $table => $columns) {
            $existing = qims_existing_columns($db, $table);

            if (empty($existing)) {
                $defs = array();
                foreach ($columns as $col) {
                    $defs[] = $col[0] . ' ' . $col[1];
                }
                $db->exec('CREATE TABLE IF NOT EXISTS ' . $table
                          . ' (' . implode(', ', $defs) . ')');
                error_log('[qims] tabel dibuat: ' . $table);
            } else {
                // SQLite tidak punya ADD COLUMN IF NOT EXISTS, jadi bandingkan
                // sendiri. Kolom baru selalu masuk di akhir tabel.
                foreach ($columns as $col) {
                    if (in_array($col[0], $existing, true)) {
                        continue;
                    }
                    // Kolom reserved_col_* hanya penahan posisi saat tabel dibuat
                    // dari nol. Di database yang sudah ada, slot itu sudah terisi
                    // kolom warisan dengan nama sebenarnya. Menambahkannya hanya
                    // akan menempelkan 4 kolom sampah di akhir tabel.
                    if (strpos($col[0], 'reserved_col_') === 0) {
                        continue;
                    }
                    if (stripos($col[1], 'PRIMARY KEY') !== false) {
                        // Tidak bisa ditambahkan lewat ALTER TABLE, dan tabel
                        // yang sudah ada pasti sudah punya primary key-nya.
                        continue;
                    }
                    $db->exec('ALTER TABLE ' . $table . ' ADD COLUMN '
                              . $col[0] . ' ' . $col[1]);
                    error_log('[qims] kolom ditambahkan: ' . $table . '.' . $col[0]);
                }
            }

            // Baris id=1 wajib ada: firmware memakai UPDATE ... WHERE id=1 untuk
            // semua penulisan. Tanpa baris ini setiap penulisan mengenai 0 baris
            // dan halaman web menampilkan null.
            if (!in_array($table, $no_seed, true)) {
                $had = intval($db->querySingle('SELECT COUNT(*) FROM ' . $table . ' WHERE id=1'));
                $db->exec('INSERT OR IGNORE INTO ' . $table . ' (id) VALUES (1)');
                if (!$had && ($table === 'TBL_INCLINO_SETTINGS' || $table === 'TBL_INCLINO_REALTIME')) {
                    error_log('[qims] SEED ' . $table . ': baris id=1 dibuat otomatis, identitas/HM default dipakai (tenant0/site0/CE, HM 0). Periksa unit ini!');
                }
            }
        }

        // Nilai NULL pada kolom numerik membuat firmware berhenti menulis HM.
        $db->exec("UPDATE TBL_INCLINO_REALTIME SET hm_total_seconds = 0 WHERE hm_total_seconds IS NULL");
        $db->exec("UPDATE TBL_INCLINO_REALTIME SET event_count      = 0 WHERE event_count IS NULL");
        $db->exec("UPDATE TBL_INCLINO_REALTIME SET tilt_event_count = 0 WHERE tilt_event_count IS NULL");
        $db->exec("UPDATE TBL_INCLINO_REALTIME SET command          = '' WHERE command IS NULL");
        $db->exec("UPDATE TBL_INCLINO_REALTIME SET timestamp        = '' WHERE timestamp IS NULL");
        $db->exec("UPDATE logger_settings SET logfile_day_rotation = 12 WHERE logfile_day_rotation IS NULL");

        if ($version < QIMS_SCHEMA_VERSION) {
            $db->exec('PRAGMA user_version = ' . QIMS_SCHEMA_VERSION);
        }

        $db->exec('COMMIT');

        qims_check_positional_invariants($db);
        $db->close();
        return true;

    } catch (Exception $e) {
        @$db->exec('ROLLBACK');
        error_log('[qims] bootstrap skema gagal: ' . $e->getMessage());
        @$db->close();
        return false;
    }
}

/**
 * Satu query untuk memastikan keempat baris id=1 ada. Mengembalikan false juga
 * ketika salah satu tabel belum ada, sehingga pemanggil lanjut ke migrasi penuh.
 */
function qims_seed_rows_present($db) {
    try {
        $n = $db->querySingle(
            'SELECT (SELECT COUNT(*) FROM logger_settings      WHERE id=1)'
          . '     + (SELECT COUNT(*) FROM TBL_INCLINO_SETTINGS WHERE id=1)'
          . '     + (SELECT COUNT(*) FROM TBL_INCLINO_REALTIME WHERE id=1)'
          . '     + (SELECT COUNT(*) FROM TBL_MQTT_SETTING     WHERE id=1)');
        return intval($n) === 4;
    } catch (Exception $e) {
        return false;
    }
}

function qims_existing_columns($db, $table) {
    $cols = array();
    $res = @$db->query('PRAGMA table_info(' . $table . ')');
    if ($res === false) {
        return $cols;
    }
    while ($row = $res->fetchArray(SQLITE3_ASSOC)) {
        $cols[] = $row['name'];
    }
    return $cols;
}

/**
 * ALTER TABLE selalu menambah kolom di akhir. Kalau database lama kehilangan
 * kolom di TENGAH tabel, semua pembacaan posisional setelahnya bergeser dan
 * migrasi otomatis tidak bisa memperbaikinya tanpa membangun ulang tabel.
 * Di sini kondisi itu dilaporkan supaya ketahuan, bukan diam-diam salah.
 */
function qims_check_positional_invariants($db) {
    foreach (qims_positional_invariants() as $table => $expected) {
        $cols = qims_existing_columns($db, $table);
        foreach ($expected as $index => $name) {
            if (!isset($cols[$index]) || $cols[$index] !== $name) {
                $found = isset($cols[$index]) ? $cols[$index] : '(tidak ada)';
                error_log('[qims] PERINGATAN urutan kolom: ' . $table . '[' . $index
                          . '] seharusnya "' . $name . '" tetapi berisi "' . $found
                          . '". Halaman yang membaca posisional akan menampilkan '
                          . 'nilai salah. Perlu rebuild tabel secara manual.');
            }
        }
    }
}
