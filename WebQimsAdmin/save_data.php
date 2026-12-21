<?php
/**
 * Semua aksi tulis dari home.php.
 * Wajib login + CSRF (qims_auth.php), validasi sebelum menulis (WB7),
 * tanpa shell string yang bisa disisipi (WB1/WB2/WB13), tanpa sisa produk
 * lain (WB14). Kompatibel PHP 7.3.
 */
ini_set('display_errors', '0');

require_once __DIR__ . '/qims_auth.php';
qims_session_start();
qims_require_login(false);
qims_csrf_require(false);

require_once __DIR__ . '/qims_db.php';
require_once __DIR__ . '/qims_validate.php';
require_once __DIR__ . '/reboot_schedule_helper.php';
require_once __DIR__ . '/syslog_logrotate_helper.php';

function qims_redirect($page = 'home.php')
{
    header('Location: ' . $page);
    exit;
}

function qims_flash($msg)
{
    $_SESSION['flash'] = $msg;
}

/** Nilai POST skalar yang sudah di-trim; array/kosong menjadi ''. */
function post_str($key)
{
    return (isset($_POST[$key]) && !is_array($_POST[$key])) ? trim((string)$_POST[$key]) : '';
}

/** Netmask -> prefix length (1..32); false bila bukan mask kontigu. */
function qims_mask_prefix($mask)
{
    if (!qims_valid_ipv4($mask)) {
        return false;
    }
    $prefix = 0;
    $zeroSeen = false;
    foreach (explode('.', $mask) as $octet) {
        $bits = str_pad(decbin(intval($octet)), 8, '0', STR_PAD_LEFT);
        for ($i = 0; $i < 8; $i++) {
            if ($bits[$i] === '1') {
                if ($zeroSeen) {
                    return false;
                }
                $prefix++;
            } else {
                $zeroSeen = true;
            }
        }
    }
    return $prefix > 0 ? $prefix : false;
}

/** Hostname broker MQTT: IPv4 atau nama bertitik. */
function qims_valid_broker($h)
{
    if (qims_valid_ipv4($h)) {
        return true;
    }
    return is_string($h) && strpos($h, '..') === false
        && preg_match('/^[A-Za-z0-9](?:[A-Za-z0-9.-]{0,251}[A-Za-z0-9])?$/D', $h) === 1;
}

if ($_SERVER['REQUEST_METHOD'] !== 'POST') {
    qims_redirect();
}

require_once __DIR__ . '/conn.php';   // setelah auth: boleh mencetak 503

// ---- General settings: unit, jaringan, MQTT, identitas inclino ----
if (isset($_POST['save_general_settings'])) {
    // Sengaja TIDAK dibatasi Superuser: perilaku lama tetap (operator boleh ubah unit/jaringan/MQTT).
    $unitname = post_str('data_unitname');
    $ip       = post_str('data_ip_address_logger');
    $mask     = post_str('data_subnetmask_logger');
    $gateway  = post_str('data_gateway_logger');
    $broker   = post_str('data_mqtt_broker');
    $port     = post_str('data_mqtt_port');

    $res = qims_validate_inclino_settings(array(
        'unit_id_char'   => post_str('inclino_unit_id_char'),
        'unit_id_number' => post_str('inclino_unit_id_number'),
        'brand'          => post_str('inclino_brand'),
        'unit_type'      => post_str('inclino_unit_type'),
        'tenant'         => post_str('inclino_tenant'),
        'site'           => post_str('inclino_site'),
    ));
    $errors = $res['errors'];

    if (!qims_valid_hostname($unitname)) {
        $errors[] = 'unitname: hanya A-Z a-z 0-9 _ - (1-32 karakter)';
    }
    $prefix = qims_mask_prefix($mask);
    if ($prefix === false) {
        $errors[] = 'subnetmask: bukan netmask IPv4 yang valid';
    }
    if (!qims_valid_ipv4($ip)) {
        $errors[] = 'ip address: bukan IPv4 yang valid';
    }
    if (!qims_valid_ipv4($gateway)) {
        $errors[] = 'gateway: bukan IPv4 yang valid';
    } elseif ($prefix !== false && qims_valid_ipv4($ip)
        && ((ip2long($ip) & ip2long($mask)) !== (ip2long($gateway) & ip2long($mask)))) {
        $errors[] = 'gateway berada di luar subnet IP/mask';
    }
    if (!qims_valid_broker($broker)) {
        $errors[] = 'MQTT broker: hostname atau IPv4 tidak valid';
    }
    if (!preg_match('/^\d{1,5}$/', $port) || intval($port) < 1 || intval($port) > 65535) {
        $errors[] = 'MQTT port: 1..65535';
    }

    if (!empty($errors)) {
        qims_flash('Tidak disimpan: ' . implode('; ', $errors));
        qims_redirect();
    }

    $clean = $res['clean'];
    try {
        $conn->beginTransaction();
        $st = $conn->prepare("UPDATE logger_settings SET unitname = :u, ip_address_logger = :ip,
                                subnetmask_logger = :m, gateway_logger = :gw WHERE id = 1");
        $st->execute(array(':u' => $unitname, ':ip' => $ip, ':m' => $mask, ':gw' => $gateway));

        // Username/password/topic tidak ada di form: jangan ditimpa kosong.
        $st = $conn->prepare("UPDATE TBL_MQTT_SETTING SET Mqtt_ipbroker = :b, Mqtt_port = :p WHERE id = 1");
        $st->execute(array(':b' => $broker, ':p' => intval($port)));

        $st = $conn->prepare("UPDATE TBL_INCLINO_SETTINGS SET unit_id_char = :c, unit_id_number = :n,
                                brand = :br, unit_type = :ut, tenant = :t, site = :s WHERE id = 1");
        $st->execute(array(
            ':c' => $clean['unit_id_char'], ':n' => $clean['unit_id_number'],
            ':br' => $clean['brand'], ':ut' => $clean['unit_type'],
            ':t' => $clean['tenant'], ':s' => $clean['site'],
        ));
        $conn->commit();
    } catch (PDOException $e) {
        if ($conn->inTransaction()) {
            $conn->rollBack();
        }
        error_log('[qims] save_general_settings: ' . $e->getMessage());
        qims_flash('Gagal menyimpan setting.');
        qims_redirect();
    }

    $hosts = "127.0.0.1   localhost\n127.0.1.1   " . $unitname . "\n";
    $eth0 = "[Match]\nName=eth0\nType=ether\n\n[Link]\nRequiredForOnline=yes\n\n[Network]\nDHCP=no\n"
        . "Gateway=" . $gateway . "\nDNS=8.8.8.8\n\n[Address]\nAddress=" . $ip . '/' . $prefix . "\n\n"
        . "[Address]\nAddress=192.168.50.2/30\n\n";
    $interfaces = "source /etc/network/interfaces.d/*\n\nauto lo\niface lo inet loopback\n\n"
        . "auto eth0\niface eth0 inet static\n\t\taddress " . $ip . '/' . $prefix . "\n"
        . "\t\tgateway " . $gateway . "\n\t\tdns-nameserver 192.168.1.1\n\t\tdns-nameserver 8.8.8.8\n"
        . "#IP Alias\nauto eth0:1\niface eth0:1 inet static\n\t\taddress 192.168.50.2\n"
        . "\t\tnetmask 255.255.255.252\n\n\nauto usb0\niface usb0 inet static\n"
        . "\t\taddress 192.168.7.2\n\t\tnetmask 255.255.255.252\n\t\tgateway 192.168.7.1\n";

    try {
        qims_install_root_files(array(
            '/etc/hosts'                        => $hosts,
            '/etc/systemd/network/eth0.network' => $eth0,
            '/etc/network/interfaces'           => $interfaces,
        ));
    } catch (Exception $e) {
        error_log('[qims] save_general_settings files: ' . $e->getMessage());
        qims_flash('Setting tersimpan, tetapi file jaringan gagal dipasang: ' . $e->getMessage());
    }
    qims_redirect();
}

// ---- Rotasi log firmware ----
if (isset($_POST['save_rotation_settings'])) {
    $rotation = post_str('data_logfile_day_rotation');
    if (!preg_match('/^\d{1,4}$/', $rotation) || intval($rotation) < 1 || intval($rotation) > 3650) {
        qims_flash('Tidak disimpan: logfile_day_rotation 1..3650');
        qims_redirect();
    }
    try {
        $st = $conn->prepare("UPDATE logger_settings SET logfile_day_rotation = :r WHERE id = 1");
        $st->execute(array(':r' => intval($rotation)));
    } catch (PDOException $e) {
        error_log('[qims] save_rotation_settings: ' . $e->getMessage());
        qims_flash('Gagal menyimpan rotasi log.');
    }
    qims_redirect();
}

// ---- Rotasi syslog (allowlist) ----
if (isset($_POST['save_syslog_settings'])) {
    $syslog = array(
        'syslog_rotate_count'     => max(1, intval(post_str('data_syslog_rotate_count'))),
        'syslog_rotate_frequency' => post_str('data_syslog_rotate_frequency'),
        'syslog_max_size'         => post_str('data_syslog_max_size'),
        'syslog_compress'         => isset($_POST['data_syslog_compress']) ? 1 : 0,
        'syslog_delaycompress'    => isset($_POST['data_syslog_delaycompress']) ? 1 : 0,
        'syslog_missingok'        => isset($_POST['data_syslog_missingok']) ? 1 : 0,
        'syslog_notifempty'       => isset($_POST['data_syslog_notifempty']) ? 1 : 0,
    );
    if (!in_array($syslog['syslog_rotate_frequency'], array('daily', 'weekly', 'monthly'), true)) {
        $syslog['syslog_rotate_frequency'] = 'daily';
    }
    // maxsize 0 tidak berarti apa-apa di logrotate: kosongkan.
    if ($syslog['syslog_max_size'] !== ''
        && (!preg_match('/^(\d+)([kKmMgG]?)$/', $syslog['syslog_max_size'], $m) || intval($m[1]) < 1)) {
        $syslog['syslog_max_size'] = '';
    }

    try {
        $st = $conn->prepare("UPDATE logger_settings SET syslog_rotate_count = :c,
                                syslog_rotate_frequency = :f, syslog_max_size = :s,
                                syslog_compress = :cm, syslog_delaycompress = :dc,
                                syslog_missingok = :mo, syslog_notifempty = :ne WHERE id = 1");
        $st->execute(array(
            ':c' => $syslog['syslog_rotate_count'], ':f' => $syslog['syslog_rotate_frequency'],
            ':s' => $syslog['syslog_max_size'], ':cm' => $syslog['syslog_compress'],
            ':dc' => $syslog['syslog_delaycompress'], ':mo' => $syslog['syslog_missingok'],
            ':ne' => $syslog['syslog_notifempty'],
        ));
        update_rsyslog_logrotate_config($syslog);
    } catch (Exception $e) {
        error_log('[qims] save_syslog_settings: ' . $e->getMessage());
        qims_flash('Gagal menyimpan setting syslog.');
    }
    qims_redirect();
}

// ---- Jadwal reboot (jam divalidasi sebelum tulis DB) ----
if (isset($_POST['save_reboot_schedule'])) {
    // Kebijakan produk: semua user login boleh mengubah jadwal reboot (hanya menu PSS khusus Superuser).
    $enable = isset($_POST['data_reboot_schedule_enable']) ? 1 : 0;
    $time = post_str('data_reboot_time');
    if (!preg_match('/^([01]\d|2[0-3]):[0-5]\d$/', $time)) {
        qims_flash('Tidak disimpan: jam reboot harus HH:MM');
        qims_redirect();
    }
    try {
        $st = $conn->prepare("UPDATE logger_settings SET reboot_time = :t, schedule_reboot_enable = :e WHERE id = 1");
        $st->execute(array(':t' => $time, ':e' => $enable));
        update_reboot_schedule_cron_config($enable === 1, $time);
    } catch (Exception $e) {
        error_log('[qims] save_reboot_schedule: ' . $e->getMessage());
        qims_flash('Gagal menyimpan jadwal reboot.');
    }
    qims_redirect();
}

// ---- Jam sistem + timezone (WB13) ----
if (isset($_POST['set_date_time'])) {
    // Kebijakan produk: semua user login boleh mengubah jam (validasinya tetap ketat).
    $dt = qims_validate_datetime(post_str('current_date'), post_str('current_time'));
    if ($dt === null) {
        qims_flash('Tidak disimpan: tanggal/jam tidak valid.');
        qims_redirect();
    }
    $tz = post_str('data_timezone');
    if (!preg_match('/^-?\d{1,2}$/', $tz) || intval($tz) < -12 || intval($tz) > 14) {
        qims_flash('Tidak disimpan: timezone harus -12..14');
        qims_redirect();
    }

    $out = array();
    $rc = 1;
    exec('sudo -n /bin/date -s ' . escapeshellarg($dt) . ' 2>&1', $out, $rc);
    if ($rc !== 0) {
        error_log('[qims] date -s gagal rc=' . $rc . ' ' . implode(' ', $out));
        qims_flash('Gagal mengubah jam sistem.');
        qims_redirect();
    }
    exec('sudo -n /sbin/hwclock -w 2>&1', $out, $rc);
    if ($rc !== 0) {
        error_log('[qims] hwclock gagal rc=' . $rc . ' ' . implode(' ', $out));
    }
    // rtc1 (RTC kedua) best-effort, sama seperti versi lama save_data.php.
    @exec('sudo -n /sbin/hwclock -w -f /dev/rtc1 2>/dev/null');
    try {
        $st = $conn->prepare("UPDATE logger_settings SET timezone = :tz WHERE id = 1");
        $st->execute(array(':tz' => intval($tz)));
    } catch (PDOException $e) {
        error_log('[qims] set_date_time: ' . $e->getMessage());
    }
    qims_flash($rc === 0 ? 'Jam sistem dan RTC diset.' : 'Jam sistem diset, RTC gagal ditulis.');
    qims_redirect();
}

// ---- Perintah kalibrasi inclino (allowlist, prepared) ----
if (isset($_POST['send_inclino_cmd'])) {
    $command = post_str('inclino_command');
    if (!in_array($command, array('zero', 'acc', 'horizontal', 'vertical', 'reset_hm'), true)) {
        qims_flash('Perintah tidak dikenal.');
        qims_redirect();
    }
    $ok = false;
    try {
        $db = qims_db();
        $st = $db->prepare("UPDATE TBL_INCLINO_REALTIME SET command = :c WHERE id = 1");
        $st->bindValue(':c', $command, SQLITE3_TEXT);
        $ok = $st->execute() !== false && $db->changes() === 1;
        $db->close();
    } catch (Exception $e) {
        error_log('[qims] send_inclino_cmd: ' . $e->getMessage());
    }
    if (!$ok) {
        qims_flash('Perintah gagal dikirim.');
    }
    qims_redirect();
}

// ---- Setting inclino (validasi seluruhnya dulu) ----
if (isset($_POST['save_inclino_settings'])) {
    $res = qims_validate_inclino_settings(array(
        'sensor_a'                  => post_str('inclino_sensor_a'),
        'sensor_b'                  => post_str('inclino_sensor_b'),
        'warning_percent'           => post_str('inclino_warning_percent'),
        'pitch_diam'                => post_str('inclino_pitch_diam'),
        'roll_diam'                 => post_str('inclino_roll_diam'),
        'incline_diam'              => post_str('inclino_incline_diam'),
        'pitch_travel'              => post_str('inclino_pitch_travel'),
        'roll_travel'               => post_str('inclino_roll_travel'),
        'incline_travel'            => post_str('inclino_incline_travel'),
        'vdiv_ratio'                => post_str('inclino_vdiv_ratio'),
        'voltage_threshold'         => post_str('inclino_voltage_threshold'),
        'tilt_threshold_time_sec'   => post_str('inclino_tilt_threshold_time_sec'),
        'travel_threshold_time_sec' => post_str('inclino_travel_threshold_time_sec'),
    ));
    if (!$res['ok']) {
        qims_flash('Tidak disimpan: ' . implode('; ', $res['errors']));
        qims_redirect();
    }

    $c = $res['clean'];
    try {
        $st = $conn->prepare("UPDATE TBL_INCLINO_SETTINGS SET sensor_a = :sa, sensor_b = :sb,
                                warning_percent = :wp, pitch_diam = :pd, roll_diam = :rd,
                                incline_diam = :ind, pitch_travel = :pt, roll_travel = :rt,
                                incline_travel = :it, vdiv_ratio = :vr, voltage_threshold = :vt,
                                tilt_threshold_time_sec = :tt, travel_threshold_time_sec = :trt
                                WHERE id = 1");
        $st->execute(array(
            ':sa' => $c['sensor_a'], ':sb' => $c['sensor_b'], ':wp' => $c['warning_percent'],
            ':pd' => $c['pitch_diam'], ':rd' => $c['roll_diam'], ':ind' => $c['incline_diam'],
            ':pt' => $c['pitch_travel'], ':rt' => $c['roll_travel'], ':it' => $c['incline_travel'],
            ':vr' => $c['vdiv_ratio'], ':vt' => $c['voltage_threshold'],
            ':tt' => $c['tilt_threshold_time_sec'], ':trt' => $c['travel_threshold_time_sec'],
        ));
    } catch (PDOException $e) {
        error_log('[qims] save_inclino_settings: ' . $e->getMessage());
        qims_flash('Gagal menyimpan setting inclino.');
    }
    qims_redirect();
}

// ---- PSS: hanya setelah gerbang password, DB dibuka di sini (WB14) ----
if (isset($_POST['save_pss_setting'])) {
    if (empty($_SESSION['pss_unlocked'])) {
        qims_flash('Akses PSS ditolak.');
        qims_redirect();
    }
    $host = post_str('pss_mqtt_host');
    $tenant = post_str('tenant');
    $subTenant = post_str('sub_tenant');
    $errors = array();
    if (!qims_valid_broker($host)) {
        $errors[] = 'MQTT host tidak valid';
    }
    if (!preg_match('/^[A-Za-z0-9_-]{1,32}$/', $tenant)) {
        $errors[] = 'tenant tidak valid';
    }
    if ($subTenant !== '' && !preg_match('/^[A-Za-z0-9_-]{1,32}$/', $subTenant)) {
        $errors[] = 'sub tenant tidak valid';
    }
    if (!empty($errors)) {
        qims_flash('Tidak disimpan: ' . implode('; ', $errors));
        qims_redirect();
    }

    $pssPath = '/home/user/Apps/qimsPSS.db';
    if (!is_file($pssPath)) {
        qims_flash('qimsPSS.db tidak ada.');
        qims_redirect();
    }
    try {
        $pss = new SQLite3($pssPath, SQLITE3_OPEN_READWRITE);
        $pss->enableExceptions(true);
        $pss->busyTimeout(3000);
        $st = $pss->prepare("UPDATE TBL_CLIENT_SETTING SET mqttbroker = :h, tenant = :t, subtenant = :s
                                WHERE ID = (SELECT ID FROM TBL_CLIENT_SETTING LIMIT 1)");
        $st->bindValue(':h', $host, SQLITE3_TEXT);
        $st->bindValue(':t', $tenant, SQLITE3_TEXT);
        $st->bindValue(':s', $subTenant, SQLITE3_TEXT);
        $st->execute();
        $pss->close();

        $out = array();
        $rc = 1;
        exec('sudo -n /bin/systemctl restart pssclient 2>&1', $out, $rc);
        if ($rc !== 0) {
            error_log('[qims] restart pssclient rc=' . $rc . ' ' . implode(' ', $out));
            qims_flash('Setting PSS tersimpan, tetapi pssclient gagal di-restart.');
        }
    } catch (Exception $e) {
        error_log('[qims] save_pss_setting: ' . $e->getMessage());
        qims_flash('Gagal menyimpan setting PSS.');
    }
    qims_redirect();
}

qims_redirect();
