#!/usr/bin/env bash
#
# Migrasi unit dari V1 ke V2 (jalankan di unit, dari root repo hasil git pull):
#   V1_SERVICE=<nama-service-v1>.service bash migrate_from_v1.sh
# Cek nama service v1:  systemctl list-units --type=service | grep -i incl
#
# 1. backup (unit v1, folder binary v1, *.db, /var/www/html) ke ~/backup_v1_<stamp>
# 2. stop + disable + hapus unit v1, hapus antrean mqtt_pending + log daemon lama
# 3. timpa file web di /var/www/html + migrasi skema DB + logrotate daemon.log 15M
# 4. pasang unit V2 (inclinoFirm.service) lalu build+deploy firmware
set -euo pipefail

V1_SERVICE="${V1_SERVICE:?set V1_SERVICE, mis. V1_SERVICE=inclinoFirm.service}"
WEB_DIR="${WEB_DIR:-/var/www/html}"
APPS_DIR="${APPS_DIR:-/home/user/Apps}"
V2_SERVICE=inclinoFirm.service
# verify.sh = tes dev (build Debug kedua + tes skema DB sementara); di unit pre-build sudah cukup
export DEPLOY_SKIP_VERIFY="${DEPLOY_SKIP_VERIFY:-1}"
REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BK="${HOME}/backup_v1_$(date +%Y%m%d_%H%M%S)"

sed -i 's/\r$//' "$REPO"/inclinometer_firmware/scripts/*.sh "$REPO"/WebQimsAdmin/deploy/*.sh

echo "=== 0. Pre-build (V1 belum disentuh; gagal di sini = aman)"
FW="$REPO/inclinometer_firmware"
cmake -S "$FW" -B "$FW/build" -DCMAKE_BUILD_TYPE=Release
CMAKE_BUILD_PARALLEL_LEVEL="$(nproc)" cmake --build "$FW/build"  # cmake 3.13 tidak kenal -jN
[ -x "$FW/build/inclinometer_fw" ] || { echo "Build gagal" >&2; exit 1; }

echo "=== 1. Backup -> $BK"
mkdir -p "$BK"
UNIT_FILE="$(systemctl show -p FragmentPath --value "$V1_SERVICE")"
V1_DIR="$(systemctl show -p WorkingDirectory --value "$V1_SERVICE")"
[ -n "$UNIT_FILE" ] || { echo "Service $V1_SERVICE tidak ditemukan" >&2; exit 1; }
sudo cp -a "$UNIT_FILE" "$BK/"
[ -d "$V1_DIR" ] && sudo tar czf "$BK/v1_dir.tgz" -C / "${V1_DIR#/}" 2>/dev/null || true
# DB mode WAL & sedang dipakai: pakai .backup (konsisten), bukan cp
for db in "$APPS_DIR"/*.db; do sudo sqlite3 "$db" ".backup '$BK/$(basename "$db")'"; done
sudo tar czf "$BK/web.tgz" -C / "${WEB_DIR#/}"

echo "=== 2. Hapus service V1 ($V1_SERVICE)"
sudo systemctl stop "$V1_SERVICE" || true
sudo systemctl disable "$V1_SERVICE" || true
sudo rm -f "$UNIT_FILE"
sudo systemctl daemon-reload
sudo systemctl reset-failed || true
# Antrean MQTT V1 (pending_*.json) memblokir start firmware V2 bila banyak; V2 pakai mqtt_outbox.db
sudo find "$APPS_DIR/mqtt_pending" -maxdepth 1 -name 'pending_*' -delete 2>/dev/null || true
sudo truncate -s 0 /var/log/daemon.log
sudo find /var/log -maxdepth 1 -type f -name 'daemon.log.*' -delete

echo "=== 3. Web: timpa $WEB_DIR + migrasi skema DB (sebelum firmware V2 start)"
OWNER="$(stat -c %U:%G "$WEB_DIR")"
sudo cp -rf "$REPO"/WebQimsAdmin/. "$WEB_DIR"/
sudo rm -rf "$WEB_DIR/.git"
sudo chown -R "$OWNER" "$WEB_DIR"
sudo install -m 0440 "$REPO/WebQimsAdmin/deploy/qims-web.sudoers" /etc/sudoers.d/qims-web
sudo visudo -cf /etc/sudoers.d/qims-web
sudo bash "$REPO/WebQimsAdmin/deploy/create_token.sh"
# Firmware V2 butuh kolom baru (event_count dst); web bootstrap yang menambahkannya
sudo -u www-data php -r 'require "'"$WEB_DIR"'/conn.php";'
# tulis /etc/logrotate.d/rsyslog dari DB (termasuk daemon.log maxsize 15M)
sudo -u www-data php -r 'require "'"$WEB_DIR"'/conn.php"; require "'"$WEB_DIR"'/syslog_logrotate_helper.php"; sync_rsyslog_logrotate_from_db($conn);'
grep -q 'maxsize 15M' /etc/logrotate.d/rsyslog || echo "PERINGATAN: aturan daemon.log 15M belum terpasang (cek log apache2 | grep qims)"
sqlite3 "$APPS_DIR/qims_logger.db" "SELECT event_count, tilt_event_count FROM TBL_INCLINO_REALTIME WHERE id=1" >/dev/null ||
    { echo "Migrasi skema gagal; V1 sudah dihapus, restore dari $BK" >&2; exit 1; }
sudo systemctl restart apache2
if systemctl list-unit-files | grep -q '^ws_server.service'; then
    sudo systemctl restart ws_server
else
    sudo cp "$REPO/WebQimsAdmin/deploy/qims-ws.service" /etc/systemd/system/
    sudo systemctl daemon-reload
    sudo systemctl enable --now qims-ws.service
fi

echo "=== 4. Pasang service V2"
sudo cp "$REPO/inclinometer_firmware/systemd/$V2_SERVICE" "/etc/systemd/system/$V2_SERVICE"
sudo systemctl daemon-reload
sudo systemctl enable "$V2_SERVICE"
bash "$REPO/inclinometer_firmware/scripts/deploy_service.sh"

git -C "$REPO" rev-parse HEAD > "${HOME}/.inclino_deployed"   # penanda untuk deploy.sh / update_unit.sh
echo "Selesai. Backup: $BK"
echo "Rollback: restore dari $BK (unit, v1_dir.tgz, web.tgz)."
