<?php
/**
 * Otentikasi, CSRF, dan token API untuk WebQimsAdmin.
 *
 * - Halaman web: sesi login ($_SESSION['username']) + token CSRF di setiap POST.
 * - Klien API/WebSocket (aplikasi, Postman): token per unit di
 *   /home/user/Apps/ws_token (mode 0600, dibuat saat deploy). Fail-closed:
 *   bila file tidak ada atau kosong, semua aksi tulis lewat token ditolak.
 *
 * Kompatibel PHP 7.3.
 */

if (!defined('QIMS_TOKEN_FILE')) {
    define('QIMS_TOKEN_FILE', '/home/user/Apps/ws_token');
}

/**
 * Mulai sesi dengan cookie HttpOnly + SameSite. Aman dipanggil berulang.
 */
function qims_session_start() {
    if (session_status() === PHP_SESSION_ACTIVE) {
        return;
    }
    session_set_cookie_params(array(
        'lifetime' => 0,
        'path'     => '/',
        'httponly' => true,
        'samesite' => 'Lax',
    ));
    session_start();
}

function qims_is_logged_in() {
    qims_session_start();
    return !empty($_SESSION['username']);
}

/**
 * Hentikan permintaan dengan kode HTTP. Format JSON bila $json true.
 */
function qims_deny($code, $message, $json = false) {
    http_response_code($code);
    if ($json) {
        header('Content-Type: application/json');
        echo json_encode(array('success' => false, 'error' => $message, 'message' => $message));
    } else {
        header('Content-Type: text/plain; charset=utf-8');
        echo $message;
    }
    exit;
}

/**
 * Wajib login. Halaman HTML: redirect ke index.php. API: 401 JSON.
 * Panggil SEBELUM ada output apa pun.
 */
function qims_require_login($json = false) {
    if (qims_is_logged_in()) {
        return;
    }
    if ($json) {
        qims_deny(401, 'login_required', true);
    }
    header('Location: index.php');
    exit;
}

/**
 * Setelah login: ganti ID sesi supaya sesi sebelum login tidak bisa dipakai.
 */
function qims_login_success($username) {
    qims_session_start();
    session_regenerate_id(true);
    $_SESSION['username'] = $username;
    $_SESSION['csrf'] = bin2hex(random_bytes(16));
}

function qims_csrf_token() {
    qims_session_start();
    if (empty($_SESSION['csrf'])) {
        $_SESSION['csrf'] = bin2hex(random_bytes(16));
    }
    return $_SESSION['csrf'];
}

/**
 * Elemen <input hidden> untuk disisipkan di setiap <form method="post">.
 */
function qims_csrf_field() {
    return '<input type="hidden" name="csrf" value="'
        . htmlspecialchars(qims_csrf_token(), ENT_QUOTES, 'UTF-8') . '">';
}

/**
 * Nilai token CSRF untuk dipakai di JavaScript (fetch header X-CSRF-Token).
 */
function qims_csrf_js() {
    return json_encode(qims_csrf_token());
}

function qims_csrf_valid() {
    qims_session_start();
    $sent = '';
    if (isset($_POST['csrf'])) {
        $sent = (string)$_POST['csrf'];
    } elseif (isset($_SERVER['HTTP_X_CSRF_TOKEN'])) {
        $sent = (string)$_SERVER['HTTP_X_CSRF_TOKEN'];
    }
    return $sent !== '' && !empty($_SESSION['csrf']) && hash_equals($_SESSION['csrf'], $sent);
}

/**
 * Wajib: setiap POST harus punya token CSRF yang benar.
 */
function qims_csrf_require($json = false) {
    if ($_SERVER['REQUEST_METHOD'] === 'POST' && !qims_csrf_valid()) {
        qims_deny(403, 'csrf_invalid', $json);
    }
}

/**
 * Token per unit dari file. String kosong bila file tidak ada.
 */
function qims_api_token() {
    $t = @file_get_contents(QIMS_TOKEN_FILE);
    return $t === false ? '' : trim($t);
}

function qims_token_valid($provided) {
    $real = qims_api_token();
    return $real !== '' && is_string($provided) && $provided !== ''
        && hash_equals($real, $provided);
}

/**
 * Ambil token dari header X-QIMS-Token atau parameter 'token'.
 */
function qims_request_token() {
    if (!empty($_SERVER['HTTP_X_QIMS_TOKEN'])) {
        return (string)$_SERVER['HTTP_X_QIMS_TOKEN'];
    }
    if (isset($_REQUEST['token'])) {
        return (string)$_REQUEST['token'];
    }
    return '';
}

/**
 * Otorisasi aksi tulis API: sesi login (+CSRF) ATAU token per unit.
 * Mengembalikan 'session' atau 'token'; menghentikan permintaan bila gagal.
 */
function qims_authorize_write($json = true) {
    if (qims_token_valid(qims_request_token())) {
        return 'token';
    }
    if (qims_is_logged_in()) {
        if (!qims_csrf_valid()) {
            qims_deny(403, 'csrf_invalid', $json);
        }
        return 'session';
    }
    qims_deny(401, 'auth_required', $json);
}
