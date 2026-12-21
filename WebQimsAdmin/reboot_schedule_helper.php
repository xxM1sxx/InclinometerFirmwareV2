<?php
/**
 * Pasang beberapa file root: semua di-staging dulu (folder 0700, file 0600),
 * baru `sudo -n install` satu per satu; berhenti di kegagalan pertama.
 * Nama staging tetap per target supaya aturan sudoers boleh menyebut path
 * persis (tanpa wildcard). shortcut: dua request simpan bersamaan bisa saling
 * menimpa file staging, upgrade bila perlu kunci/lock.
 * @param array $files target => isi. Melempar Exception bila gagal.
 * Sudoers: lihat deploy/qims-web.sudoers.
 */
function qims_install_root_files(array $files)
{
    $dir = '/home/user/Apps/staging';
    if (!is_dir($dir) && !@mkdir($dir, 0700, true) && !is_dir($dir)) {
        throw new Exception('Tidak bisa membuat folder staging');
    }
    @chmod($dir, 0700);
    $staged = array();
    try {
        foreach ($files as $target => $content) {
            $tmp = $dir . '/' . basename($target);
            if (file_put_contents($tmp, $content) === false) {
                throw new Exception('Gagal menulis file staging');
            }
            @chmod($tmp, 0600);
            $staged[$target] = $tmp;
        }
        foreach ($staged as $target => $tmp) {
            $out = array();
            $rc = 1;
            exec('sudo -n /usr/bin/install -m 0644 ' . escapeshellarg($tmp) . ' ' . escapeshellarg($target) . ' 2>&1', $out, $rc);
            if ($rc !== 0) {
                error_log('[qims] install ' . $target . ' rc=' . $rc . ' ' . implode(' ', $out));
                throw new Exception('Gagal memasang ' . $target);
            }
        }
    } finally {
        foreach ($staged as $tmp) {
            @unlink($tmp);
        }
    }
}

function update_reboot_schedule_cron_config($enabled, $timeValue)
{
    $cronTarget = '/etc/cron.d/qims-scheduled-reboot';

    if (!$enabled) {
        $cronContent = "# Scheduled reboot disabled\n";
    } else {
        if (!is_string($timeValue) || !preg_match('/^([01]\d|2[0-3]):([0-5]\d)$/', $timeValue, $matches)) {
            throw new Exception('Format jam schedule reboot tidak valid. Gunakan HH:MM.');
        }
        $cronContent = "# Managed by WebQimsAdmin\n" . $matches[2] . ' ' . $matches[1] . " * * * root /sbin/reboot\n";
    }

    // home.php memanggil sync setiap muat halaman: jangan tulis ulang bila sama.
    if (@file_get_contents($cronTarget) === $cronContent) {
        return;
    }
    qims_install_root_files(array($cronTarget => $cronContent));
}

function sync_reboot_schedule_from_db($pdo)
{
    try {
        $stmt = $pdo->query("SELECT reboot_time, COALESCE(schedule_reboot_enable, 0) AS schedule_reboot_enable FROM logger_settings WHERE id=1");
        $settings = $stmt ? $stmt->fetch(PDO::FETCH_ASSOC) : false;
        if (!$settings) {
            return;
        }
        $timeValue = !empty($settings['reboot_time']) ? $settings['reboot_time'] : '03:00';
        if (!preg_match('/^([01]\d|2[0-3]):([0-5]\d)$/', $timeValue)) {
            $timeValue = '03:00';
        }
        update_reboot_schedule_cron_config(intval($settings['schedule_reboot_enable']) === 1, $timeValue);
    } catch (Exception $e) {
        error_log('[qims] sync_reboot_schedule: ' . $e->getMessage());
    }
}
?>
