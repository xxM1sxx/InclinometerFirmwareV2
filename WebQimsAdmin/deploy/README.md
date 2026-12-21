# Deploy WebQimsAdmin

Langkah setelah file PHP diganti di `/var/www/html`.

## 1. Salin file web

```
cd /var/www/html
sudo -u user cp -a /path/rilis/WebQimsAdmin/* .
```

File baru minimal: `qims_auth.php`, `qims_db.php`, `qims_validate.php`,
`save_data.php`, `reboot_schedule_helper.php`, `syslog_logrotate_helper.php`,
`conn.php`, `conn_pss.php`, `db_bootstrap.php`, `home.php`.

## 2. Aturan sudo (wajib sebelum tombol jam/jaringan dipakai)

```
sudo install -m 0440 deploy/qims-web.sudoers /etc/sudoers.d/qims-web
sudo visudo -cf /etc/sudoers.d/qims-web
```

Bila user web bukan `www-data`, ubah dulu di file itu. Perintah tanpa aturan
akan gagal dengan pesan "sudo: a password is required" di log Apache.

## 3. Token API/WebSocket

```
sudo bash deploy/create_token.sh            # atau: create_token.sh www-data
```

Token dibuat sekali di `/home/user/Apps/ws_token` (mode 0600, milik user web)
dan dicetak satu kali. Simpan di tempat aman; jangan di-commit.

Klien API/WebSocket **wajib** mengirim token itu: header `X-QIMS-Token: <token>`
atau field `token=<token>` pada body/query. Tanpa token, semua aksi tulis
ditolak (fail-closed).

## 4. Restart service

```
sudo systemctl restart apache2
sudo systemctl restart ws_server     # nama unit sesuai device
```

## 5. Setelah deploy

- Password lama yang tertanam di kode (`1234` untuk sudo, `adminqims123` gerbang
  PSS) harus **diganti** di device: `passwd` untuk user, dan hash SHA-256 baru
  di `home.php` (`PSS_PASSWORD_SHA256`).
- Cek log: `sudo tail -f /var/log/apache2/error.log | grep qims`.
- Uji: `save_data.php` tanpa login harus diarahkan ke `index.php`; POST tanpa
  token CSRF harus 403; ganti jam dengan tanggal tidak valid harus ditolak
  tanpa mengubah jam sistem.
