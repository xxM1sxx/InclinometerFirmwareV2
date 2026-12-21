<?php
require_once __DIR__ . '/qims_auth.php';
qims_session_start();
$_SESSION = array();
$p = session_get_cookie_params();
setcookie(session_name(), '', time() - 42000, $p['path'], $p['domain'], $p['secure'], $p['httponly']);
session_destroy();
header("Location: index.php");
exit;
