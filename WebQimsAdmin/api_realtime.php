<?php
/**
 * API endpoint for AJAX realtime data fetch
 * Returns inclinometer realtime data as JSON (session required)
 */
require_once __DIR__ . '/qims_db.php';
require_once __DIR__ . '/qims_auth.php';
qims_require_login(true);
header('Content-Type: application/json');

$db = qims_db_or_null();
if ($db === null) {
    qims_db_unavailable_json();
}

try {
    $data = $db->query("SELECT sensor1_ok, sensor2_ok, pitch, roll, incline, temperature, heading, traveling, pitch_zone, roll_zone, incline_zone, event_zone, timestamp, adc_voltage, actual_voltage, hm_total_seconds FROM TBL_INCLINO_REALTIME WHERE id=1")->fetchArray(SQLITE3_ASSOC);
} catch (Exception $e) {
    error_log('[qims] api_realtime: ' . $e->getMessage());
    $db->close();
    qims_db_unavailable_json();
}
$db->close();

if ($data) {
    echo json_encode([
        'sensor1_status' => $data['sensor1_ok'] ? 'OK' : 'ERROR',
        'sensor2_status' => $data['sensor2_ok'] ? 'OK' : 'ERROR',
        'pitch' => number_format($data['pitch'], 2),
        'roll' => number_format($data['roll'], 2),
        'incline' => number_format($data['incline'], 2),
        'temperature' => number_format($data['temperature'], 1),
        'heading' => number_format($data['heading'], 2),
        'traveling' => $data['traveling'] ? 'TRAVELING' : 'STATIONARY',
        'pitch_zone' => $data['pitch_zone'],
        'roll_zone' => $data['roll_zone'],
        'incline_zone' => $data['incline_zone'],
        'event_zone' => $data['event_zone'],
        'timestamp' => $data['timestamp'],
        'adc_voltage' => number_format($data['adc_voltage'], 3),
        'actual_voltage' => number_format($data['actual_voltage'], 2),
        'hm_total_seconds' => intval($data['hm_total_seconds']),
        'hm_total_hours' => number_format($data['hm_total_seconds'] / 3600.0, 2)
    ]);
} else {
    echo json_encode(['error' => 'No data']);
}
