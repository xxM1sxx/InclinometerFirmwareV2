<?php
/**
 * API endpoint for sending commands to inclinometer sensor
 *
 * Method: POST
 * Content-Type: application/json
 * Auth: header "X-QIMS-Token: <token unit>" (atau field JSON "token"), atau
 *       sesi login + header X-CSRF-Token.
 *
 * Request body:
 * {
 *   "command": "zero" | "acc" | "horizontal" | "vertical" | "reset_hm"
 * }
 *
 * Response:
 * {
 *   "success": true/false,
 *   "message": "..."
 * }
 *
 * Test with Postman:
 *   POST http://<beaglebone-ip>/api_command.php   (header X-QIMS-Token)
 *   Body (raw JSON): {"command": "zero"}
 */

require_once __DIR__ . '/qims_db.php';
require_once __DIR__ . '/qims_auth.php';

header('Content-Type: application/json');

// Tanpa CORS: halaman web lain tidak boleh memanggil endpoint ini.
if ($_SERVER['REQUEST_METHOD'] === 'OPTIONS') {
    http_response_code(204);
    exit;
}

if ($_SERVER['REQUEST_METHOD'] !== 'POST') {
    http_response_code(405);
    echo json_encode(['success' => false, 'message' => 'Method not allowed. Use POST.']);
    exit;
}

$ctype = isset($_SERVER['CONTENT_TYPE']) ? $_SERVER['CONTENT_TYPE'] : '';
if (stripos($ctype, 'application/json') !== 0) {
    http_response_code(415);
    echo json_encode(['success' => false, 'message' => 'Content-Type must be application/json.']);
    exit;
}

$input = json_decode(file_get_contents('php://input'), true);

if (is_array($input) && isset($input['token']) && is_string($input['token']) && empty($_SERVER['HTTP_X_QIMS_TOKEN'])) {
    $_SERVER['HTTP_X_QIMS_TOKEN'] = $input['token'];
}

qims_authorize_write(true);

if (!is_array($input) || !isset($input['command'])) {
    http_response_code(400);
    echo json_encode(['success' => false, 'message' => 'Missing "command" field in JSON body.']);
    exit;
}

$command = $input['command'];
$valid_commands = ['zero', 'acc', 'horizontal', 'vertical', 'reset_hm'];
if (!is_string($command) || !in_array($command, $valid_commands, true)) {
    http_response_code(400);
    echo json_encode([
        'success' => false,
        'message' => 'Invalid command. Valid: ' . implode(', ', $valid_commands)
    ]);
    exit;
}

$db = qims_db_or_null();
if ($db === null) {
    qims_db_unavailable_json();
}

try {
    $stmt = $db->prepare("UPDATE TBL_INCLINO_REALTIME SET command = :cmd WHERE id = 1");
    $stmt->bindValue(':cmd', $command, SQLITE3_TEXT);
    $stmt->execute();
    $changes = $db->changes();
} catch (Exception $e) {
    error_log('[qims] api_command: ' . $e->getMessage());
    $db->close();
    http_response_code(500);
    echo json_encode(['success' => false, 'message' => 'Database write failed.']);
    exit;
}
$db->close();

if ($changes === 1) {
    echo json_encode([
        'success' => true,
        'message' => "Command '$command' sent. Firmware will execute within 5 seconds."
    ]);
} else {
    http_response_code(409);
    echo json_encode(['success' => false, 'message' => 'db_row_missing']);
}
