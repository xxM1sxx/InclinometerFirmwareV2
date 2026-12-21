<?php
	// Web tidak boleh membuat database: bila file tidak ada, jawab 503.
	require_once __DIR__ . '/qims_db.php';
	require_once __DIR__ . '/db_bootstrap.php';

	try {
		$conn = qims_pdo();
	} catch (Exception $e) {
		qims_db_unavailable_page();
	}

	if (!ensure_database_schema()) {
		error_log('[qims] ensure_database_schema gagal (conn.php)');
	}
?>
