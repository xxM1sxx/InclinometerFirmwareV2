<?php
	// Tidak membuat qimsPSS.db; $conn_pss = null bila file tidak ada.
	$conn_pss = null;
	if (is_file('/home/user/Apps/qimsPSS.db')) {
		$conn_pss = new PDO('sqlite:/home/user/Apps/qimsPSS.db');
		$conn_pss->setAttribute(PDO::ATTR_ERRMODE, PDO::ERRMODE_EXCEPTION);
	} else {
		error_log('[qims] qimsPSS.db tidak ada');
	}
?>
