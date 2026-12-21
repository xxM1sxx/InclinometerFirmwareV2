<?php
require_once __DIR__ . '/qims_auth.php';
qims_require_login(true);
header('Content-Type: application/json');

$modemData = [
    'operator' => '-',
    'status' => '-',
    'transfer_rate' => '-',
    'rssi' => '-',
    'quality' => '-'
];

$carrier = @file_get_contents('/sys/class/net/eth0/carrier');
$carrier = $carrier === false ? '' : trim($carrier);
$ethernetStatus = ($carrier === '1') ? 'Ethernet Connected' : 'Ethernet Disconnected';

$modemJsonPath = '/var/www/html/modem.json';
if (file_exists($modemJsonPath)) {
    $json = file_get_contents($modemJsonPath);
    $decoded = json_decode($json, true);
    if (is_array($decoded)) {
        $modemData['operator'] = isset($decoded['operator']) ? (string)$decoded['operator'] : '-';
        $modemData['status'] = isset($decoded['status']) ? (string)$decoded['status'] : '-';
        $modemData['transfer_rate'] = isset($decoded['transfer_rate']) ? (string)$decoded['transfer_rate'] : '-';
        $modemData['rssi'] = isset($decoded['rssi']) ? (string)$decoded['rssi'] : '-';
        $modemData['quality'] = isset($decoded['quality']) ? (string)$decoded['quality'] : '-';
    }
}

echo json_encode([
    'ethernet_status' => $ethernetStatus,
    'operator' => $modemData['operator'],
    'status' => $modemData['status'],
    'transfer_rate' => $modemData['transfer_rate'],
    'rssi' => $modemData['rssi'],
    'quality' => $modemData['quality']
]);
?>
