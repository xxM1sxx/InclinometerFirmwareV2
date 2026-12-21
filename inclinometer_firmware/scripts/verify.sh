#!/usr/bin/env bash
#
# Verifikasi cepat firmware + web sebelum commit/deploy.
#
# Menjalankan apa yang tersedia di mesin ini dan MELAPORKAN apa yang dilewati,
# bukan diam-diam lulus. Aman dijalankan dari Git Bash (Windows) maupun Linux.
#
#   bash scripts/verify.sh
#
set -uo pipefail

FW_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WEB_DIR=""
if [ -n "${QIMS_WEB_DIR:-}" ] && [ -f "${QIMS_WEB_DIR}/db_bootstrap.php" ]; then
    WEB_DIR="$QIMS_WEB_DIR"
else
    for cand in /var/www/html \
        "$(cd "$FW_DIR/../../WebQimsAdmin" 2>/dev/null && pwd)" \
        "$(cd "$FW_DIR/../WebQimsAdmin" 2>/dev/null && pwd)"; do
        [ -n "$cand" ] && [ -f "$cand/db_bootstrap.php" ] && WEB_DIR="$cand" && break
    done
fi

pass=0; fail=0; skip=0
ok()   { echo "  OK    $*"; pass=$((pass+1)); }
bad()  { echo "  GAGAL $*"; fail=$((fail+1)); }
miss() { echo "  LEWAT $*"; skip=$((skip+1)); }

echo "=== 1. Firmware: build ==="
if command -v wsl >/dev/null 2>&1 && wsl -e true >/dev/null 2>&1; then
    RUN="wsl bash -lc"
elif [ "$(uname -s)" = "Linux" ]; then
    RUN="bash -c"
else
    RUN=""
fi

if [ -n "$RUN" ]; then
    # Path Windows perlu diterjemahkan untuk WSL
    if [ "$RUN" = "wsl bash -lc" ]; then
        BUILD_DIR="$(wsl wslpath -a "$(cygpath -w "$FW_DIR" 2>/dev/null || echo "$FW_DIR")" 2>/dev/null)"
    else
        BUILD_DIR="$FW_DIR"
    fi
    # Tanpa -jN: CMake lama di ARM sering menolak -j1; paralel via env. pipefail di subshell agar | tail tidak menutupi gagal build.
    if $RUN "set -o pipefail; cd '$BUILD_DIR' && cmake -S . -B build-verify -DCMAKE_BUILD_TYPE=Debug >/dev/null 2>&1 && CMAKE_BUILD_PARALLEL_LEVEL=\$(nproc 2>/dev/null || echo 2) cmake --build build-verify 2>&1 | tail -40"; then
        ok "firmware compile + link"
    else
        bad "firmware compile + link (lihat keluaran di atas)"
    fi
else
    miss "build firmware - butuh Linux atau WSL (cmake + toolchain sudah terpasang di mesin)"
fi

echo
echo "=== 2. Web: syntax PHP ==="
[ -n "$WEB_DIR" ] && echo "  root: $WEB_DIR"
if command -v php >/dev/null 2>&1; then
    PHP=php
elif [ -x "$USERPROFILE/tools/php82/php.exe" ]; then
    PHP="$USERPROFILE/tools/php82/php.exe"
else
    PHP=""
fi

if [ -z "$PHP" ]; then
    miss "lint PHP - php tidak ditemukan"
elif [ -z "$WEB_DIR" ] || [ ! -d "$WEB_DIR" ]; then
    miss "lint PHP - root web tidak ketemu (butuh db_bootstrap.php di /var/www/html atau set QIMS_WEB_DIR)"
else
    n=0
    for f in "$WEB_DIR"/*.php; do
        [ -e "$f" ] || continue
        if ! out=$("$PHP" -l "$f" 2>&1); then
            bad "php -l $(basename "$f"): $out"
            n=$((n+1))
        fi
    done
    [ "$n" -eq 0 ] && ok "php -l semua file di $(basename "$WEB_DIR")"
fi

echo
echo "=== 3. Web: bootstrap skema database ==="
if [ -n "$PHP" ] && [ -d "$WEB_DIR" ]; then
    tmp="$(mktemp -d)"
    cat > "$tmp/check.php" <<'PHPEOF'
<?php
require_once getenv('WEB') . '/db_bootstrap.php';
$p = getenv('TMP_DB');
@unlink($p);
(new SQLite3($p))->close(); // web tidak membuat DB sendiri (db_missing): siapkan file kosong dulu

$errors = 0;
function chk($cond, $msg) { global $errors; if (!$cond) { echo "    ! $msg\n"; $errors++; } }

// DB kosong (file ada, tanpa tabel)
chk(ensure_database_schema($p) === true, 'bootstrap DB baru gagal');

$d = new SQLite3($p);
$cols = array();
$r = $d->query('PRAGMA table_info(TBL_INCLINO_REALTIME)');
while ($x = $r->fetchArray(SQLITE3_ASSOC)) $cols[] = $x['name'];
chk(isset($cols[17]) && $cols[17] === 'hm_total_seconds', 'realtime[17] bukan hm_total_seconds');

$lc = array();
$r = $d->query('PRAGMA table_info(logger_settings)');
while ($x = $r->fetchArray(SQLITE3_ASSOC)) $lc[] = $x['name'];
chk(isset($lc[24]) && $lc[24] === 'timezone', 'logger_settings[24] bukan timezone');

// UPDATE gaya firmware harus mengenai tepat 1 baris
$d->exec('UPDATE TBL_INCLINO_REALTIME SET hm_total_seconds=1 WHERE id=1');
chk($d->changes() === 1, 'UPDATE ... WHERE id=1 tidak mengenai baris');

// Baris hilang harus dipulihkan walau user_version sudah terbaru
$d->exec('DELETE FROM TBL_INCLINO_REALTIME');
$d->close();
ensure_database_schema($p);
$d = new SQLite3($p);
$d->exec('UPDATE TBL_INCLINO_REALTIME SET hm_total_seconds=1 WHERE id=1');
chk($d->changes() === 1, 'baris id=1 tidak dipulihkan setelah dihapus');

// Fast-path: panggil bootstrap kedua kali pada DB yang sudah v3
$d->close();
chk(ensure_database_schema($p) === true, 'bootstrap kedua gagal');
chk(intval((new SQLite3($p))->querySingle('PRAGMA user_version')) === 3, 'user_version bukan 3');
@unlink($p);

exit($errors === 0 ? 0 : 1);
PHPEOF
    if WEB="$WEB_DIR" TMP_DB="$tmp/q.db" "$PHP" -d error_log= "$tmp/check.php"; then
        ok "skema dibuat, urutan kolom benar, baris id=1 pulih otomatis"
    else
        bad "bootstrap skema database"
    fi
    rm -rf "$tmp"
else
    miss "test skema database"
fi

echo
echo "==================================="
echo "  lulus: $pass   gagal: $fail   dilewati: $skip"
echo "==================================="
[ "$fail" -eq 0 ] || exit 1
[ "$skip" -eq 0 ] || echo "PERINGATAN: ada pemeriksaan yang dilewati - ini BUKAN verifikasi penuh."
exit 0
