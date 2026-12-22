<?php
require_once __DIR__ . '/reboot_schedule_helper.php';

function build_rsyslog_logrotate_content(array $settings)
{
    $rotateCount = max(1, intval($settings['syslog_rotate_count']));
    $frequency = in_array($settings['syslog_rotate_frequency'], array('daily', 'weekly', 'monthly'), true)
        ? $settings['syslog_rotate_frequency'] : 'daily';
    $maxSize = isset($settings['syslog_max_size']) ? trim((string)$settings['syslog_max_size']) : '';
    $compress = !empty($settings['syslog_compress']);
    $delaycompress = !empty($settings['syslog_delaycompress']);
    $missingok = !empty($settings['syslog_missingok']);
    $notifempty = !empty($settings['syslog_notifempty']);

    $lines = array(
        '/var/log/syslog',
        '{',
        '        rotate ' . $rotateCount,
        '        ' . $frequency,
    );

    if ($maxSize !== '' && preg_match('/^(\d+)([kKmMgG]?)$/', $maxSize, $matches) && intval($matches[1]) > 0) {
        $normalizedMaxSize = $matches[1];
        if ($matches[2] !== '') {
            $normalizedMaxSize .= strtoupper($matches[2]);
        }
        $lines[] = '        maxsize ' . $normalizedMaxSize;
    }

    if ($missingok) {
        $lines[] = '        missingok';
    }
    if ($notifempty) {
        $lines[] = '        notifempty';
    }
    if ($delaycompress) {
        $lines[] = '        delaycompress';
    }
    if ($compress) {
        $lines[] = '        compress';
    }

    $lines = array_merge($lines, array(
        '        postrotate',
        '                /usr/lib/rsyslog/rsyslog-rotate',
        '        endscript',
        '}',
        '',
        // daemon.log: dibatasi 15M. Jangan buat /etc/logrotate.d/daemon-log terpisah (duplicate entry).
        '/var/log/daemon.log',
        '{',
        '        rotate 4',
        '        daily',
        '        maxsize 15M',
        '        missingok',
        '        notifempty',
        '        compress',
        '        delaycompress',
        '        postrotate',
        '                /usr/lib/rsyslog/rsyslog-rotate',
        '        endscript',
        '}',
        '',
        '/var/log/mail.info',
        '/var/log/mail.warn',
        '/var/log/mail.err',
        '/var/log/mail.log',
        '/var/log/kern.log',
        '/var/log/auth.log',
        '/var/log/user.log',
        '/var/log/lpr.log',
        '/var/log/cron.log',
        '/var/log/debug',
        '/var/log/messages',
        '{',
        '        rotate 4',
        '        weekly',
        '        missingok',
        '        notifempty',
        '        compress',
        '        delaycompress',
        '        sharedscripts',
        '        postrotate',
        '                /usr/lib/rsyslog/rsyslog-rotate',
        '        endscript',
        '}',
        '',
    ));

    return implode("\n", $lines);
}

function update_rsyslog_logrotate_config(array $settings)
{
    $targetFile = '/etc/logrotate.d/rsyslog';
    $content = build_rsyslog_logrotate_content($settings);

    // home.php memanggil sync setiap muat halaman: jangan tulis ulang bila sama.
    if (@file_get_contents($targetFile) === $content) {
        return;
    }
    qims_install_root_files(array($targetFile => $content));
}

function sync_rsyslog_logrotate_from_db($pdo)
{
    $sql = "SELECT 
                COALESCE(syslog_rotate_count, 7) AS syslog_rotate_count,
                COALESCE(syslog_rotate_frequency, 'daily') AS syslog_rotate_frequency,
                COALESCE(syslog_max_size, '') AS syslog_max_size,
                COALESCE(syslog_compress, 1) AS syslog_compress,
                COALESCE(syslog_delaycompress, 1) AS syslog_delaycompress,
                COALESCE(syslog_missingok, 1) AS syslog_missingok,
                COALESCE(syslog_notifempty, 1) AS syslog_notifempty
            FROM logger_settings
            WHERE id=1";
    try {
        $stmt = $pdo->query($sql);
        $settings = $stmt ? $stmt->fetch(PDO::FETCH_ASSOC) : false;
        if ($settings) {
            update_rsyslog_logrotate_config($settings);
        }
    } catch (Exception $e) {
        error_log('[qims] sync_rsyslog_logrotate: ' . $e->getMessage());
    }
}
?>
