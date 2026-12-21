# Deploy firmware (BeagleBone)

Unit di device: `inclinoFirm.service`, binary `/home/user/projects/release/inclino_firm/inclinometer_fw`.
Jangan pasang `qimtronics-inclinometer.service` di device yang sama.

## Cara otomatis
`bash scripts/deploy_service.sh` — build, backup bertimestamp (5 terakhir), restart, cek `is-active` setelah 8 detik, rollback otomatis bila gagal.

## Cara manual
```sh
D=/home/user/projects/release/inclino_firm
# 1. backup DB (sesuaikan path DB)
sudo cp -a /home/user/Apps/<db>.db /home/user/Apps/<db>.db.bak.$(date +%Y%m%d_%H%M%S)
# 2. stop
sudo systemctl stop inclinoFirm.service
# 3. ganti binary
sudo cp -a $D/inclinometer_fw $D/inclinometer_fw.bak.$(date +%Y%m%d_%H%M%S)
sudo install -m755 build/inclinometer_fw $D/inclinometer_fw
# 4. unit baru (sekali saja, bila unit berubah)
sudo cp -a /etc/systemd/system/inclinoFirm.service /etc/systemd/system/inclinoFirm.service.bak
sudo cp systemd/inclinoFirm.service /etc/systemd/system/inclinoFirm.service   # atau: sudo systemctl edit --full inclinoFirm.service
sudo systemctl daemon-reload
# 5. start
sudo systemctl start inclinoFirm.service
```

## Verifikasi
```sh
systemctl is-active inclinoFirm.service
systemctl show inclinoFirm.service -p Restart -p RestartUSec -p ExecStopPost
sudo journalctl -u inclinoFirm.service -n 50 --no-pager
ls -l /home/user/Apps/log | tail
```
Setelah `ProtectSystem=full` aktif, pastikan firmware masih bisa menulis GPIO, DB, log, dan lock di `/run`; bila ada `Read-only file system` di journal, tambahkan path ke `ReadWritePaths`.

## Rollback
```sh
sudo systemctl stop inclinoFirm.service
sudo install -m755 $D/inclinometer_fw.bak.<TIMESTAMP> $D/inclinometer_fw
sudo cp -a /etc/systemd/system/inclinoFirm.service.bak /etc/systemd/system/inclinoFirm.service
sudo systemctl daemon-reload
sudo systemctl start inclinoFirm.service
```

## Izin file
- Simpan kunci TLS di `/home/user/Apps/private.pem.key`, `sudo chown root:root` dan `sudo chmod 600`; tidak boleh terbaca `www-data`.
- Jangan `chmod 775 /home/user/Apps` dengan grup `www-data` (membuat kunci dan DB bisa ditulis/dibaca web server).
