#!/usr/bin/env bash
set -euo pipefail

# Unit ini beda nama dari inclinoFirm.service: memasang keduanya = dua penulis DB/GPIO.
if [ "${FORCE_SECOND_UNIT:-0}" != 1 ] && {
    systemctl list-unit-files 2>/dev/null | grep -q '^inclinoFirm.service' ||
    [ -e /etc/systemd/system/inclinoFirm.service ]; }; then
    echo "DITOLAK: inclinoFirm.service sudah ada di perangkat ini." >&2
    echo "Memasang qimtronics-inclinometer.service membuat dua proses firmware menulis DB/GPIO." >&2
    echo "Gunakan scripts/deploy_service.sh, atau set FORCE_SECOND_UNIT=1 bila memang disengaja." >&2
    exit 1
fi

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${PROJECT_DIR}/build"

cmake -S "${PROJECT_DIR}" -B "${BUILD_DIR}" -DCMAKE_BUILD_TYPE=Release
cmake --build "${BUILD_DIR}" -j2

sudo install -Dm755 "${BUILD_DIR}/inclinometer_fw" /usr/local/bin/inclinometer_fw
sudo install -Dm644 "${PROJECT_DIR}/systemd/qimtronics-inclinometer.service" \
  /etc/systemd/system/qimtronics-inclinometer.service

sudo systemctl daemon-reload
sudo systemctl enable qimtronics-inclinometer.service

echo "Service installed. Start with:"
echo "  sudo systemctl start qimtronics-inclinometer.service"
