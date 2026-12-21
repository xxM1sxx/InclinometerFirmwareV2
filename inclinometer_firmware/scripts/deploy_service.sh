#!/usr/bin/env bash
#
# Build Release, timpa binary di folder service inclinoFirm, restart systemd.
# Tidak mengubah unit file di /etc/systemd/system (path ExecStart tetap sama).
#
#   bash scripts/deploy_service.sh
#
# Opsional:
#   QIMS_RELEASE_DIR=/path/inclino_firm
#   SERVICE_NAME=inclinoFirm.service   (alias lama: QIMS_SERVICE)
#   DEPLOY_SKIP_VERIFY=1   lewati scripts/verify.sh
#
# Error "set: pipefail: invalid option" = line ending Windows (CRLF). Di board:
#   sed -i 's/\r$//' scripts/*.sh
#
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${PROJECT_DIR}/build"
RELEASE_DIR="${QIMS_RELEASE_DIR:-/home/user/projects/release/inclino_firm}"
SERVICE="${SERVICE_NAME:-${QIMS_SERVICE:-inclinoFirm.service}}"
BIN="inclinometer_fw"
JOBS="$(nproc 2>/dev/null || echo 2)"

if [ "${DEPLOY_SKIP_VERIFY:-0}" != 1 ]; then
    echo "=== Verifikasi (verify.sh) ==="
    bash "${PROJECT_DIR}/scripts/verify.sh"
    echo
fi

echo "=== Build Release ==="
cmake -S "${PROJECT_DIR}" -B "${BUILD_DIR}" -DCMAKE_BUILD_TYPE=Release
CMAKE_BUILD_PARALLEL_LEVEL="${JOBS}" cmake --build "${BUILD_DIR}"

if [ ! -x "${BUILD_DIR}/${BIN}" ]; then
    echo "GAGAL: ${BUILD_DIR}/${BIN} tidak ada"
    exit 1
fi

echo
echo "=== Deploy ke ${RELEASE_DIR} ==="
sudo mkdir -p "${RELEASE_DIR}"

STAMP="$(date +%Y%m%d_%H%M%S)"
if [ -f "${RELEASE_DIR}/${BIN}" ]; then
    sudo cp -a "${RELEASE_DIR}/${BIN}" "${RELEASE_DIR}/${BIN}.bak.${STAMP}"
    echo "  backup: ${RELEASE_DIR}/${BIN}.bak.${STAMP}"
    # simpan 5 backup terbaru (nama bertimestamp, urut leksikal = urut waktu)
    # shellcheck disable=SC2012
    ls -1 "${RELEASE_DIR}/${BIN}".bak.* 2>/dev/null | sort -r | tail -n +6 |
        while read -r old; do sudo rm -f -- "$old"; done
fi

echo "  stop ${SERVICE}"
sudo systemctl stop "${SERVICE}" 2>/dev/null || true # boleh: unit mungkin belum jalan

sudo install -m755 "${BUILD_DIR}/${BIN}" "${RELEASE_DIR}/${BIN}"
echo "  installed ${RELEASE_DIR}/${BIN}"

echo "  start ${SERVICE}"
sudo systemctl start "${SERVICE}" || true # kegagalan dinilai lewat is-active di bawah

echo "  tunggu 8 detik..."
sleep 8
if ! systemctl is-active --quiet "${SERVICE}"; then
    echo "GAGAL: ${SERVICE} tidak aktif setelah deploy" >&2
    sudo journalctl -u "${SERVICE}" -n 30 --no-pager >&2 || true
    # shellcheck disable=SC2012
    LAST="$(ls -1 "${RELEASE_DIR}/${BIN}".bak.* 2>/dev/null | sort -r | head -n1 || true)"
    if [ -n "${LAST}" ]; then
        echo "  rollback ke ${LAST}" >&2
        sudo systemctl stop "${SERVICE}" 2>/dev/null || true
        sudo install -m755 "${LAST}" "${RELEASE_DIR}/${BIN}"
        sudo systemctl start "${SERVICE}"
    else
        echo "  tidak ada backup untuk rollback" >&2
    fi
    exit 1
fi

echo
sudo systemctl status "${SERVICE}" --no-pager -l || true
echo
echo "Log: sudo journalctl -u ${SERVICE} -f"
