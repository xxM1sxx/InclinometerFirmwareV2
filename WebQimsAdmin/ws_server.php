<?php
/**
 * WebSocket Server for Inclinometer (single process, non-blocking).
 *
 * Features kept from the original:
 * 1. Streaming: push realtime_sensor + setting_excavator every 1 s (auto).
 * 2. Command: write TBL_INCLINO_REALTIME.command.
 * 3. Settings: update TBL_INCLINO_SETTINGS (validated, id=1 only).
 * 4. Log download: event travel / tilt logs for a date range (max 31 days,
 *    max 5 MB per reply).
 *
 * Run: php ws_server.php      (systemd: deploy/qims-ws.service)
 * Connect: ws://<beaglebone-ip>:8080
 *
 * === AUTH (WAJIB) ===
 * 'command' (termasuk reset_hm) dan 'set_settings' memerlukan field "token"
 * di dalam pesan JSON. Nilai token dibaca dari /home/user/Apps/ws_token
 * (mode 0600) dan dibandingkan dengan hash_equals lewat qims_token_valid().
 * File itu harus ada dan berisi token acak; buat dengan deploy/create_token.sh
 * (atau: head -c 32 /dev/urandom | base64 > /home/user/Apps/ws_token;
 * chmod 600 /home/user/Apps/ws_token). Bila file tidak ada/kosong semua aksi
 * tulis ditolak (fail-closed). Baca (streaming, log download) tetap terbuka.
 *
 * === CLIENT -> SERVER (JSON, teks) ===
 *   {"action":"command","command":"zero|acc|horizontal|vertical|reset_hm","token":"..."}
 *   {"action":"set_settings","token":"...","settings":{
 *       "unit_id_char":"CE1", "tenant":"tenant0", ... }}
 *   {"action":"log_traveling","start_date":"26-05-2025","end_date":"26-05-2025"}
 *   {"action":"log_tilt","start_date":"26-05-2025","end_date":"26-05-2025"}
 *
 * === SERVER -> CLIENT (JSON, teks) ===
 *   {"header":"realtime_sensor","data":{...}}          tiap 1 detik
 *   {"header":"setting_excavator","data":{...}}        tiap 1 detik
 *   {"header":"command_response","data":{"success":bool,"message":"..."}}
 *   {"header":"settings_response","data":{"success":bool,"message":"..."}}
 *   {"header":"log_traveling|log_tilt","data":{...}}
 *   {"header":"error","data":{"message":"invalid_json|unknown_action:..."}}
 *
 * Kompatibel PHP 7.3 (Debian 10): tanpa typed property, match, str_contains,
 * nullsafe, arrow function.
 */

require_once __DIR__ . '/qims_db.php';
require_once __DIR__ . '/qims_auth.php';
require_once __DIR__ . '/qims_validate.php';

define('WS_HOST', '0.0.0.0');
define('WS_PORT', 8080);
define('WS_LOG_DIR', '/home/user/Apps/log');

define('WS_MAX_CLIENTS', 20);
define('WS_MAX_HEADER', 8192);        // byte header HTTP handshake
define('WS_HANDSHAKE_TIMEOUT', 5.0);  // detik
define('WS_IDLE_TIMEOUT', 120.0);     // detik, frame apa pun menghitung
define('WS_MAX_MSG', 65536);          // hasil reassembly pesan teks
define('WS_MAX_FRAME', 1048576);      // satu frame mentah
define('WS_MAX_WBUF', 4194304);       // antrean tulis per klien
define('WS_MAX_LOG_BYTES', 3145728);  // isi log per balasan (harus < WS_MAX_WBUF)
define('WS_MAX_LOG_DAYS', 31);

define('WS_NEED_MORE', 0);
define('WS_FRAME_OK', 1);
define('WS_CLOSE_PROTOCOL', 1002);
define('WS_CLOSE_TOO_BIG', 1009);

// ------------------------------------------------------------
// Listener
// ------------------------------------------------------------

$server = @socket_create(AF_INET, SOCK_STREAM, SOL_TCP);
if ($server === false) {
    fwrite(STDERR, '[WS] socket_create gagal: ' . socket_strerror(socket_last_error()) . "\n");
    exit(1);
}
if (!@socket_set_option($server, SOL_SOCKET, SO_REUSEADDR, 1)) {
    fwrite(STDERR, '[WS] setsockopt SO_REUSEADDR gagal: ' . socket_strerror(socket_last_error($server)) . "\n");
    exit(1);
}
if (!@socket_bind($server, WS_HOST, WS_PORT)) {
    fwrite(STDERR, '[WS] bind ' . WS_HOST . ':' . WS_PORT . ' gagal: ' . socket_strerror(socket_last_error($server)) . "\n");
    exit(1);
}
if (!@socket_listen($server, 32)) {
    fwrite(STDERR, '[WS] listen gagal: ' . socket_strerror(socket_last_error($server)) . "\n");
    exit(1);
}
if (!@socket_set_nonblock($server)) {
    fwrite(STDERR, '[WS] set_nonblock server gagal: ' . socket_strerror(socket_last_error($server)) . "\n");
    exit(1);
}

echo '[WS] Server started on ws://' . WS_HOST . ':' . WS_PORT . "\n";

/**
 * Klien: id int => ['sock','rbuf','wbuf','lastActive','created',
 *                   'handshaken','fragOp','frag','closing','overflow'].
 */
$clients = array();
$next_id = 1;
$last_push = 0.0;

while (true) {
    try {
        // 1. Terima koneksi baru; non-blocking segera setelah accept.
        for ($i = 0; $i < 8; $i++) {
            $sock = @socket_accept($server);
            if ($sock === false) {
                socket_clear_error($server);
                break;
            }
            if (!@socket_set_nonblock($sock)) {
                @socket_close($sock);
                continue;
            }
            if (count($clients) >= WS_MAX_CLIENTS) {
                @socket_close($sock);
                continue;
            }
            $now = ws_now();
            $clients[$next_id] = array(
                'sock'       => $sock,
                'rbuf'       => '',
                'wbuf'       => '',
                'lastActive' => $now,
                'created'    => $now,
                'handshaken' => false,
                'fragOp'     => 0,
                'frag'       => '',
                'closing'    => false,
                'overflow'   => false,
            );
            $next_id++;
            echo '[WS] Client connected. Total: ' . count($clients) . "\n";
        }

        // 2. socket_select baca, timeout 50 ms.
        $read = array($server);
        foreach ($clients as $c) {
            $read[] = $c['sock'];
        }
        $write = null;
        $except = null;
        $n = @socket_select($read, $write, $except, 0, 50000);
        if ($n === false) {
            socket_clear_error($server);
            $read = array();
        }

        $dead = array();

        // 3. Baca data siap; proses handshake / frame.
        foreach ($read as $sock) {
            if ($sock === $server) {
                continue;
            }
            $id = ws_find_id($clients, $sock);
            if ($id === null || !isset($clients[$id]) || $clients[$id]['closing']) {
                continue;
            }
            $data = @socket_read($sock, 65536);
            if ($data === false) {
                $err = socket_last_error($sock);
                socket_clear_error($sock);
                if ($err === SOCKET_EAGAIN || $err === SOCKET_EWOULDBLOCK) {
                    continue; // tidak ada data
                }
                $dead[$id] = true;
                continue;
            }
            if ($data === '') {
                $dead[$id] = true; // EOF
                continue;
            }
            $clients[$id]['rbuf'] .= $data;
            $clients[$id]['lastActive'] = ws_now();
            if (!ws_process($clients[$id])) {
                $clients[$id]['closing'] = true;
            }
        }

        // 4. Tulis antrean (partial write disimpan, dicoba lagi tiap loop).
        foreach ($clients as $id => $c) {
            if (isset($dead[$id]) || $c['wbuf'] === '') {
                continue;
            }
            if (!ws_flush($clients[$id])) {
                $dead[$id] = true;
            }
        }

        // 5. Push sensor tiap 1 detik memakai jam monotonic.
        $now = ws_now();
        if ($now - $last_push >= 1.0 && ws_has_client($clients)) {
            $last_push = $now;
            $sensor = read_sensor_realtime();
            $setting = read_setting_excavator();
            foreach ($clients as $id => $c) {
                if (!isset($dead[$id]) && $c['handshaken'] && !$c['closing']) {
                    ws_send($clients[$id], $sensor);
                    ws_send($clients[$id], $setting);
                }
            }
        }

        // 6. Batas waktu dan status.
        $now = ws_now();
        foreach ($clients as $id => $c) {
            if (isset($dead[$id])) {
                continue;
            }
            if ($c['overflow']) {
                error_log('[WS] antrean tulis > 4 MB, klien diputus');
                $dead[$id] = true;
                continue;
            }
            if ($c['closing'] && $c['wbuf'] === '') {
                $dead[$id] = true;
                continue;
            }
            if (!$c['handshaken'] && $now - $c['created'] > WS_HANDSHAKE_TIMEOUT) {
                $dead[$id] = true;
                continue;
            }
            if ($now - $c['lastActive'] > WS_IDLE_TIMEOUT) {
                $dead[$id] = true;
            }
        }

        // 7. Hapus setelah iterasi, tanpa reindex.
        foreach ($dead as $id => $ignored) {
            if (!isset($clients[$id])) {
                continue;
            }
            @socket_close($clients[$id]['sock']);
            unset($clients[$id]);
            echo '[WS] Client disconnected. Total: ' . count($clients) . "\n";
        }
    } catch (Throwable $e) {
        // Satu pesan/DB buruk tidak boleh mematikan server.
        error_log('[WS] loop error: ' . $e->getMessage() . ' @' . $e->getFile() . ':' . $e->getLine());
    }
}

// ------------------------------------------------------------
// Jam dan utilitas klien
// ------------------------------------------------------------

function ws_now() {
    return hrtime(true) / 1000000000.0;
}

function ws_has_client(array $clients) {
    foreach ($clients as $c) {
        if ($c['handshaken'] && !$c['closing']) {
            return true;
        }
    }
    return false;
}

function ws_find_id(array $clients, $sock) {
    foreach ($clients as $id => $c) {
        if ($c['sock'] === $sock) {
            return $id;
        }
    }
    return null;
}

// ------------------------------------------------------------
// Websocket protocol
// ------------------------------------------------------------

/**
 * Balasan handshake, atau false bila permintaan tidak valid.
 * Sec-WebSocket-Key wajib ada dan base64 dari tepat 16 byte.
 */
function ws_handshake_response($head) {
    $lines = explode("\r\n", $head);
    $request = array_shift($lines);
    if (strpos($request, 'GET ') !== 0) {
        return false;
    }
    $key = null;
    $upgrade = false;
    $connection = false;
    foreach ($lines as $line) {
        $pos = strpos($line, ':');
        if ($pos === false) {
            continue;
        }
        $name = strtolower(trim(substr($line, 0, $pos)));
        $val = trim(substr($line, $pos + 1));
        if ($name === 'sec-websocket-key') {
            $key = $val;
        } elseif ($name === 'upgrade') {
            $upgrade = stripos($val, 'websocket') !== false;
        } elseif ($name === 'connection') {
            $connection = stripos($val, 'upgrade') !== false;
        }
    }
    if ($key === null || !$upgrade || !$connection) {
        return false;
    }
    $raw = base64_decode($key, true);
    if ($raw === false || strlen($raw) !== 16) {
        return false;
    }
    $accept = base64_encode(sha1($key . '258EAFA5-E914-47DA-95CA-C5AB0DC85B11', true));
    return "HTTP/1.1 101 Switching Protocols\r\n"
        . "Upgrade: websocket\r\n"
        . "Connection: Upgrade\r\n"
        . "Sec-WebSocket-Accept: $accept\r\n\r\n";
}

function ws_http_error(array &$c, $status) {
    $c['wbuf'] .= "HTTP/1.1 $status\r\nConnection: close\r\nContent-Length: 0\r\n\r\n";
}

/**
 * Proses semua frame lengkap di rbuf. false = harus ditutup (close sudah diantre).
 */
function ws_process(array &$c) {
    if (!$c['handshaken']) {
        if (strlen($c['rbuf']) > WS_MAX_HEADER) {
            ws_http_error($c, '431 Request Header Fields Too Large');
            return false;
        }
        $end = strpos($c['rbuf'], "\r\n\r\n");
        if ($end === false) {
            return true; // tunggu header lengkap
        }
        if ($end > WS_MAX_HEADER) {
            ws_http_error($c, '431 Request Header Fields Too Large');
            return false;
        }
        $head = substr($c['rbuf'], 0, $end);
        $c['rbuf'] = (string)substr($c['rbuf'], $end + 4);
        $resp = ws_handshake_response($head);
        if ($resp === false) {
            ws_http_error($c, '400 Bad Request');
            return false;
        }
        $c['wbuf'] .= $resp;
        $c['handshaken'] = true;
    }

    while (true) {
        $opcode = 0;
        $payload = '';
        $fin = false;
        $r = ws_parse_frame($c['rbuf'], $opcode, $payload, $fin);
        if ($r === WS_NEED_MORE) {
            return true;
        }
        if ($r !== WS_FRAME_OK) {
            ws_queue_close($c, $r);
            return false;
        }
        $c['lastActive'] = ws_now();

        // Control frame: FIN wajib, payload <= 125.
        if ($opcode >= 0x8) {
            if (!$fin || strlen($payload) > 125 || $opcode > 0xA) {
                ws_queue_close($c, WS_CLOSE_PROTOCOL);
                return false;
            }
            if ($opcode === 0x9) {
                ws_queue_frame($c, 0xA, $payload); // pong
                continue;
            }
            if ($opcode === 0xA) {
                continue; // pong
            }
            ws_queue_close($c, 1000); // jawab close
            return false;
        }

        if ($opcode === 0x0) { // continuation
            if ($c['fragOp'] === 0) {
                ws_queue_close($c, WS_CLOSE_PROTOCOL);
                return false;
            }
            if ($c['fragOp'] === 1) {
                if (strlen($c['frag']) + strlen($payload) > WS_MAX_MSG) {
                    ws_queue_close($c, WS_CLOSE_TOO_BIG);
                    return false;
                }
                $c['frag'] .= $payload;
            }
            if ($fin) {
                $isText = $c['fragOp'] === 1;
                $msg = $c['frag'];
                $c['frag'] = '';
                $c['fragOp'] = 0;
                if ($isText) {
                    ws_dispatch($c, $msg);
                }
            }
            continue;
        }

        if ($opcode === 0x1 || $opcode === 0x2) {
            if ($c['fragOp'] !== 0) {
                ws_queue_close($c, WS_CLOSE_PROTOCOL);
                return false;
            }
            if ($fin) {
                if ($opcode === 0x1) {
                    if (strlen($payload) > WS_MAX_MSG) {
                        ws_queue_close($c, WS_CLOSE_TOO_BIG);
                        return false;
                    }
                    ws_dispatch($c, $payload);
                }
                continue; // binary diabaikan
            }
            if ($opcode === 1 && strlen($payload) > WS_MAX_MSG) {
                ws_queue_close($c, WS_CLOSE_TOO_BIG);
                return false;
            }
            $c['fragOp'] = $opcode;
            $c['frag'] = ($opcode === 1) ? $payload : '';
            continue;
        }

        ws_queue_close($c, WS_CLOSE_PROTOCOL);
        return false;
    }
}

/**
 * Ambil satu frame dari buf.
 * @return int WS_NEED_MORE, WS_FRAME_OK, atau kode close (1002/1009)
 */
function ws_parse_frame(&$buf, &$opcode, &$payload, &$fin) {
    $n = strlen($buf);
    if ($n < 2) {
        return WS_NEED_MORE;
    }
    $b0 = ord($buf[0]);
    $b1 = ord($buf[1]);
    $opcode = $b0 & 0x0F;
    $fin = ($b0 & 0x80) !== 0;
    $masked = ($b1 & 0x80) !== 0;
    $len = $b1 & 0x7F;
    $off = 2;

    if ($len === 126) {
        if ($n < 4) {
            return WS_NEED_MORE;
        }
        $u = unpack('n', substr($buf, 2, 2));
        $len = $u[1];
        $off = 4;
    } elseif ($len === 127) {
        if ($n < 10) {
            return WS_NEED_MORE;
        }
        // 32-bit PHP: high word harus 0 karena batas frame 1 MB.
        $hi = unpack('N', substr($buf, 2, 4));
        $lo = unpack('N', substr($buf, 6, 4));
        if ($hi[1] !== 0) {
            return WS_CLOSE_TOO_BIG;
        }
        $len = $lo[1];
        $off = 10;
    }

    if (!$masked) {
        return WS_CLOSE_PROTOCOL; // frame klien wajib masked
    }
    if ($len > WS_MAX_FRAME) {
        return WS_CLOSE_TOO_BIG;
    }
    if ($n < $off + 4 + $len) {
        return WS_NEED_MORE;
    }

    $mask = substr($buf, $off, 4);
    $off += 4;
    $payload = '';
    if ($len > 0) {
        $payload = substr($buf, $off, $len);
        $payload = $payload ^ str_repeat($mask, intdiv($len + 3, 4));
    }
    $buf = (string)substr($buf, $off + $len);
    return WS_FRAME_OK;
}

function ws_encode_frame($opcode, $payload) {
    $len = strlen($payload);
    $head = chr(0x80 | ($opcode & 0x0F));
    if ($len <= 125) {
        $head .= chr($len);
    } elseif ($len <= 65535) {
        $head .= chr(126) . pack('n', $len);
    } else {
        $head .= chr(127) . pack('NN', 0, $len); // 64-bit, high word 0
    }
    return $head . $payload;
}

function ws_queue_frame(array &$c, $opcode, $payload) {
    if ($c['overflow']) {
        return false;
    }
    $frame = ws_encode_frame($opcode, $payload);
    if (strlen($c['wbuf']) + strlen($frame) > WS_MAX_WBUF) {
        $c['overflow'] = true;
        return false;
    }
    $c['wbuf'] .= $frame;
    return true;
}

function ws_queue_close(array &$c, $code) {
    ws_queue_frame($c, 0x8, pack('n', $code));
}

function ws_send(array &$c, $obj) {
    $json = json_encode($obj, JSON_INVALID_UTF8_SUBSTITUTE);
    if ($json === false) {
        error_log('[WS] json_encode gagal: ' . json_last_error_msg());
        ws_queue_close($c, 1011);
        $c['closing'] = true;
        return;
    }
    ws_queue_frame($c, 0x1, $json);
}

/**
 * Tulis sebanyak mungkin dari wbuf. true = lanjutkan (mungkin EAGAIN).
 */
function ws_flush(array &$c) {
    while ($c['wbuf'] !== '') {
        $n = @socket_write($c['sock'], $c['wbuf'], strlen($c['wbuf']));
        if ($n === false) {
            $err = socket_last_error($c['sock']);
            socket_clear_error($c['sock']);
            if ($err === SOCKET_EAGAIN || $err === SOCKET_EWOULDBLOCK) {
                return true;
            }
            return false;
        }
        if ($n <= 0) {
            return true;
        }
        $c['wbuf'] = (string)substr($c['wbuf'], $n);
    }
    return true;
}

// ------------------------------------------------------------
// Message dispatch
// ------------------------------------------------------------

function ws_dispatch(array &$c, $json) {
    $msg = json_decode($json, true);
    if (!is_array($msg) || json_last_error() !== JSON_ERROR_NONE) {
        ws_send($c, array('header' => 'error', 'data' => array('message' => 'invalid_json')));
        return;
    }
    ws_send($c, handle_action($msg));
}

function handle_action(array $msg) {
    $action = (isset($msg['action']) && is_string($msg['action'])) ? $msg['action'] : '';
    switch ($action) {
        case 'command':
            return handle_command($msg);
        case 'set_settings':
            return handle_set_settings($msg);
        case 'log_traveling':
            return handle_log_download($msg, 'eventtravel');
        case 'log_tilt':
            return handle_log_download($msg, 'eventmiring');
        default:
            return array('header' => 'error', 'data' => array('message' => 'unknown_action:' . $action));
    }
}

function ws_db_error($header) {
    return array('header' => $header, 'data' => array('error' => 'db_unavailable'));
}

function handle_command(array $msg) {
    $token = isset($msg['token']) ? $msg['token'] : '';
    if (!qims_token_valid($token)) {
        return array('header' => 'command_response',
            'data' => array('success' => false, 'message' => 'auth_required'));
    }

    $valid = array('zero', 'acc', 'horizontal', 'vertical', 'reset_hm');
    if (!isset($msg['command']) || !is_string($msg['command'])
        || !in_array($msg['command'], $valid, true)) {
        return array('header' => 'command_response',
            'data' => array('success' => false,
                'message' => 'invalid_command_valid:' . implode(',', $valid)));
    }
    $command = $msg['command'];

    try {
        $db = qims_db(3000);
        $stmt = $db->prepare('UPDATE TBL_INCLINO_REALTIME SET command = :cmd WHERE id = 1');
        if ($stmt === false) {
            $db->close();
            return ws_db_error('command_response');
        }
        $stmt->bindValue(':cmd', $command, SQLITE3_TEXT);
        if ($stmt->execute() === false) {
            $stmt->close();
            $db->close();
            return ws_db_error('command_response');
        }
        $changed = $db->changes();
        $stmt->close();
        $db->close();
    } catch (Throwable $e) {
        error_log('[WS] command: ' . $e->getMessage());
        return ws_db_error('command_response');
    }

    if ($changed !== 1) {
        return array('header' => 'command_response',
            'data' => array('success' => false, 'message' => 'db_row_missing'));
    }
    return array('header' => 'command_response',
        'data' => array('success' => true, 'message' => 'command_' . $command . '_sent'));
}

function handle_set_settings(array $msg) {
    $token = isset($msg['token']) ? $msg['token'] : '';
    if (!qims_token_valid($token)) {
        return array('header' => 'settings_response',
            'data' => array('success' => false, 'message' => 'auth_required'));
    }

    $settings = isset($msg['settings']) ? $msg['settings'] : null;
    if (!is_array($settings)) {
        return array('header' => 'settings_response',
            'data' => array('success' => false, 'message' => 'missing_settings_object'));
    }

    // Nama field klien => kolom DB. Kunci mengikuti streaming setting_excavator.
    $allowed = array(
        'unit_id_char'                  => 'unit_id_char',
        'unit_id_number'                => 'unit_id_number',
        'brand'                         => 'brand',
        'unit_type'                     => 'unit_type',
        'tenant'                        => 'tenant',
        'site'                          => 'site',
        'sensor_a'                      => 'sensor_a',
        'sensor_b'                      => 'sensor_b',
        'warning_percent'               => 'warning_percent',
        'threshold_pitch_stationary'    => 'pitch_diam',
        'threshold_roll_stationary'     => 'roll_diam',
        'threshold_incline_stationary'  => 'incline_diam',
        'threshold_pitch_traveling'     => 'pitch_travel',
        'threshold_roll_traveling'      => 'roll_travel',
        'threshold_incline_traveling'   => 'incline_travel',
        'voltage_divider_ratio'         => 'vdiv_ratio',
        'threshold_hm_traveling'        => 'voltage_threshold',
        'threshold_time_tilt'           => 'tilt_threshold_time_sec',
        'threshold_time_traveling'      => 'travel_threshold_time_sec',
    );

    $cols = array();
    foreach ($settings as $key => $val) {
        if (isset($allowed[$key])) {
            $cols[$allowed[$key]] = $val;
        }
    }
    if (empty($cols)) {
        return array('header' => 'settings_response',
            'data' => array('success' => false, 'message' => 'no_valid_settings_provided'));
    }

    $check = qims_validate_inclino_settings($cols);
    if (!$check['ok']) {
        return array('header' => 'settings_response',
            'data' => array('success' => false, 'message' => 'invalid: ' . $check['errors'][0]));
    }
    $clean = $check['clean'];

    $sets = array();
    foreach ($clean as $col => $val) {
        $sets[] = "$col = :$col";
    }
    $sql = 'UPDATE TBL_INCLINO_SETTINGS SET ' . implode(', ', $sets) . ' WHERE id=1';

    try {
        $db = qims_db(3000);
        $stmt = $db->prepare($sql);
        if ($stmt === false) {
            $db->close();
            return ws_db_error('settings_response');
        }
        foreach ($clean as $col => $val) {
            $type = is_int($val) ? SQLITE3_INTEGER : (is_float($val) ? SQLITE3_FLOAT : SQLITE3_TEXT);
            $stmt->bindValue(':' . $col, $val, $type);
        }
        if ($stmt->execute() === false) {
            $stmt->close();
            $db->close();
            return ws_db_error('settings_response');
        }
        $changed = $db->changes();
        $stmt->close();
        $db->close();
    } catch (Throwable $e) {
        error_log('[WS] set_settings: ' . $e->getMessage());
        return ws_db_error('settings_response');
    }

    if ($changed !== 1) {
        return array('header' => 'settings_response',
            'data' => array('success' => false, 'message' => 'db_row_missing'));
    }
    return array('header' => 'settings_response',
        'data' => array('success' => true, 'message' => 'updated:' . implode(',', array_keys($clean))));
}

/**
 * Tanggal dd-mm-yyyy -> timestamp 00:00, atau null.
 * Tahun dibatasi 1970..2037 karena time_t 32-bit di BeagleBone.
 */
function ws_parse_date($s) {
    if (!is_string($s) || !preg_match('/^(\d{2})-(\d{2})-(\d{4})$/', $s, $m)) {
        return null;
    }
    $d = intval($m[1]);
    $mo = intval($m[2]);
    $y = intval($m[3]);
    if ($y < 1970 || $y > 2037 || !checkdate($mo, $d, $y)) {
        return null;
    }
    return mktime(0, 0, 0, $mo, $d, $y);
}

function handle_log_download(array $msg, $log_prefix) {
    $header = ($log_prefix === 'eventtravel') ? 'log_traveling' : 'log_tilt';

    $start_date = isset($msg['start_date']) ? $msg['start_date'] : '';
    $end_date = isset($msg['end_date']) ? $msg['end_date'] : '';
    if ($start_date === '' || $end_date === '') {
        return array('header' => $header,
            'data' => array('error' => 'missing_start_date_or_end_date_dd-mm-yyyy'));
    }

    $start_ts = ws_parse_date($start_date);
    $end_ts = ws_parse_date($end_date);
    if ($start_ts === null || $end_ts === null) {
        return array('header' => $header,
            'data' => array('error' => 'invalid_date_format_use_dd-mm-yyyy'));
    }
    if ($end_ts < $start_ts) {
        return array('header' => $header,
            'data' => array('error' => 'end_date_must_be_greater_than_or_equal_to_start_date'));
    }
    if (intval(round(($end_ts - $start_ts) / 86400)) + 1 > WS_MAX_LOG_DAYS) {
        return array('header' => $header,
            'data' => array('error' => 'range_too_large_max_' . WS_MAX_LOG_DAYS . '_days'));
    }

    $content = '';
    $truncated = false;
    $seen = array();
    $files_found = array();

    for ($ts = $start_ts; $ts <= $end_ts; $ts += 86400) {
        $year = date('Y', $ts);
        $month = date('m', $ts);
        $day = date('d', $ts);
        $dirs = glob(WS_LOG_DIR . '/*/Year_' . $year . '/Month_' . $month);
        if (!is_array($dirs)) {
            continue;
        }
        foreach ($dirs as $dir) {
            $found = glob($dir . '/' . $log_prefix . '_*' . $year . $month . $day . '*');
            if (!is_array($found)) {
                continue;
            }
            foreach ($found as $f) {
                if (isset($seen[$f])) {
                    continue; // dedupe per path lengkap
                }
                $seen[$f] = true;
                $files_found[] = basename($f);
                if (strlen($content) >= WS_MAX_LOG_BYTES) {
                    $truncated = true;
                    break 3;
                }
                $chunk = @file_get_contents($f);
                if ($chunk === false || $chunk === '') {
                    continue;
                }
                $room = WS_MAX_LOG_BYTES - strlen($content);
                if (strlen($chunk) > $room) {
                    $content .= substr($chunk, 0, $room);
                    $truncated = true;
                    break 3;
                }
                $content .= $chunk;
                if (substr($content, -1) !== "\n") {
                    $content .= "\n";
                }
            }
        }
    }

    if (empty($files_found)) {
        return array('header' => $header, 'data' => array(
            'start_date' => $start_date,
            'end_date'   => $end_date,
            'content'    => '',
            'error'      => 'no_log_files_found_in_this_date_range',
        ));
    }

    $data = array(
        'start_date' => $start_date,
        'end_date'   => $end_date,
        'content'    => $content,
    );
    if ($truncated) {
        $data['truncated'] = true;
    }
    return array('header' => $header, 'data' => $data);
}

// ------------------------------------------------------------
// Sensor & settings (dibaca sekali per detik)
// ------------------------------------------------------------

function read_sensor_realtime() {
    try {
        $db = qims_db(3000);
        $rt = $db->querySingle('SELECT * FROM TBL_INCLINO_REALTIME WHERE id=1', true);
        $st = $db->querySingle('SELECT unit_id_char, unit_id_number FROM TBL_INCLINO_SETTINGS WHERE id=1', true);
        $db->close();
    } catch (Throwable $e) {
        error_log('[WS] read_sensor_realtime: ' . $e->getMessage());
        return ws_db_error('realtime_sensor');
    }

    if (!is_array($rt)) {
        return array('header' => 'realtime_sensor', 'data' => array('error' => 'no data'));
    }
    $st = is_array($st) ? $st : array();
    $hm = isset($rt['hm_total_seconds']) ? floatval($rt['hm_total_seconds']) : 0.0;

    return array(
        'header' => 'realtime_sensor',
        'data' => array(
            'unit_id' => (isset($st['unit_id_char']) ? $st['unit_id_char'] : '-')
                . (isset($st['unit_id_number']) ? $st['unit_id_number'] : '0'),
            'pitch' => round(floatval($rt['pitch']), 3),
            'roll' => round(floatval($rt['roll']), 3),
            'incline' => round(floatval($rt['incline']), 3),
            'temperature' => round(floatval($rt['temperature']), 1),
            'heading' => round(floatval($rt['heading']), 2),
            'hm_traveling_total_sec' => intval($hm),
            'hm_traveling_total_hour' => round($hm / 3600.0, 2),
            'date' => date('d-m-Y'),
            'time' => date('H:i:s'),
            'sensor_1_status' => !empty($rt['sensor1_ok']) ? 1 : 0,
            'sensor_2_status' => !empty($rt['sensor2_ok']) ? 1 : 0,
            'status_pitch' => strtolower(!empty($rt['pitch_zone']) ? $rt['pitch_zone'] : 'safe'),
            'status_roll' => strtolower(!empty($rt['roll_zone']) ? $rt['roll_zone'] : 'safe'),
            'status_incline' => strtolower(!empty($rt['incline_zone']) ? $rt['incline_zone'] : 'safe'),
        ),
    );
}

function read_setting_excavator() {
    try {
        $db = qims_db(3000);
        $s = $db->querySingle('SELECT * FROM TBL_INCLINO_SETTINGS WHERE id=1', true);
        $rt = $db->querySingle('SELECT adc_voltage, actual_voltage, hm_total_seconds FROM TBL_INCLINO_REALTIME WHERE id=1', true);
        $db->close();
    } catch (Throwable $e) {
        error_log('[WS] read_setting_excavator: ' . $e->getMessage());
        return ws_db_error('setting_excavator');
    }

    if (!is_array($s)) {
        return array('header' => 'setting_excavator', 'data' => array('error' => 'no data'));
    }
    $rt = is_array($rt) ? $rt : array();

    return array(
        'header' => 'setting_excavator',
        'data' => array(
            'unit_id_char' => isset($s['unit_id_char']) ? (string)$s['unit_id_char'] : '',
            'unit_id_number' => isset($s['unit_id_number']) ? intval($s['unit_id_number']) : 0,
            'brand' => isset($s['brand']) ? (string)$s['brand'] : '',
            'unit_type' => isset($s['unit_type']) ? (string)$s['unit_type'] : '',
            'tenant' => isset($s['tenant']) ? (string)$s['tenant'] : '',
            'site' => isset($s['site']) ? (string)$s['site'] : '',
            'sensor_a' => isset($s['sensor_a']) ? (string)$s['sensor_a'] : '',
            'sensor_b' => isset($s['sensor_b']) ? (string)$s['sensor_b'] : '',
            'threshold_pitch_stationary' => isset($s['pitch_diam']) ? floatval($s['pitch_diam']) : 0.0,
            'threshold_roll_stationary' => isset($s['roll_diam']) ? floatval($s['roll_diam']) : 0.0,
            'threshold_incline_stationary' => isset($s['incline_diam']) ? floatval($s['incline_diam']) : 0.0,
            'threshold_pitch_traveling' => isset($s['pitch_travel']) ? floatval($s['pitch_travel']) : 0.0,
            'threshold_roll_traveling' => isset($s['roll_travel']) ? floatval($s['roll_travel']) : 0.0,
            'threshold_incline_traveling' => isset($s['incline_travel']) ? floatval($s['incline_travel']) : 0.0,
            'warning_percent' => isset($s['warning_percent']) ? floatval($s['warning_percent']) : 0.0,
            'adc_beaglebone' => isset($rt['adc_voltage']) ? round(floatval($rt['adc_voltage']), 3) : 0.0,
            'analog_input_actual' => isset($rt['actual_voltage']) ? round(floatval($rt['actual_voltage']), 2) : 0.0,
            'threshold_hm_traveling' => isset($s['voltage_threshold']) ? floatval($s['voltage_threshold']) : 0.0,
            'voltage_divider_ratio' => isset($s['vdiv_ratio']) ? floatval($s['vdiv_ratio']) : 0.0,
            'threshold_time_tilt' => isset($s['tilt_threshold_time_sec']) ? intval($s['tilt_threshold_time_sec']) : 0,
            'threshold_time_traveling' => isset($s['travel_threshold_time_sec']) ? intval($s['travel_threshold_time_sec']) : 0,
        ),
    );
}
