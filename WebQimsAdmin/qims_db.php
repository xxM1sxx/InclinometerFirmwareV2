<?php
/**
 * Pembuka database aman untuk seluruh halaman web.
 *
 * Aturan: web TIDAK boleh membuat file database. `new SQLite3($path)` dan
 * `new PDO('sqlite:...')` membuat DB kosong kalau file tidak ada, lalu bootstrap
 * mengisinya dengan identitas default (CE1/tenant0/site0, HM 0). Selalu pakai
 * fungsi di sini.
 *
 * Kompatibel PHP 7.3 (Debian 10): tanpa typed property, match, str_contains.
 */

if (!defined('QIMS_DB_PATH')) {
    define('QIMS_DB_PATH', '/home/user/Apps/qims_logger.db');
}

/**
 * Buka DB sebagai READWRITE tanpa CREATE. Pembaca juga READWRITE, bukan
 * READONLY: pada mode WAL pembaca perlu menulis -shm.
 *
 * @param int $busyMs Tunggu kunci (ms)
 * @return SQLite3
 * @throws Exception 'db_missing' bila file tidak ada, atau error SQLite
 */
function qims_db($busyMs = 3000) {
    if (!is_file(QIMS_DB_PATH)) {
        error_log('[qims] database tidak ada: ' . QIMS_DB_PATH);
        throw new Exception('db_missing');
    }
    $db = new SQLite3(QIMS_DB_PATH, SQLITE3_OPEN_READWRITE);
    $db->enableExceptions(true);
    $db->busyTimeout(intval($busyMs));
    return $db;
}

/**
 * Seperti qims_db() tapi mengembalikan null, bukan melempar.
 */
function qims_db_or_null($busyMs = 3000) {
    try {
        return qims_db($busyMs);
    } catch (Exception $e) {
        error_log('[qims] qims_db gagal: ' . $e->getMessage());
        return null;
    }
}

/**
 * PDO untuk conn.php. Tidak membuat file bila belum ada.
 *
 * @return PDO
 * @throws Exception 'db_missing'
 */
function qims_pdo() {
    if (!is_file(QIMS_DB_PATH)) {
        error_log('[qims] database tidak ada: ' . QIMS_DB_PATH);
        throw new Exception('db_missing');
    }
    $pdo = new PDO('sqlite:' . QIMS_DB_PATH);
    $pdo->setAttribute(PDO::ATTR_ERRMODE, PDO::ERRMODE_EXCEPTION);
    $pdo->exec('PRAGMA busy_timeout = 3000');
    return $pdo;
}

/**
 * Jawab 503 sebagai JSON lalu berhenti. Untuk endpoint API.
 */
function qims_db_unavailable_json() {
    http_response_code(503);
    header('Content-Type: application/json');
    echo json_encode(array('error' => 'db_unavailable'));
    exit;
}

/**
 * Jawab 503 sebagai halaman teks lalu berhenti. Untuk halaman HTML.
 */
function qims_db_unavailable_page() {
    http_response_code(503);
    header('Content-Type: text/plain; charset=utf-8');
    echo "Database tidak tersedia. Hubungi teknisi.";
    exit;
}
