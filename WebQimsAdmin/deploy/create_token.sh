#!/bin/bash
# Buat /home/user/Apps/ws_token sekali, milik user web, mode 0600.
# Jalankan sebagai root:  ./create_token.sh [user-web]   (default www-data)
set -eu

TOKEN_FILE=/home/user/Apps/ws_token
WEB_USER="${1:-www-data}"

if [ "$(id -u)" -ne 0 ]; then
    echo "Harus dijalankan sebagai root." >&2
    exit 1
fi

id "$WEB_USER" >/dev/null 2>&1 || { echo "User '$WEB_USER' tidak ada." >&2; exit 1; }

if [ ! -f "$TOKEN_FILE" ]; then
    mkdir -p /home/user/Apps
    umask 077
    openssl rand -hex 32 > "$TOKEN_FILE"
    echo "Token baru dibuat."
else
    echo "Token sudah ada, tidak diubah."
fi

chown "$WEB_USER" "$TOKEN_FILE"
chmod 0600 "$TOKEN_FILE"

echo "--- token (tampil sekali, catat sekarang) ---"
cat "$TOKEN_FILE"
