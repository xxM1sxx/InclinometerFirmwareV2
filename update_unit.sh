#!/usr/bin/env bash
#
# Update unit yang SUDAH V2. Biasanya dipanggil lewat deploy.sh (yang sudah git pull).
# Hanya mengerjakan bagian yang berubah sejak deploy terakhir (~/.inclino_deployed):
#   WebQimsAdmin/ berubah          -> web + migrasi skema + logrotate
#   inclinometer_firmware/ berubah -> build + pasang firmware
#   belum ada penanda / FORCE=1    -> semuanya + bersihkan mqtt_pending & log daemon (sekali)
set -euo pipefail

REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
WEB_DIR="${WEB_DIR:-/var/www/html}"
APPS_DIR="${APPS_DIR:-/home/user/Apps}"
SERVICE=inclinoFirm.service
MARK="${HOME}/.inclino_deployed"
BK="${HOME}/backup_update_$(date +%Y%m%d_%H%M%S)"
export DEPLOY_SKIP_VERIFY="${DEPLOY_SKIP_VERIFY:-1}"
# unit websocket: ws_server.service (unit lama) atau qims-ws.service (dipasang migrate_from_v1.sh)
WS="$(systemctl list-unit-files | awk '/^(ws_server|qims-ws)\.service/{print $1; exit}')"
[ -n "$WS" ] || { echo "Unit websocket tidak ditemukan (ws_server/qims-ws)" >&2; exit 1; }

echo "=== 0. Cek"
date
[ "$(date +%Y)" -ge 2026 ] || { echo "Jam unit salah; perbaiki dulu (sudo timedatectl set-ntp true)" >&2; exit 1; }
systemctl cat "$SERVICE" 2>/dev/null | grep -q '^Description=Inclinometer Firmware$' ||
    { echo "$SERVICE bukan unit V2; pakai migrate_from_v1.sh (atau deploy.sh)" >&2; exit 1; }
FREE_MB="$(df -Pm / | awk 'NR==2{print $4}')"
[ "$FREE_MB" -ge 150 ] || { echo "Disk sisa ${FREE_MB} MB (<150)" >&2; exit 1; }

NEW="$(git -C "$REPO" rev-parse HEAD)"
LAST="$(cat "$MARK" 2>/dev/null || true)"
[ "${FORCE:-0}" = 1 ] && LAST=""
FIRST=0; [ -z "$LAST" ] && FIRST=1
# true bila path berubah antara deploy terakhir dan sekarang (commit tak dikenal = dianggap berubah)
changed() { [ "$FIRST" = 1 ] || ! git -C "$REPO" diff --quiet "$LAST" "$NEW" -- "$@" 2>/dev/null; }
echo "  deploy terakhir: ${LAST:-<belum ada>}  sekarang: $NEW"

echo "=== 1. Backup DB -> $BK"
mkdir -p "$BK"
for db in "$APPS_DIR"/*.db; do sudo sqlite3 "$db" ".backup '$BK/$(basename "$db")'"; done

if changed WebQimsAdmin; then
    echo "=== 2. Web: timpa $WEB_DIR + migrasi skema + logrotate"
    OWNER="$(stat -c %U:%G "$WEB_DIR")"
    sudo cp -rf "$REPO"/WebQimsAdmin/. "$WEB_DIR"/
    sudo rm -rf "$WEB_DIR/.git"
    sudo chown -R "$OWNER" "$WEB_DIR"
    sudo install -m 0440 "$REPO/WebQimsAdmin/deploy/qims-web.sudoers" /etc/sudoers.d/qims-web
    sudo visudo -cf /etc/sudoers.d/qims-web
    # conn.php menjalankan migrasi skema; lalu tulis /etc/logrotate.d/rsyslog dari DB (termasuk daemon.log 15M)
    sudo -u www-data php -r 'require "'"$WEB_DIR"'/conn.php"; require "'"$WEB_DIR"'/syslog_logrotate_helper.php"; sync_rsyslog_logrotate_from_db($conn);'
    sudo systemctl restart apache2 "$WS"
else
    echo "=== 2. Web: tidak berubah, dilewati"
fi

if [ "$FIRST" = 1 ]; then
    echo "=== 3. Bersihkan antrean MQTT lama + log daemon (sekali)"
    sudo systemctl stop "$SERVICE"
    # V2 tidak menulis ke mqtt_pending (pakai mqtt_outbox.db); sisa file = antrean V1 yang memblokir start firmware
    sudo find "$APPS_DIR/mqtt_pending" -maxdepth 1 -name 'pending_*' -delete 2>/dev/null || true
    sudo truncate -s 0 /var/log/daemon.log
    sudo find /var/log -maxdepth 1 -type f -name 'daemon.log.*' -delete
    sudo logrotate -d /etc/logrotate.d/rsyslog >/dev/null 2>&1 ||
        echo "PERINGATAN: konfigurasi logrotate error; cek: sudo logrotate -d /etc/logrotate.d/rsyslog"
else
    echo "=== 3. Pembersihan: sudah pernah, dilewati"
fi

if changed inclinometer_firmware; then
    echo "=== 4. Firmware"
    bash "$REPO/inclinometer_firmware/scripts/deploy_service.sh"
else
    echo "=== 4. Firmware: tidak berubah, dilewati"
    systemctl is-active --quiet "$SERVICE" || sudo systemctl start "$SERVICE"
fi

echo "=== 5. Ringkasan"
grep -q 'maxsize 15M' /etc/logrotate.d/rsyslog || echo "PERINGATAN: /etc/logrotate.d/rsyslog belum berisi aturan daemon.log 15M (cek: sudo tail /var/log/apache2/error.log | grep qims)"
systemctl is-active "$SERVICE" "$WS" apache2
ls -lh /var/log/daemon.log*
df -h / | tail -1
echo "$NEW" > "$MARK"
echo "Selesai. Backup DB: $BK"
