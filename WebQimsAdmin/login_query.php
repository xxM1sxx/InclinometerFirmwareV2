<?php
require_once __DIR__ . '/qims_auth.php';
require_once __DIR__ . '/conn.php';

qims_session_start();

function login_fail() {
	$_SESSION['error'] = "Salah";
	header('Location: index.php');
	exit;
}

$username = isset($_POST['username']) ? (string)$_POST['username'] : '';
$password = isset($_POST['password']) ? (string)$_POST['password'] : '';
if ($_SERVER['REQUEST_METHOD'] !== 'POST' || $username === '' || $password === '') {
	login_fail();
}

// Throttle: 5 gagal / 10 menit per IP+username -> tolak 60 detik. shortcut: file JSON tanpa lock, race hanya melonggarkan sedikit.
$ip = isset($_SERVER['REMOTE_ADDR']) ? $_SERVER['REMOTE_ADDR'] : '';
$tfile = sys_get_temp_dir() . '/qims_login_' . sha1($ip . '|' . $username) . '.json';
$t = json_decode((string)@file_get_contents($tfile), true);
if (!is_array($t)) {
	$t = array('fails' => array(), 'until' => 0);
}
$now = time();
if (!empty($t['until']) && $t['until'] > $now) {
	login_fail();
}

$ok = false;
try {
	$stmt = $conn->prepare('SELECT password FROM logger_user WHERE username = :u');
	$stmt->bindValue(':u', $username, PDO::PARAM_STR);
	$stmt->execute();
	$row = $stmt->fetch(PDO::FETCH_ASSOC);
	if ($row && isset($row['password'])) {
		$stored = (string)$row['password'];
		if (strpos($stored, '$2y$') === 0) {
			$ok = password_verify($password, $stored);
		} else {
			$ok = hash_equals($stored, $password);
			if ($ok) { // migrasi plaintext lama ke hash
				$up = $conn->prepare('UPDATE logger_user SET password = :p WHERE username = :u');
				$up->bindValue(':p', password_hash($password, PASSWORD_DEFAULT), PDO::PARAM_STR);
				$up->bindValue(':u', $username, PDO::PARAM_STR);
				$up->execute();
			}
		}
	}
} catch (Exception $e) {
	error_log('[qims] login query gagal: ' . $e->getMessage());
}

if (!$ok) {
	$fails = array();
	foreach ($t['fails'] as $f) {
		if ($f > $now - 600) {
			$fails[] = $f;
		}
	}
	$fails[] = $now;
	$t = array('fails' => $fails, 'until' => count($fails) >= 5 ? $now + 60 : 0);
	@file_put_contents($tfile, json_encode($t), LOCK_EX);
	login_fail();
}

@unlink($tfile);
unset($_SESSION['error']);
qims_login_success($username);
header('Location: home.php');
exit;
