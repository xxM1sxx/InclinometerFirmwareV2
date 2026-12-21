<?php
ini_set('display_errors', '0');
require_once 'qims_auth.php';
require_once 'qims_db.php';
qims_session_start();
qims_require_login(false);

// SHA-256 hex dari password gerbang PSS (bukan plaintext)
define('PSS_PASSWORD_SHA256', 'f9f192a1d2633de2d43145e49b9bc8e4f9cbc961d3c4c941957ee1fec1c1f0db');

function h($v) { return htmlspecialchars((string)$v, ENT_QUOTES, 'UTF-8'); }
// shell_exec yang toleran null (perintah gagal / dinonaktifkan)
function sh($cmd) { $o = @shell_exec($cmd); return $o === null ? '' : trim((string)$o); }
// Baris pertama query; array kosong bila gagal
function home_row($db, $sql) {
    if (!$db) { return array(); }
    try {
        $r = $db->query($sql);
        $row = $r ? $r->fetchArray(SQLITE3_BOTH) : false;
        return $row ? $row : array();
    } catch (Exception $e) {
        return array();
    }
}
function gv($row, $i, $d = '') { return (is_array($row) && isset($row[$i])) ? $row[$i] : $d; }

$data_username = $_SESSION['username'];
$db = qims_db_or_null();

$privilege_user = '';
if ($db) {
    try {
        $st = $db->prepare("SELECT * FROM logger_user WHERE username = :u");
        $st->bindValue(':u', $data_username, SQLITE3_TEXT);
        $r = $st->execute();
        $row = $r ? $r->fetchArray(SQLITE3_NUM) : false;
        if ($row) { $privilege_user = gv($row, 3); }
    } catch (Exception $e) {
    }
}
$is_super = ($privilege_user === 'Superuser');

// ---- Handler POST (Post/Redirect/Get) ----
if ($_SERVER['REQUEST_METHOD'] === 'POST') {
    qims_csrf_require(false);
    if (isset($_POST['sync'])) {
        // Kebijakan produk: semua user yang login boleh ubah jam (hanya menu PSS yang khusus Superuser).
        $v = isset($_POST['pc_datetime']) ? (string)$_POST['pc_datetime'] : '';
        $dt = preg_match('/^\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}$/D', $v) ? DateTime::createFromFormat('Y-m-d H:i:s', $v) : false;
        $y = (int)substr($v, 0, 4);
        if ($dt && $dt->format('Y-m-d H:i:s') === $v && $y >= 2024 && $y <= 2099) {
            $o = array();
            exec('sudo -n /bin/date -s ' . escapeshellarg($v), $o, $rc);
            if ($rc === 0) {
                exec('sudo -n /sbin/hwclock -w', $o, $rc2);
                // rtc1 (RTC kedua di board) best-effort: kegagalan tidak menggagalkan sync.
                @exec('sudo -n /sbin/hwclock -w -f /dev/rtc1 2>/dev/null', $o1, $rc3);
                $_SESSION['flash'] = ($rc2 === 0) ? 'Waktu tersinkronisasi.' : 'Waktu sistem diset, tetapi RTC gagal ditulis.';
            } else {
                $_SESSION['flash'] = 'Sinkronisasi waktu gagal.';
            }
        } else {
            $_SESSION['flash'] = 'Waktu PC tidak valid.';
        }
    } elseif (isset($_POST['reboot'])) {
        $_SESSION['flash'] = 'Logger Akan melakukan Reboot Hardware.';
        exec('sudo -n /sbin/reboot');
    } elseif (isset($_POST['check_pss_password'])) {
        $pw = isset($_POST['pss_password']) ? (string)$_POST['pss_password'] : '';
        // Menu PSS tetap khusus Superuser + password gerbang.
        if ($is_super && hash_equals(PSS_PASSWORD_SHA256, hash('sha256', $pw))) {
            $_SESSION['pss_unlocked'] = true;
        } else {
            $_SESSION['pss_wrong'] = true;
        }
    }
    header('Location: home.php');
    exit;
}
$flash = isset($_SESSION['flash']) ? $_SESSION['flash'] : '';
$pss_wrong = !empty($_SESSION['pss_wrong']);
unset($_SESSION['flash'], $_SESSION['pss_wrong']);

// ---- Status sistem (hanya yang ditampilkan) ----
$get_uptime = sh('uptime -p');
$get_diskfree = sh("df --output=avail -h / | sed '1d'");
$carrier = sh('cat /sys/class/net/eth0/carrier');

// ---- Tabel setting ----
$data_setting = home_row($db, "SELECT * FROM logger_settings");
$data_ip_address_logger = gv($data_setting, 1);
$data_subnetmask_logger = gv($data_setting, 2);
$data_gateway_logger = gv($data_setting, 3);
$data_baudrate1 = gv($data_setting, 4);
$data_baudrate2 = gv($data_setting, 5);
$data_baudrate_modbus = gv($data_setting, 6);
$data_comport1 = gv($data_setting, 7);
$data_comport2 = gv($data_setting, 8);
$data_comport_modbus = gv($data_setting, 9);
$data_serial_number = gv($data_setting, 10);
$data_logfile_day_rotation = gv($data_setting, 11);
$data_version_firmware = gv($data_setting, 12);
$data_unitname = gv($data_setting, 13);
$data_reboot_time = gv($data_setting, 18);
$data_timezone = gv($data_setting, 24);

// Sinkron serial dari sn.txt hanya bila berbeda
$sn_raw = @file_get_contents('/var/www/html/sn.txt');
if ($sn_raw !== false && $db) {
    $sn = trim($sn_raw);
    if ($sn !== '' && $sn !== (string)$data_serial_number) {
        try {
            $st = $db->prepare("UPDATE logger_settings SET serial_number = :sn WHERE id = 1");
            $st->bindValue(':sn', $sn, SQLITE3_TEXT);
            $st->execute();
            $data_serial_number = $sn;
        } catch (Exception $e) {
        }
    }
}

$data_reboot_schedule_enable = 0;
$data_reboot_schedule = home_row($db, "SELECT reboot_time, COALESCE(schedule_reboot_enable, 0) AS schedule_reboot_enable FROM logger_settings LIMIT 1");
if ($data_reboot_schedule) {
    $data_reboot_time = isset($data_reboot_schedule['reboot_time']) ? $data_reboot_schedule['reboot_time'] : $data_reboot_time;
    $data_reboot_schedule_enable = isset($data_reboot_schedule['schedule_reboot_enable']) ? intval($data_reboot_schedule['schedule_reboot_enable']) : 0;
}

$data_syslog_rotate_count = 7;
$data_syslog_rotate_frequency = 'daily';
$data_syslog_max_size = '';
$data_syslog_compress = 1;
$data_syslog_delaycompress = 1;
$data_syslog_missingok = 1;
$data_syslog_notifempty = 1;
$data_syslog_settings = home_row($db, "SELECT
    COALESCE(syslog_rotate_count, 7) AS syslog_rotate_count,
    COALESCE(syslog_rotate_frequency, 'daily') AS syslog_rotate_frequency,
    COALESCE(syslog_max_size, '') AS syslog_max_size,
    COALESCE(syslog_compress, 1) AS syslog_compress,
    COALESCE(syslog_delaycompress, 1) AS syslog_delaycompress,
    COALESCE(syslog_missingok, 1) AS syslog_missingok,
    COALESCE(syslog_notifempty, 1) AS syslog_notifempty
    FROM logger_settings LIMIT 1");
if ($data_syslog_settings) {
    $data_syslog_rotate_count = intval($data_syslog_settings['syslog_rotate_count']);
    $data_syslog_rotate_frequency = $data_syslog_settings['syslog_rotate_frequency'];
    $data_syslog_max_size = $data_syslog_settings['syslog_max_size'];
    $data_syslog_compress = intval($data_syslog_settings['syslog_compress']);
    $data_syslog_delaycompress = intval($data_syslog_settings['syslog_delaycompress']);
    $data_syslog_missingok = intval($data_syslog_settings['syslog_missingok']);
    $data_syslog_notifempty = intval($data_syslog_settings['syslog_notifempty']);
}

$data_mqtt_setting = home_row($db, "SELECT * FROM TBL_MQTT_SETTING");
$data_mqtt_broker = gv($data_mqtt_setting, 1);
$data_mqtt_port = gv($data_mqtt_setting, 2);

// TBL_INCLINO_SETTINGS (dibaca per nama)
$data_inclino = home_row($db, "SELECT * FROM TBL_INCLINO_SETTINGS");
        $inclino_sensor_a = isset($data_inclino['sensor_a']) ? $data_inclino['sensor_a'] : '';
        $inclino_sensor_b = isset($data_inclino['sensor_b']) ? $data_inclino['sensor_b'] : '';
        $inclino_warning_percent = isset($data_inclino['warning_percent']) ? $data_inclino['warning_percent'] : '80';
        $inclino_pitch_diam = isset($data_inclino['pitch_diam']) ? $data_inclino['pitch_diam'] : '10';
        $inclino_roll_diam = isset($data_inclino['roll_diam']) ? $data_inclino['roll_diam'] : '10';
        $inclino_incline_diam = isset($data_inclino['incline_diam']) ? $data_inclino['incline_diam'] : '10';
        $inclino_pitch_travel = isset($data_inclino['pitch_travel']) ? $data_inclino['pitch_travel'] : '15';
        $inclino_roll_travel = isset($data_inclino['roll_travel']) ? $data_inclino['roll_travel'] : '15';
        $inclino_incline_travel = isset($data_inclino['incline_travel']) ? $data_inclino['incline_travel'] : '15';
        $inclino_vdiv_ratio = isset($data_inclino['vdiv_ratio']) ? $data_inclino['vdiv_ratio'] : '22.2';
        $inclino_voltage_threshold = isset($data_inclino['voltage_threshold']) ? $data_inclino['voltage_threshold'] : '12';
        $inclino_tilt_threshold_time_sec = isset($data_inclino['tilt_threshold_time_sec']) ? $data_inclino['tilt_threshold_time_sec'] : '0';
        $inclino_travel_threshold_time_sec = isset($data_inclino['travel_threshold_time_sec']) ? $data_inclino['travel_threshold_time_sec'] : '0';
        $inclino_brand = isset($data_inclino['brand']) ? $data_inclino['brand'] : '';
        $inclino_unit_type = isset($data_inclino['unit_type']) ? $data_inclino['unit_type'] : '';
        $inclino_site = isset($data_inclino['site']) ? $data_inclino['site'] : '';
        $inclino_unit_id_char = isset($data_inclino['unit_id_char']) ? $data_inclino['unit_id_char'] : 'CE';
        $inclino_unit_id_number = isset($data_inclino['unit_id_number']) ? $data_inclino['unit_id_number'] : '1';
        $inclino_tenant = isset($data_inclino['tenant']) ? $data_inclino['tenant'] : '';

// TBL_INCLINO_REALTIME
$data_inclino_rt = home_row($db, "SELECT * FROM TBL_INCLINO_REALTIME");
$inclino_rt_sensor1_status = gv($data_inclino_rt, 1, 0) ? 'OK' : 'ERROR';
$inclino_rt_sensor2_status = gv($data_inclino_rt, 2, 0) ? 'OK' : 'ERROR';
$inclino_rt_pitch = number_format((float)gv($data_inclino_rt, 3, 0), 2);
$inclino_rt_roll = number_format((float)gv($data_inclino_rt, 4, 0), 2);
$inclino_rt_incline = number_format((float)gv($data_inclino_rt, 5, 0), 2);
$inclino_rt_temperature = number_format((float)gv($data_inclino_rt, 6, 0), 1);
$inclino_rt_heading = number_format((float)gv($data_inclino_rt, 7, 0), 2);
$inclino_rt_traveling = gv($data_inclino_rt, 8, 0);
$inclino_rt_pitch_zone = gv($data_inclino_rt, 9);
$inclino_rt_roll_zone = gv($data_inclino_rt, 10);
$inclino_rt_incline_zone = gv($data_inclino_rt, 11);
$inclino_rt_event = gv($data_inclino_rt, 12);
$inclino_rt_timestamp = gv($data_inclino_rt, 13);

// DB PSS: tidak dibuat bila tidak ada
$pss_mqtt_host = '';
$pss_mqtt_port = 8883;
$pss_tenant = '';
$pss_sub_tenant = '';
if (is_file('/home/user/Apps/qimsPSS.db')) {
    try {
        $db_pss = new SQLite3('/home/user/Apps/qimsPSS.db', SQLITE3_OPEN_READWRITE);
        $pss_data = home_row($db_pss, "SELECT * FROM TBL_CLIENT_SETTING");
        $pss_mqtt_host = gv($pss_data, 1);
        $pss_tenant = gv($pss_data, 2);
        $pss_sub_tenant = gv($pss_data, 3);
    } catch (Exception $e) {
    }
}

//modem status
$modem_data = array(
    'operator' => '-',
    'status' => '-',
    'transfer_rate' => '-',
    'rssi' => '-',
    'quality' => '-',
    'update_time' => '-'
);
$modem_json_path = '/var/www/html/modem.json';
if (file_exists($modem_json_path)) {
    $modem_json = file_get_contents($modem_json_path);
    $modem_data_temp = json_decode($modem_json, true);
    if (is_array($modem_data_temp)) {
        $modem_data['operator'] = isset($modem_data_temp['operator']) ? $modem_data_temp['operator'] : '-';
        $modem_data['status'] = isset($modem_data_temp['status']) ? $modem_data_temp['status'] : '-';
        $modem_data['transfer_rate'] = isset($modem_data_temp['transfer_rate']) ? $modem_data_temp['transfer_rate'] : '-';
        $modem_data['rssi'] = isset($modem_data_temp['rssi']) ? $modem_data_temp['rssi'] : '-';
        $modem_data['quality'] = isset($modem_data_temp['quality']) ? $modem_data_temp['quality'] : '-';
        // $modem_data['update_time'] = isset($modem_data_temp['update_time']) ? $modem_data_temp['update_time'] : '-';
    }
}
?>
<!DOCTYPE html>
<html lang="en">

<head>
    <meta charset="UTF-8">
    <title>Vimo Zetha</title>
    <style>
    @import url("https://fonts.googleapis.com/css2?family=Nunito:wght@400;700&display=swap");

    *,
    *:before,
    *:after {
        margin: 0;
        padding: 0;
    }

    body {
        font-family: 'Poppins', sans-serif;
        font-size: 16px;
        line-height: 1.0;
        color: #777777;
    }

    h1 {
        font-family: 'Poppins', sans-serif;
        font-size: 24px;
        text-align: center;
        line-height: 1.0;
        color: #777777;
    }

    .container {
        width: calc((100% - 200)/3);
        margin: 0 auto;
        max-width: 90%;
        padding-right: 16px;
        padding-left: 16px;
    }

    section {
        background: #ffffff;
        padding: 100px 0;
    }

    .tab__list {
        display: flex;
        margin-bottom: 24px;
    }

    .tab__item {
        overflow: hidden;
        cursor: pointer;
        padding: 12px 8px;
        margin-right: 24px;
        text-shadow: 0 0 0.5px currentColor;
        letter-spacing: 1px;
        transition: 0.2s;
        font-size: 18px;
        position: relative;
        color: #777777;
    }

    .tab__item:before {
        content: "";
        position: absolute;
        top: 95%;
        left: 0;
        height: 2px;
        width: 100%;
        background: #03a9f4;
        transition: 0.2s;
        visibility: hidden;
        opacity: 0;
    }

    .tab__item.is--active {
        color: #444;
        position: relative;
    }

    .tab__item.is--active:before {
        visibility: visible;
        opacity: 1;
    }

    .tab__content {
        padding: 32px;
        background: #f1f1f1;
        border-radius: 0 10px 10px;
    }

    .tab__content-item {
        display: none;
    }

    .tab__content-item.is--active {
        display: block;
    }

    .tab__content-title {
        padding: 24px 24px 24px 0;
    }

    .tab .tab .tab__item {
        font-size: 16px;
    }

    .tab .tab .tab__content {
        padding: 0;
    }

    .logo_qims {
        position: absolute;
        bottom: 8px;
        left: 16px;
        width: 50px;
        height: 50px;
    }

    table {
        font-family: arial, sans-serif;
        border-collapse: collapse;
        width: 100%;
    }


    td,
    th {
        border: 1px solid #dddddd;
        text-align: left;
        padding: 8px;
    }

    tr:nth-child(even) {
        background-color: #dddddd;
    }

    label {
        display: inline-block;
        width: 250px;
        text-align: left;
    }

    .status-online {
        color: green;
        font-weight: bold;
    }

    .is-stale {
        opacity: 0.5;
    }

    .status-offline {
        color: red;
        font-weight: bold;
    }
    </style>
    <script>
    window.console = window.console || function(t) {};
    </script>
    <script>
    if (document.location.search.match(/type=embed/gi)) {
        window.parent.postMessage("resize", "*");
    }

    // Isi input hidden pc_datetime (YYYY-MM-DD HH:MM:SS) dari jam browser sebelum submit
    function fillPcDatetime(form) {
        function p(n) { return (n < 10 ? '0' : '') + n; }
        var d = new Date();
        form.elements['pc_datetime'].value = d.getFullYear() + '-' + p(d.getMonth() + 1) + '-' + p(d.getDate()) +
            ' ' + p(d.getHours()) + ':' + p(d.getMinutes()) + ':' + p(d.getSeconds());
        return true;
    }
    </script>
</head>

<body>
<?php if ($flash !== '') { ?>
<script>alert(<?php echo json_encode($flash, JSON_HEX_TAG|JSON_HEX_APOS|JSON_HEX_QUOT|JSON_HEX_AMP); ?>);</script>
<?php } ?>
    <h1>Inclinometer</h1>
    <span style="float:right;">
        <h2>Welcome, <?php echo h($_SESSION['username']); ?></h2>
        <h2><a href="action-logout.php">Logout</a></h2>
    </span>
    <section class="section">
        <div class="container">
            <div class="tab">
                <div class="tab__list">
                    <div class="tab__item">
                        Status
                    </div>
                    <div class="tab__item">
                        Settings
                    </div>
                </div>
                <div class="tab__content">
                    <div class="tab__content-item tab">
                        <div class="tab__list">
                            <div class="tab__item">
                                General
                            </div>
                            <div class="tab__item">
                                Parameter
                            </div>
                            <div class="tab__item">
                                Download
                            </div>
                        </div>
                        <div class="tab__content">
                            <div class="tab__content-item">
                                <table>
                                    <tr>
                                        <td width=50%>Unit Name </td>
                                        <td><?php echo h($data_unitname); ?></td>
                                    </tr>
                                    <tr>
                                        <td width=50%>Firmware Version</td>
                                        <td><?php echo h($data_version_firmware);?></td>
                                    </tr>
                                    <tr>
                                        <td width=50%>IP address</td>
                                        <td><?php echo h($data_ip_address_logger); ?></td>
                                    </tr>
                                    <tr>
                                        <td width=50%>Subnetmask</td>
                                        <td><?php echo h($data_subnetmask_logger); ?></td>
                                    </tr>
                                    <tr>
                                        <td width=50%>Gateway</td>
                                        <td><?php echo h($data_gateway_logger); ?></td>
                                    </tr>

                                    <tr>
                                        <td>Logger ID</td>
                                        <td><?php echo h($data_serial_number); ?></td>
                                    </tr>
                                    <tr>
                                        <td>Disk Free</td>
                                        <td><?php echo h($get_diskfree); ?></td>
                                    </tr>
                                    <tr>
                                        <td>Uptime</td>
                                        <td><?php echo h($get_uptime); ?></td>
                                    </tr>
                                    <tr>
										<td>PSS Status</td>
										<td id="pss_status" style="vertical-align: middle;">Checking...</td>
									</tr>
                                    <tr>
                                        <td>Ethernet Modem Status</td>
                                        <td id="modem_ethernet_status">
                                            <?php
                                                
                                                if ($carrier == "1") {
                                                    echo "Ethernet Connected";
                                                } else {
                                                    echo "Ethernet Disconnected";
                                                }
                                                ?>
                                        </td>
                                    </tr>
                                    <tr>
                                        <td>Modem Operator</td>
                                        <td id="modem_operator"><?php echo h($modem_data['operator']); ?></td>
                                    </tr>
                                    <tr>
                                        <td>Modem Status</td>
                                        <td id="modem_status"><?php echo h($modem_data['status']); ?></td>
                                    </tr>
                                    <tr>
                                        <td>Transfer Rate</td>
                                        <td id="modem_transfer_rate"><?php echo h($modem_data['transfer_rate']); ?></td>
                                    </tr>
                                    <tr>
                                        <td>RSSI</td>
                                        <td id="modem_rssi"><?php echo h((string)$modem_data['rssi']); ?></td>
                                    </tr>
                                    <tr>
                                        <td>Modem Signal Quality</td>
                                        <td id="modem_quality"><?php echo h($modem_data['quality']); ?></td>
                                    </tr>
                                    <?php
                                    if ($privilege_user == "Superuser")
                                    {
                                    ?>
                                    <tr>
										<td>PSS Host</td>
										<td><?php echo h($pss_mqtt_host); ?></td>
									</tr>
									<tr>
										<td>Tenant</td>
										<td><?php echo h($pss_tenant); ?></td>
									</tr>
									<tr>
										<td>Sub-Tenant</td>
										<td><?php echo h($pss_sub_tenant); ?></td>
									</tr>
                                    <?php
                                    }
                                    ?>
                                </table>
                            </div>
                            <div class="tab__content-item">
                                <table>
                                    <tr>
                                        <td width=100% style="text-align: center"><b>Inclinometer Realtime Status</b></td>
                                    </tr>
                                </table>
                                <table>
                                    <tr>
                                        <td width=50%>Sensor 1 Status</td>
                                        <td width=50% id="rt_sensor1"><?php echo h($inclino_rt_sensor1_status); ?></td>
                                    </tr>
                                    <tr>
                                        <td>Sensor 2 Status</td>
                                        <td id="rt_sensor2"><?php echo h($inclino_rt_sensor2_status); ?></td>
                                    </tr>
                                </table>
                                <br />
                                <table>
                                    <tr>
                                        <td width=100% style="text-align: center"><b>Sensor Data</b></td>
                                    </tr>
                                </table>
                                <table>
                                    <tr>
                                        <td width=50%>Pitch</td>
                                        <td width=50% id="rt_pitch"><?php echo h($inclino_rt_pitch); ?>°</td>
                                    </tr>
                                    <tr>
                                        <td>Roll</td>
                                        <td id="rt_roll"><?php echo h($inclino_rt_roll); ?>°</td>
                                    </tr>
                                    <tr>
                                        <td>Incline</td>
                                        <td id="rt_incline"><?php echo h($inclino_rt_incline); ?>°</td>
                                    </tr>
                                    <tr>
                                        <td>Heading</td>
                                        <td id="rt_heading"><?php echo h($inclino_rt_heading); ?>°</td>
                                    </tr>
                                    <tr>
                                        <td>Temperature</td>
                                        <td id="rt_temperature"><?php echo h($inclino_rt_temperature); ?>°C</td>
                                    </tr>
                                    <tr>
                                        <td>Traveling Mode</td>
                                        <td id="rt_traveling"><?php echo $inclino_rt_traveling ? 'TRAVELING' : 'STATIONARY';?></td>
                                    </tr>
                                </table>
                                <br />
                                <table>
                                    <tr>
                                        <td width=100% style="text-align: center"><b>Event Status</b></td>
                                    </tr>
                                </table>
                                <table>
                                    <tr>
                                        <td width=50%>Pitch Zone</td>
                                        <td width=50% id="rt_pitch_zone"><?php echo h($inclino_rt_pitch_zone); ?></td>
                                    </tr>
                                    <tr>
                                        <td>Roll Zone</td>
                                        <td id="rt_roll_zone"><?php echo h($inclino_rt_roll_zone); ?></td>
                                    </tr>
                                    <tr>
                                        <td>Incline Zone</td>
                                        <td id="rt_incline_zone"><?php echo h($inclino_rt_incline_zone); ?></td>
                                    </tr>
                                    <tr>
                                        <td>Overall Event</td>
                                        <td id="rt_event"><?php echo h($inclino_rt_event); ?></td>
                                    </tr>
                                </table>
                                <br />
                                <table>
                                    <tr>
                                        <td width=50%>Last Update</td>
                                        <td width=50% id="rt_timestamp"><?php echo h($inclino_rt_timestamp); ?></td>
                                    </tr>
                                </table>
                                <br />
                                <table>
                                    <tr>
                                        <td width=100% style="text-align: center"><b>ADC Traveling Input</b></td>
                                    </tr>
                                </table>
                                <table>
                                    <tr>
                                        <td width=50%>ADC Voltage (pin)</td>
                                        <td width=50% id="rt_adc_voltage">-</td>
                                    </tr>
                                    <tr>
                                        <td>Actual Voltage</td>
                                        <td id="rt_actual_voltage">-</td>
                                    </tr>
                                </table>
                                <br />
                                <table>
                                    <tr>
                                        <td width=100% style="text-align: center"><b>Hour Meter Traveling</b></td>
                                    </tr>
                                </table>
                                <table>
                                    <tr>
                                        <td width=50%>Total Duration</td>
                                        <td width=50% id="rt_hm_total">-</td>
                                    </tr>
                                </table>
                                <form method="post" action="save_data.php" style="display:inline; margin-top:8px">
<?php echo qims_csrf_field(); ?>
                                    <input type="hidden" name="inclino_command" value="reset_hm">
                                    <input type="submit" name="send_inclino_cmd" value="Reset HM Traveling"
                                        onclick="return confirm('Reset Hour Meter Traveling ke 0?')">
                                </form>
                                <br /><br />
                                <table>
                                    <tr>
                                        <td width=100% style="text-align: center"><b>Sensor Commands</b></td>
                                    </tr>
                                </table>
                                <table>
                                    <tr>
                                        <td width=50%>
                                            <form method="post" action="save_data.php" style="display:inline">
<?php echo qims_csrf_field(); ?>
                                                <input type="hidden" name="inclino_command" value="zero">
                                                <input type="submit" name="send_inclino_cmd" value="Zero Z-Axis">
                                            </form>
                                        </td>
                                        <td width=50%>
                                            <form method="post" action="save_data.php" style="display:inline">
<?php echo qims_csrf_field(); ?>
                                                <input type="hidden" name="inclino_command" value="acc">
                                                <input type="submit" name="send_inclino_cmd" value="Acceleration Calibration">
                                            </form>
                                        </td>
                                    </tr>
                                    <tr>
                                        <td>
                                            <form method="post" action="save_data.php" style="display:inline">
<?php echo qims_csrf_field(); ?>
                                                <input type="hidden" name="inclino_command" value="horizontal">
                                                <input type="submit" name="send_inclino_cmd" value="Set Horizontal">
                                            </form>
                                        </td>
                                        <td>
                                            <form method="post" action="save_data.php" style="display:inline">
<?php echo qims_csrf_field(); ?>
                                                <input type="hidden" name="inclino_command" value="vertical">
                                                <input type="submit" name="send_inclino_cmd" value="Set Vertical">
                                            </form>
                                        </td>
                                    </tr>
                                </table>
                            </div>
                            <div class="tab__content-item">
                                <strong>Download Files</strong><br>
                                <iframe src="file_manager.php" id="iFrame1" width="900" height="500">
                                </iframe>

                            </div>

                            <div class="tab__content-item">
                                <strong>Serial Information</strong><br><br>
                                <table>
                                    <tr>
                                        <td>Serial Port Radio</td>
                                        <td>COM<?php echo h($data_comport1); ?></td>
                                        <td>Baudrate</td>
                                        <td><?php echo h($data_baudrate1); ?> bps</td>
                                    </tr>
                                    <tr>
                                        <td>COM Port #2</td>
                                        <td>COM<?php echo h($data_comport2); ?></td>
                                        <td>Baudrate #2</td>
                                        <td><?php echo h($data_baudrate2); ?> bps</td>
                                    </tr>
                                    <tr>
                                        <td>COM Port Modbus</td>
                                        <td>COM<?php echo h($data_comport_modbus); ?></td>
                                        <td>Baudrate Modbus</td>
                                        <td><?php echo h($data_baudrate_modbus); ?> bps</td>
                                    </tr>
                                </table>
                            </div>
                        </div>
                    </div>
                    <div class="tab__content-item tab">
                        <div class="tab__list">
                            <div class="tab__item">
                                General
                            </div>
                            <!-- <div class="tab__item">
								Parameter Analog Input 
							</div> -->
                            <div class="tab__item">
                                System
                            </div>
                            <?php
							if ($privilege_user == "Superuser")
							{
							?>
                            <div class="tab__item" id="pss-tab">
								PSS
							</div>
                            <?php
							}
							?>
                        </div>
                        <div class="tab__content">
                            <div class="tab__content-item">
                                <form method="post" action="save_data.php">
<?php echo qims_csrf_field(); ?>
                                    <label for="unit_name"><strong>Unit Name </strong></label>
                                    <input type="text" id="data_unitname" name="data_unitname"
                                        value="<?php echo h($data_unitname); ?>"><br>
                                    <label for="inclino_unit_id"><strong>Unit ID Char </strong></label>
                                    <select id="inclino_unit_id_char" name="inclino_unit_id_char">
                                        <option value="-" <?php if($inclino_unit_id_char=="-") echo 'selected'; ?>>-</option>
                                        <option value="CE" <?php if($inclino_unit_id_char=="CE") echo 'selected'; ?>>CE</option>
                                        <option value="XCE" <?php if($inclino_unit_id_char=="XCE") echo 'selected'; ?>>XCE</option>
                                    </select><br>
                                    <label for="inclino_unit_id_number"><strong>Unit ID Number </strong></label>
                                    <input type="text" id="inclino_unit_id_number" name="inclino_unit_id_number"
                                        value="<?php echo h($inclino_unit_id_number); ?>"><br>
                                    <label for="inclino_brand"><strong>Brand </strong></label>
                                    <input type="text" id="inclino_brand" name="inclino_brand"
                                        value="<?php echo h($inclino_brand); ?>"><br>
                                    <label for="inclino_unit_type"><strong>Unit Type </strong></label>
                                    <input type="text" id="inclino_unit_type" name="inclino_unit_type"
                                        value="<?php echo h($inclino_unit_type); ?>"><br>
                                    <label for="inclino_tenant"><strong>Tenant </strong></label>
                                    <input type="text" id="inclino_tenant" name="inclino_tenant"
                                        value="<?php echo h($inclino_tenant); ?>"><br>
                                    <label for="inclino_site"><strong>Site </strong></label>
                                    <input type="text" id="inclino_site" name="inclino_site"
                                        value="<?php echo h($inclino_site); ?>"><br>
                                    <br>


                                    <strong>Ethernet Properties</strong><br>
                                    <label for="data_ip_address_logger">IP Address</label>
                                    <input type="text" id="data_ip_address_logger" name="data_ip_address_logger"
                                        value="<?php echo h($data_ip_address_logger); ?>"><br>

                                    <label for="data_subnetmask_logger">Subnetmask</label>
                                    <input type="text" id="data_subnetmask_logger" name="data_subnetmask_logger"
                                        value="<?php echo h($data_subnetmask_logger); ?>"><br>

                                    <label for="data_gateway_logger">Gateway</label>
                                    <input type="text" id="data_gateway_logger" name="data_gateway_logger"
                                        value="<?php echo h($data_gateway_logger); ?>">
                                    <br><br>

                                    <br>
                                    <strong>MQTT SETTING</strong><br>
                                    <label for="data_mqtt_broker">MQTT Broker</label>
                                    <input type="text" id="data_mqtt_broker" name="data_mqtt_broker"
                                        value="<?php echo h($data_mqtt_broker); ?>">
                                    <br>
                                    <label for="data_mqtt_port">MQTT Port</label>
                                    <input type="text" id="data_mqtt_port" name="data_mqtt_port"
                                        value="<?php echo h($data_mqtt_port); ?>">
                                    <br>
                                    <br><br>


                                    <br><br>
                                    <br>

                                    <input type="submit" name="save_general_settings"
                                        value=" Save Changes "><br><br><br>
                                </form>
                            </div>
                            

                            <div class="tab__content-item">
                                <strong>Inclinometer Settings</strong><br><br>
                                <form method="post" action="save_data.php">
<?php echo qims_csrf_field(); ?>
                                    <label for="inclino_sensor_a"><strong>Port Sensor A</strong></label>
                                    <input type="text" id="inclino_sensor_a" name="inclino_sensor_a"
                                        value="<?php echo h($inclino_sensor_a); ?>" style="width:400px"><br>
                                    <label for="inclino_sensor_b"><strong>Port Sensor B</strong></label>
                                    <input type="text" id="inclino_sensor_b" name="inclino_sensor_b"
                                        value="<?php echo h($inclino_sensor_b); ?>" style="width:400px"><br>
                                    <br>
                                    <label for="inclino_warning_percent"><strong>Warning Percent (%)</strong></label>
                                    <input type="text" id="inclino_warning_percent" name="inclino_warning_percent"
                                        value="<?php echo h($inclino_warning_percent); ?>"><br>
                                    <br>
                                    <strong>Threshold Diam (Stationary)</strong><br>
                                    <label for="inclino_pitch_diam">Pitch Danger (°)</label>
                                    <input type="text" id="inclino_pitch_diam" name="inclino_pitch_diam"
                                        value="<?php echo h($inclino_pitch_diam); ?>"><br>
                                    <label for="inclino_roll_diam">Roll Danger (°)</label>
                                    <input type="text" id="inclino_roll_diam" name="inclino_roll_diam"
                                        value="<?php echo h($inclino_roll_diam); ?>"><br>
                                    <label for="inclino_incline_diam">Incline Danger (°)</label>
                                    <input type="text" id="inclino_incline_diam" name="inclino_incline_diam"
                                        value="<?php echo h($inclino_incline_diam); ?>"><br>
                                    <br>
                                    <strong>Threshold Traveling</strong><br>
                                    <label for="inclino_pitch_travel">Pitch Danger (°)</label>
                                    <input type="text" id="inclino_pitch_travel" name="inclino_pitch_travel"
                                        value="<?php echo h($inclino_pitch_travel); ?>"><br>
                                    <label for="inclino_roll_travel">Roll Danger (°)</label>
                                    <input type="text" id="inclino_roll_travel" name="inclino_roll_travel"
                                        value="<?php echo h($inclino_roll_travel); ?>"><br>
                                    <label for="inclino_incline_travel">Incline Danger (°)</label>
                                    <input type="text" id="inclino_incline_travel" name="inclino_incline_travel"
                                        value="<?php echo h($inclino_incline_travel); ?>"><br>
                                    <br>
                                    <strong>ADC Traveling Detection</strong><br>
                                    <label for="inclino_vdiv_ratio">Voltage Divider Ratio</label>
                                    <input type="text" id="inclino_vdiv_ratio" name="inclino_vdiv_ratio"
                                        value="<?php echo h($inclino_vdiv_ratio); ?>"><br>
                                    <label for="inclino_voltage_threshold">Voltage Threshold (V)</label>
                                    <input type="text" id="inclino_voltage_threshold" name="inclino_voltage_threshold"
                                        value="<?php echo h($inclino_voltage_threshold); ?>"><br>
                                    <br>
                                    <strong>Event Threshold Time</strong><br>
                                    <label for="inclino_tilt_threshold_time_sec">Log Miring Minimum (detik)</label>
                                    <input type="text" id="inclino_tilt_threshold_time_sec" name="inclino_tilt_threshold_time_sec"
                                        value="<?php echo h($inclino_tilt_threshold_time_sec); ?>"><br>
                                    <label for="inclino_travel_threshold_time_sec">Log Traveling Minimum (detik)</label>
                                    <input type="text" id="inclino_travel_threshold_time_sec" name="inclino_travel_threshold_time_sec"
                                        value="<?php echo h($inclino_travel_threshold_time_sec); ?>"><br>
                                    <br><br>
                                    <input type="submit" name="save_inclino_settings"
                                        value=" Save Changes "><br><br>
                                </form>
                                <br>
                                <Strong>Schedule Rotation</strong><br>
                                <form method="post" action="save_data.php">
<?php echo qims_csrf_field(); ?>
                                    <label for="data_logfile_day_rotation">Months : </label>
                                    <input type="text" id="data_logfile_day_rotation" name="data_logfile_day_rotation"
                                        value="<?php echo h($data_logfile_day_rotation); ?>">
                                    <input type="submit" name="save_rotation_settings"
                                        value=" Save Changes ">
                                </form><br>

                                <strong>Syslog Rotation</strong><br>
                                <form method="post" action="save_data.php">
<?php echo qims_csrf_field(); ?>
                                    <label for="data_syslog_rotate_count">Rotate Count </label>
                                    <input type="text" id="data_syslog_rotate_count" name="data_syslog_rotate_count"
                                        value="<?php echo h($data_syslog_rotate_count); ?>"><br>
                                    <label for="data_syslog_rotate_frequency">Frequency </label>
                                    <select id="data_syslog_rotate_frequency" name="data_syslog_rotate_frequency">
                                        <option value="daily" <?php echo ($data_syslog_rotate_frequency === 'daily') ? 'selected' : ''; ?>>daily</option>
                                        <option value="weekly" <?php echo ($data_syslog_rotate_frequency === 'weekly') ? 'selected' : ''; ?>>weekly</option>
                                        <option value="monthly" <?php echo ($data_syslog_rotate_frequency === 'monthly') ? 'selected' : ''; ?>>monthly</option>
                                    </select><br>
                                    <label for="data_syslog_max_size">Max Size</label>
                                    <input type="text" id="data_syslog_max_size" name="data_syslog_max_size"
                                        value="<?php echo h($data_syslog_max_size); ?>"><br>
                                    <small>Contoh: 100M, 500k, kosongkan jika tidak dipakai</small><br>
                                    <label><input type="checkbox" name="data_syslog_compress" value="1"
                                        <?php echo ($data_syslog_compress === 1) ? 'checked' : ''; ?>> Compress</label><br>
                                    <label><input type="checkbox" name="data_syslog_delaycompress" value="1"
                                        <?php echo ($data_syslog_delaycompress === 1) ? 'checked' : ''; ?>> Delay Compress</label><br>
                                    <label><input type="checkbox" name="data_syslog_missingok" value="1"
                                        <?php echo ($data_syslog_missingok === 1) ? 'checked' : ''; ?>> Missing OK</label><br>
                                    <label><input type="checkbox" name="data_syslog_notifempty" value="1"
                                        <?php echo ($data_syslog_notifempty === 1) ? 'checked' : ''; ?>> Not If Empty</label><br>
                                    <input type="submit" name="save_syslog_settings" value=" Save Syslog Setting ">
                                </form><br>

                                <Strong>Synchronize</strong><br>
                                <form method="post" onsubmit="return fillPcDatetime(this);">
<?php echo qims_csrf_field(); ?>
                                    <input type="hidden" name="pc_datetime" value="">
                                    <label for="synctime">Synchronize with PC Time </label>
                                    <input type="submit" name="sync" value=" Synchronize Time "><br>
                                </form><br>

                                <strong>Time Settings Manual</strong><br>
                                <form method="post" action="save_data.php">
<?php echo qims_csrf_field(); ?>
                                    <label for="current_date">Set Current Date </label>
                                    <input type="date" id="current_date" name="current_date"
                                        value="<?php echo h(sh('date +"%Y-%m-%d"')); ?>"><br>
                                    <label for="current_time">Set Current Time </label>
                                    <input type="time" id="current_time" name="current_time"
                                        value="<?php echo h(sh('date +"%H:%M"')); ?>"><br />
                                    <label for="data_timezone">Set Timezone (GMT +) </label>
                                    <input type="text" id="data_timezone" name="data_timezone"
                                        value="<?php echo h($data_timezone); ?>">
                                    <input type="submit" name="set_date_time" value=" Set Date Time "><br><br>
                                </form>

                                <strong>Schedule Reboot</strong><br>
                                <form method="post" action="save_data.php">
<?php echo qims_csrf_field(); ?>
                                    <label for="data_reboot_schedule_enable">Enable Schedule </label>
                                    <input type="checkbox" id="data_reboot_schedule_enable" name="data_reboot_schedule_enable" value="1"
                                        <?php echo ($data_reboot_schedule_enable == 1) ? 'checked' : ''; ?>><br>
                                    <label for="data_reboot_time">Reboot Time </label>
                                    <input type="time" id="data_reboot_time" name="data_reboot_time"
                                        value="<?php echo h($data_reboot_time ? $data_reboot_time : '03:00'); ?>"><br>
                                    <input type="submit" name="save_reboot_schedule" value=" Save Schedule "><br><br>
                                </form>

                                <form method="post">
<?php echo qims_csrf_field(); ?>
                                    <label for="Reboot">Reboot </label>
                                    <input type="submit" name="reboot" value="Reboot"><br>
                                </form>
                            </div>

                            <!-- pss-->
<?php
$show_pss_form = !empty($_SESSION['pss_unlocked']);
$wrong_password = $pss_wrong;
?>

                            <?php if ($is_super): ?>
                            <div class="tab__content-item">
								<?php if (!$show_pss_form): ?>
									<form method="post">
<?php echo qims_csrf_field(); ?>
										<p><strong>This setting is protected. Please insert password.</strong></p><br>
										<?php if ($wrong_password): ?>
											<p style="color:red;">Incorrect password. Please try again.</p>
										<?php endif; ?>
										<label for="pss_password">Password:</label>
										<input type="password" id="pss_password" name="pss_password" required>
										<input type="submit" name="check_pss_password" value="Submit">
									</form>
								<?php else: ?>
									<form method="post" action="save_data.php" onsubmit="return validatePSSForm();">
<?php echo qims_csrf_field(); ?>
										<label for="pss_mqtt_host">MQTT Host</label>
										<input type="text" id="pss_mqtt_host" name="pss_mqtt_host" value="<?php echo h($pss_mqtt_host); ?>"><br>

										<label for="tenant">Tenant</label>
										<input type="text" id="tenant" name="tenant" value="<?php echo h($pss_tenant); ?>"><br>

										<label for="sub_tenant">Sub Tenant</label>
										<input type="text" id="sub_tenant" name="sub_tenant" value="<?php echo h($pss_sub_tenant); ?>"><br><br><br>

										<input type="submit" name="save_pss_setting" value="Save Changes"><br><br><br>
									</form>
								<?php endif; ?>
							</div>
                            <?php endif; ?>






                        </div>
                    </div>
                </div>
            </div>
        </div>
    </section>
    <script id="rendered-js">
    // reference from https://www.digitalocean.com/community/tutorials/js-tabs

    const tabs = document.querySelectorAll(".tab");

    function tabify(tab) {
        const tabList = tab.querySelector(".tab__list");

        if (tabList) {
            const tabItems = [...tabList.children];
            const tabContent = tab.querySelector(".tab__content");
            const tabContentItems = [...tabContent.children];
            let tabIndex = 0;

            tabIndex = tabItems.findIndex((item, index) => {
                return [...item.classList].indexOf("is--active") > -1;
            });

            tabIndex > -1 ? tabIndex = tabIndex : tabIndex = 0;

            function setTab(index) {
                tabItems.forEach((x, index) => x.classList.remove("is--active"));
                tabContentItems.forEach((x, index) => x.classList.remove("is--active"));

                tabItems[index].classList.add("is--active");
                tabContentItems[index].classList.add("is--active");
            }

            tabItems.forEach((x, index) =>
                x.addEventListener("click", () => setTab(index)));

            setTab(tabIndex);
            tab.querySelectorAll(".tab").forEach(tabContent => tabify(tabContent));
        }
    }

    tabs.forEach(tabify);
    //# sourceURL=pen.js
    </script>

    <script>
    const host = <?php echo json_encode((string)$pss_mqtt_host, JSON_HEX_TAG|JSON_HEX_APOS|JSON_HEX_QUOT|JSON_HEX_AMP); ?>;
    const port = <?php echo json_encode((string)$pss_mqtt_port, JSON_HEX_TAG|JSON_HEX_APOS|JSON_HEX_QUOT|JSON_HEX_AMP); ?>;

    // Polling berantai: jadwal berikutnya hanya setelah request selesai; berhenti saat tab tersembunyi.
    function startPoll(fn, ms) {
        var timer = null, busy = false;
        function run() {
            timer = null;
            if (busy || document.hidden) { return; }
            busy = true;
            Promise.resolve().then(fn).catch(function () {}).then(function () {
                busy = false;
                if (!document.hidden && timer === null) { timer = setTimeout(run, ms); }
            });
        }
        document.addEventListener('visibilitychange', function () {
            if (!document.hidden && !busy && timer === null) { run(); }
        });
        run();
    }

    // Fetch dengan cek status; 401 -> sesi habis, kembali ke login.
    function fetchChecked(url, wantJson) {
        return fetch(url, { credentials: 'same-origin' }).then(function (response) {
            if (response.status === 401) { window.location.href = 'index.php'; throw new Error('session expired'); }
            if (!response.ok) { throw new Error('HTTP ' + response.status); }
            if (!wantJson) { return response.text(); }
            var ct = response.headers.get('content-type') || '';
            if (ct.indexOf('application/json') === -1) { throw new Error('not JSON'); }
            return response.json();
        });
    }

    // Tandai data basi tanpa menghapus nilai terakhir.
    function setStale(selector, stale) {
        document.querySelectorAll(selector).forEach(function (el) {
            el.classList.toggle('is-stale', stale);
            if (stale) { el.title = 'Data tidak diperbarui (stale)'; } else { el.removeAttribute('title'); }
        });
    }

    function checkPSSStatus() {
        return fetchChecked('check_pss.php?host=' + encodeURIComponent(host) + '&port=' + encodeURIComponent(port), false)
            .then(function (status) {
                var statusCell = document.getElementById('pss_status');
                statusCell.innerText = status;
                statusCell.className = (status.trim() === 'Online') ? 'status-online' : 'status-offline';
            })
            .catch(function () {
                var statusCell = document.getElementById('pss_status');
                if (statusCell.innerText === 'Checking...') { statusCell.innerText = 'Error'; }
                statusCell.classList.add('status-offline', 'is-stale');
                statusCell.title = 'Data tidak diperbarui (stale)';
            });
    }
    startPoll(checkPSSStatus, 5000);
    </script>
    <script>
    function validatePSSForm() {
        const tenant = document.getElementById('tenant').value;
        const subTenant = document.getElementById('sub_tenant').value;

        if (tenant.trim() === '') {
            alert('Tenant tidak boleh kosong!');
            return false;
        }
        if (/\s/.test(tenant)) {
            alert('Tenant tidak boleh mengandung spasi!');
            return false;
        }
        if (/\s/.test(subTenant)) {
            alert('Sub Tenant tidak boleh mengandung spasi!');
            return false;
        }
        return true;
    }
    </script>

    <script>
    function updateRealtimeData() {
        return fetchChecked('api_realtime.php', true)
            .then(function (data) {
                if (data.error) { throw new Error(data.error); }
                document.getElementById('rt_sensor1').textContent = data.sensor1_status;
                document.getElementById('rt_sensor2').textContent = data.sensor2_status;
                document.getElementById('rt_pitch').textContent = data.pitch + '°';
                document.getElementById('rt_roll').textContent = data.roll + '°';
                document.getElementById('rt_incline').textContent = data.incline + '°';
                document.getElementById('rt_heading').textContent = data.heading + '°';
                document.getElementById('rt_temperature').textContent = data.temperature + '°C';
                document.getElementById('rt_traveling').textContent = data.traveling;
                document.getElementById('rt_pitch_zone').textContent = data.pitch_zone;
                document.getElementById('rt_roll_zone').textContent = data.roll_zone;
                document.getElementById('rt_incline_zone').textContent = data.incline_zone;
                document.getElementById('rt_event').textContent = data.event_zone;
                document.getElementById('rt_timestamp').textContent = data.timestamp;
                document.getElementById('rt_adc_voltage').textContent = data.adc_voltage + ' V';
                document.getElementById('rt_actual_voltage').textContent = data.actual_voltage + ' V';
                document.getElementById('rt_hm_total').textContent = data.hm_total_hours + ' Hours';
                setStale('[id^="rt_"]', false);
            })
            .catch(function (err) { console.warn('Realtime fetch error:', err); setStale('[id^="rt_"]', true); });
    }
    startPoll(updateRealtimeData, 2000);

    function updateModemData() {
        return fetchChecked('api_modem.php', true)
            .then(function (data) {
                if (data.error) { throw new Error(data.error); }
                document.getElementById('modem_ethernet_status').textContent = data.ethernet_status;
                document.getElementById('modem_operator').textContent = data.operator;
                document.getElementById('modem_status').textContent = data.status;
                document.getElementById('modem_transfer_rate').textContent = data.transfer_rate;
                document.getElementById('modem_rssi').textContent = data.rssi;
                document.getElementById('modem_quality').textContent = data.quality;
                setStale('[id^="modem_"]', false);
            })
            .catch(function (err) { console.warn('Modem fetch error:', err); setStale('[id^="modem_"]', true); });
    }
    startPoll(updateModemData, 3000);
    </script>

    <center>&#169; Qimtronics</center>
</body>

</html>
