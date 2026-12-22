#!/usr/bin/env bash
#
# Satu perintah untuk semua unit (V1 maupun V2), dari root repo di unit:
#   bash deploy.sh 2>&1 | tee ~/deploy.log
#
# git pull -> bandingkan dengan commit terakhir yang BERHASIL di-deploy (~/.inclino_deployed):
#   sama           -> selesai ("sudah terbaru")
#   unit V1        -> migrate_from_v1.sh (hapus V1, pasang V2)
#   unit V2        -> update_unit.sh (hanya bagian yang berubah)
# Opsi: FORCE=1 paksa deploy penuh | YES=1 lewati konfirmasi migrasi V1 | MODE=migrate|update paksa mode
#
# Seluruh isi dibungkus main(): git pull bisa menimpa file ini saat bash masih membacanya.
main() {
    set -euo pipefail
    local REPO MARK SERVICE DESC HEADC MODE_="${MODE:-}"
    REPO="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
    MARK="${HOME}/.inclino_deployed"
    SERVICE=inclinoFirm.service

    git -C "$REPO" pull --ff-only
    HEADC="$(git -C "$REPO" rev-parse HEAD)"

    if [ -z "$MODE_" ]; then
        DESC="$(systemctl cat "$SERVICE" 2>/dev/null | sed -n 's/^Description=//p' | head -1)"
        case "$DESC" in
            "Inclinometer Firmware")  MODE_=update ;;
            "Inclinometer_fw_app")    MODE_=migrate ;;
            "") echo "$SERVICE tidak ditemukan; unit baru? set MODE=migrate/update manual" >&2; exit 1 ;;
            *)  echo "Description tidak dikenal: '$DESC'. Set MODE=migrate (V1) atau MODE=update (V2)" >&2; exit 1 ;;
        esac
    fi

    if [ "$MODE_" = update ] && [ "${FORCE:-0}" != 1 ] && [ "$(cat "$MARK" 2>/dev/null || true)" = "$HEADC" ]; then
        echo "Sudah terbaru (${HEADC:0:7}). Tidak ada yang dikerjakan. (FORCE=1 untuk paksa)"
        systemctl is-active "$SERVICE"
        return 0
    fi

    if [ "$MODE_" = migrate ]; then
        echo "Unit masih V1: skrip akan MENGHAPUS service V1, antrean mqtt_pending, dan log daemon."
        if [ "${YES:-0}" != 1 ]; then
            read -r -p "Lanjut migrasi? ketik 'ya': " ans
            [ "$ans" = ya ] || { echo "Dibatalkan."; return 1; }
        fi
        V1_SERVICE="$SERVICE" bash "$REPO/migrate_from_v1.sh"
    else
        bash "$REPO/update_unit.sh"
    fi
}
main "$@"
exit $?
