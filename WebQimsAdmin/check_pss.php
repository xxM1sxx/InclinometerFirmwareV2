<?php
require_once __DIR__ . '/qims_auth.php';
qims_require_login(true);

// Host dari DB (seperti home.php: TBL_CLIENT_SETTING kolom 1), port tetap 8883; parameter query diabaikan.
$host = '';
try {
    if (is_file('/home/user/Apps/qimsPSS.db')) {
        $db = new SQLite3('/home/user/Apps/qimsPSS.db', SQLITE3_OPEN_READWRITE);
        $db->enableExceptions(true);
        $db->busyTimeout(2000);
        $row = $db->query('SELECT * FROM TBL_CLIENT_SETTING')->fetchArray(SQLITE3_NUM);
        $db->close();
        $host = ($row && isset($row[1])) ? trim((string)$row[1]) : '';
    }
} catch (Exception $e) {
    error_log('[qims] check_pss: ' . $e->getMessage());
}
$port = 8883;

$hostOk = preg_match('/^(\d{1,3}\.){3}\d{1,3}$/', $host)
    || preg_match('/^(?=.{1,253}$)[A-Za-z0-9]([A-Za-z0-9-]{0,61}[A-Za-z0-9])?(\.[A-Za-z0-9]([A-Za-z0-9-]{0,61}[A-Za-z0-9])?)*$/', $host);
if (!$hostOk || $port < 1 || $port > 65535) {
    echo "Offline";
    exit;
}

$connection = @fsockopen($host, $port, $errno, $errstr, 1);
if ($connection) {
    fclose($connection);
    echo "Online";
} else {
    echo "Offline";
}
