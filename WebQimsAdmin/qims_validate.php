<?php
/**
 * Validasi setting TBL_INCLINO_SETTINGS. Satu sumber untuk save_data.php dan
 * ws_server.php. Nilai ini dibaca firmware root setiap 5 detik, dan tenant/site
 * menjadi segmen topik MQTT, jadi nilai buruk berdampak langsung ke alat.
 *
 * Kompatibel PHP 7.3.
 */

/**
 * Validasi satu kolom TBL_INCLINO_SETTINGS.
 *
 * @param string $col Nama kolom DB
 * @param mixed  $val Nilai mentah
 * @return array [bool ok, mixed clean, string error]
 */
function qims_validate_inclino_col($col, $val) {
    if (is_array($val) || is_object($val)) {
        return array(false, null, 'bukan nilai skalar');
    }
    $s = trim((string)$val);

    switch ($col) {
        case 'tenant':
        case 'site':
            return preg_match('/^[A-Za-z0-9_-]{1,32}$/', $s)
                ? array(true, $s, '') : array(false, null, "$col: hanya A-Z a-z 0-9 _ - (1-32 karakter)");
        case 'unit_id_char':
            // UI menawarkan "-" untuk unit tanpa prefix; firmware hanya butuh non-kosong.
            return preg_match('/^([A-Z]{1,4}|-)$/', $s)
                ? array(true, $s, '') : array(false, null, 'unit_id_char: 1-4 huruf kapital atau "-"');
        case 'unit_id_number':
            if (!preg_match('/^\d{1,5}$/', $s) || intval($s) < 1 || intval($s) > 65535) {
                return array(false, null, 'unit_id_number: 1..65535');
            }
            return array(true, intval($s), '');
        case 'brand':
        case 'unit_type':
            return preg_match('/^[A-Za-z0-9 ._-]{0,32}$/', $s)
                ? array(true, $s, '') : array(false, null, "$col: karakter tidak diizinkan");
        case 'sensor_a':
        case 'sensor_b':
            // Harus di /dev/, tapi tolak node berbahaya. Denylist, bukan whitelist tty,
            // supaya path eksotis (by-path, rfcomm) tetap boleh.
            if (!preg_match('#^/dev/[A-Za-z0-9_./:+-]+$#', $s) || strpos($s, '..') !== false) {
                return array(false, null, "$col: harus path /dev/... tanpa '..'");
            }
            $denied = array('/dev/mem', '/dev/kmem', '/dev/port', '/dev/zero', '/dev/null',
                            '/dev/random', '/dev/urandom', '/dev/full', '/dev/tty');
            if (in_array($s, $denied, true)) {
                return array(false, null, "$col: node perangkat tidak diizinkan");
            }
            return array(true, $s, '');
        case 'warning_percent':
            return qims_num_range($s, 0.0, 100.0, false, $col);
        case 'pitch_diam':
        case 'roll_diam':
        case 'incline_diam':
        case 'pitch_travel':
        case 'roll_travel':
        case 'incline_travel':
            return qims_num_range($s, 0.0, 90.0, false, $col);
        case 'vdiv_ratio':
        case 'voltage_threshold':
            return qims_num_range($s, 0.0, 1000.0, false, $col);
        case 'tilt_threshold_time_sec':
        case 'travel_threshold_time_sec':
            if (!preg_match('/^\d{1,5}$/', $s) || intval($s) > 86400) {
                return array(false, null, "$col: 0..86400");
            }
            return array(true, intval($s), '');
        default:
            return array(false, null, "$col: kolom tidak dikenal");
    }
}

/**
 * Angka desimal terhingga dalam (min, max]. $incMin true = min boleh sama.
 */
function qims_num_range($s, $min, $max, $incMin, $name) {
    if (!is_numeric($s)) {
        return array(false, null, "$name: bukan angka");
    }
    $f = floatval($s);
    if (!is_finite($f) || $f > $max || ($incMin ? $f < $min : $f <= $min)) {
        return array(false, null, "$name: harus > $min dan <= $max");
    }
    return array(true, $f, '');
}

/**
 * Validasi sekumpulan setting (kolom DB => nilai). Semua-atau-tidak-sama-sekali.
 *
 * @param array $colToVal
 * @return array ['ok'=>bool, 'errors'=>string[], 'clean'=>array]
 */
function qims_validate_inclino_settings($colToVal) {
    $errors = array();
    $clean = array();
    foreach ($colToVal as $col => $val) {
        $r = qims_validate_inclino_col($col, $val);
        if ($r[0]) {
            $clean[$col] = $r[1];
        } else {
            $errors[] = $r[2];
        }
    }
    if (isset($clean['sensor_a']) && isset($clean['sensor_b'])
        && $clean['sensor_a'] === $clean['sensor_b']) {
        $errors[] = 'sensor_a dan sensor_b tidak boleh sama';
    }
    return array('ok' => empty($errors), 'errors' => $errors, 'clean' => $clean);
}

/**
 * Validasi jam sistem dari form: tanggal YYYY-MM-DD atau parseable, jam HH:MM[:SS].
 * Mengembalikan string 'YYYY-MM-DD HH:MM:SS' atau null bila tidak masuk akal.
 */
function qims_validate_datetime($date, $time) {
    $date = trim((string)$date);
    $time = trim((string)$time);
    if (!preg_match('/^([01]\d|2[0-3]):([0-5]\d)(:([0-5]\d))?$/', $time)) {
        return null;
    }
    $ts = strtotime($date);
    if ($ts === false) {
        return null;
    }
    $year = intval(date('Y', $ts));
    if ($year < 2024 || $year > 2099) {
        return null;
    }
    if (strlen($time) === 5) {
        $time .= ':00';
    }
    return date('Y-m-d', $ts) . ' ' . $time;
}

/**
 * Validasi IPv4 untuk jaringan.
 */
function qims_valid_ipv4($ip) {
    return is_string($ip) && filter_var($ip, FILTER_VALIDATE_IP, FILTER_FLAG_IPV4) !== false;
}

/**
 * Nama unit/hostname: huruf, angka, _ dan -, 1..32.
 */
function qims_valid_hostname($h) {
    return is_string($h) && preg_match('/^[A-Za-z0-9_-]{1,32}$/', $h) === 1;
}
