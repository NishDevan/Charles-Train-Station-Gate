# KRA-Gate — Kode Redeem Auditore Gate

Gate stasiun otomatis berbasis **4 × ESP32**. Pengguna tidak perlu mengeluarkan kartu atau memindai QR:
cukup **mendekatkan kartu BLE** ke gate. Gate mengenali kartu dari kekuatan sinyal Bluetooth (RSSI),
membaca/menulis saldo yang tersimpan **di kartu itu sendiri**, lalu membuka palang (servo) jika syaratnya terpenuhi.

> Proyek akhir praktikum IoT — FreeRTOS, ESP32, PlatformIO (Arduino framework, C/C++).

---

## 1. Introduction

### 1.1 Latar belakang
Gerbang KRL/MRT umumnya mengharuskan pengguna men-tap kartu atau memindai QR. Proyek ini mengeksplorasi
versi yang lebih ringan: identitas pengguna dikenali lewat **kedekatan perangkat Bluetooth**, dengan pembayaran
bergaya e-money (saldo di kartu, potong saat keluar).

### 1.2 Perangkat
| ESP32 | Peran | Firmware (env PlatformIO) |
|---|---|---|
| ESP 1 | **Gate**: scan BLE, baca/tulis kartu, servo, sensor ultrasonik, LED, display, WiFi+MQTT | `gate` (LCD) / `gate_oled` (OLED) / `gate_calib` |
| ESP 2 | **Kartu A1** (e-money): advertising khusus + menyimpan saldo & status | `card_a` |
| ESP 3 | **Kartu A2** | `card_b` |
| ESP 4 | **Admin**: cek saldo, top-up, issue kartu, reset status | `admin` |

### 1.3 Aturan transaksi
Gate satu arah pada satu waktu, arah bisa diganti saat berjalan (tombol di gate atau perintah MQTT dari petugas).

| Situasi | Mode IN (masuk) | Mode OUT (keluar) |
|---|---|---|
| Kartu normal, syarat terpenuhi | Buka. Status → **DI DALAM**. Saldo **tidak** dipotong | Buka. Saldo **dipotong tarif**. Status → **DI LUAR** |
| Saldo kurang | Ditolak jika saldo < **MIN_BALANCE** (Rp 5.000) | Ditolak jika saldo < **FARE** (Rp 3.000) |
| Status tidak cocok | Ditolak jika kartu masih **DI DALAM** (belum tap OUT) | Ditolak jika kartu **DI LUAR** (belum tap IN) |
| Kartu "nyangkut" | Reset status hanya lewat **ESP 4** (`reset <ID>`) | idem |
| Orang terdeteksi tanpa kartu | Ditolak (`DENIED_NO_DEVICE`) | idem |
| Perangkat BLE sembarang (HP, earbud) | Diabaikan — hanya format advertising KRA + ID di whitelist yang diproses | idem |
| Kartu dimodifikasi / belum di-issue | Ditolak (`DENIED_BAD_RECORD`, MAC tidak valid) | idem |

Tarif dan saldo minimum diatur di `src/gate/gate_config.h` (`MIN_BALANCE >= FARE` dijaga `static_assert`
supaya penumpang yang bisa masuk pasti bisa keluar).

---

## 2. Implementation

### 2.1 Struktur proyek
```
platformio.ini            env: gate, gate_bench, gate_oled, gate_calib, card_a, card_b, admin, native
include/
  kra_protocol.h          UUID, format advertising, KraRecord (15 byte), kode hasil
  kra_decide.h            aturan keputusan (fungsi murni -> bisa dites di laptop)
  kra_auth.h              HMAC-SHA256 record kartu (mbedtls), hanya gate + admin
  kra_client.h            sisi central BLE: parse advertising, scan, GATT baca/tulis
  secrets.example.h       salin menjadi secrets.h (WiFi, MQTT, token, kunci HMAC)
src/gate/                 ESP 1 (6 task FreeRTOS)
src/card/                 ESP 2/3
src/admin/                ESP 4
test/test_decide/         unit test aturan keputusan (Unity, env native)
tools/host-sim/           simulasi state machine gate di laptop
```

### 2.2 Wiring gate (ESP 1)
| Komponen | Pin ESP32 | Catatan |
|---|---|---|
| Servo (palang maket) | GPIO 18 | MG996R: **wajib catu 5-6 V terpisah (min. 2-3 A)**, GND disatukan dengan ESP32; jangan dari pin 5 V ESP32/USB. Detail kabel & kotak 3D: `cad/v2/README.md`. Servo yang terpasang versi **360°** (flag `SERVO_360`): palang harus tertutup saat ESP dinyalakan |
| LED merah | GPIO 25 | seri resistor ±220 Ω ke GND |
| LED hijau | GPIO 26 | seri resistor ±220 Ω ke GND |
| HC-SR04 TRIG | GPIO 27 | |
| HC-SR04 ECHO | GPIO 34 | **WAJIB pembagi tegangan**: ECHO → 1 kΩ → GPIO34, dan GPIO34 → 2 kΩ → GND (5 V → ±3,3 V) |
| HC-SR04 VCC / GND | 5 V / GND | |
| LCD I2C 20×4 (2004A) | SDA 21, SCL 22 | VCC 5 V, alamat `0x27` (jika kosong coba `0x3F`, ubah `LCD_ADDR`). LCD 16×2 tetap bisa: ubah `LCD_COLS`/`LCD_ROWS` |
| OLED SSD1306 (cadangan) | SDA 21, SCL 22 | alamat `0x3C`, pakai env `gate_oled` |
| Tombol ganti arah | GPIO 32 → GND | pakai pull-up internal, memakai interrupt |

Kartu dan admin tidak butuh komponen tambahan (LED bawaan GPIO 2 berkedip saat data kartu berubah).

### 2.3 Format data kartu dan keamanan
Seluruh "dompet" ada di **satu characteristic GATT** sehingga saldo dan status berubah **atomik** dalam satu write:

```
KraRecord (15 byte, little-endian):  balance u32 | status u8 | seq u16 | mac[8]
mac = HMAC-SHA256(KRA_SECRET, tagId[4] | balance | status | seq)[0..7]
```
- Kunci `KRA_SECRET` hanya ada di **gate dan admin**; kartu hanyalah penyimpan (NVS). Mengedit saldo lewat
  aplikasi BLE (mis. nRF Connect) membuat MAC tidak cocok → ditolak.
- MAC mengikat ID kartu, sehingga record kartu A1 tidak bisa disalin ke A2.
- `seq` naik setiap perubahan. Gate menyimpan `seq` terbesar yang pernah dilihat per kartu dan menolak record
  yang lebih lama (`DENIED_ROLLBACK`), mencegah pemulihan record lama (saldo lama) di kartu.
- Setiap tulis diverifikasi: write-with-response, lalu dibaca balik dan dibandingkan.
- Kartu baru berisi nol → MAC tidak valid → harus di-issue dulu oleh ESP 4.

### 2.4 Arsitektur FreeRTOS pada gate
Model aktor: task tidak memanggil satu sama lain, melainkan berkirim pesan lewat queue. `gateTask` adalah satu-satunya
pemilik state gate, servo, dan LED.

| Task | Core | Prioritas | Stack | Tugas |
|---|---|---|---|---|
| `gateTask` | 1 | 4 | 4096 | Pengambil keputusan, state machine, servo, LED |
| `sensorTask` | 1 | 3 | 3072 | HC-SR04 tiap 60 ms (`vTaskDelayUntil`), histeresis → ada/tidak orang |
| `bleTxTask` | 0 | 3 | 8192 | Transaksi GATT: baca → verifikasi → putuskan → tulis → verifikasi tulis |
| `bleScanTask` | 0 | 2 | 4096 | Scan terus-menerus, RSSI rata-rata per kartu |
| `mqttTask` | 0 | 1 | 6144 | WiFi, publish log/status, terima perintah petugas |
| `displayTask` | 1 | 1 | 4096 | LCD/OLED, hanya menulis saat teks berubah |

**State machine gate** (`task_gate.cpp`):
`IDLE → TRANSACTING → OPEN_WAIT_PASS → OPEN_PASSING → OPEN_CLEARING → IDLE`, dan `DENIED` (LED merah berkedip ±2 s).

### 2.5 Pemetaan ke modul praktikum
| Modul | Penerapan | Lokasi kode |
|---|---|---|
| **1** — RTOS vs GPOS, ESP32 dual-core, PlatformIO | Core 0 = wireless (BLE, WiFi/MQTT), Core 1 = real-time (sensor, servo, keputusan); satu proyek PlatformIO multi-env | `src/gate/main.cpp` (`xTaskCreatePinnedToCore`), `platformio.ini` |
| **2** — Task & prioritas | 6 task dengan prioritas berbeda (tabel di atas) | `src/gate/main.cpp` |
| **3** — Queue | `gGateQ` menyalurkan jarak/RSSI dari `bleScanTask` dan status keberadaan dari `sensorTask` ke `gateTask`; `gTxQ` (permintaan transaksi), `gLogQ` (log ke MQTT) | `gate_common.h`, `task_ble.cpp`, `task_sensor.cpp` |
| **4** — Mutex | `gStateMutex` (snapshot state gate), `gBleMutex` (transaksi baca/tulis saldo vs scan), `gI2cMutex` (bus I2C display) | `main.cpp`, `task_ble.cpp`, `task_display.cpp` |
| **5** — Software timer | `gCloseTimer` (one-shot) untuk auto-close setelah orang lewat; saat timer habis, gate **memeriksa ulang** sensor — jika masih ada orang, palang tidak menutup. Callback timer hanya mengirim event ke queue | `main.cpp`, `task_gate.cpp` (`onPresence`, `onCloseTimer`) |
| **6** — Komunikasi antar-device | BLE advertising + scanning untuk kedekatan; BLE GATT untuk baca, potong, dan isi saldo | `kra_client.h`, `task_ble.cpp`, `src/card/main.cpp` |
| **7** — WiFi & MQTT | Log transaksi ke broker, perintah override petugas (dengan token) | `task_mqtt.cpp` |
| **9** — Node-RED | Dashboard riwayat, hitung masuk/keluar, tombol kontrol manual (lihat 2.7) | *(flow Node-RED)* |

Tambahan: tombol ganti arah memakai **interrupt (ISR)** yang mengirim event dengan `xQueueSendFromISR` (debounce 250 ms).

### 2.6 Alur satu transaksi
1. Kartu mengiklankan paket khusus (`FF FF 'K' 'R' ver ID`) tiap 30–50 ms.
2. `bleScanTask` mengumpulkan RSSI tiap paket, rata-rata 5 sampel. Jika ≥ `RSSI_NEAR_DBM` → `EV_TAG_NEAR`.
   Satu pendekatan = satu transaksi (kartu baru boleh memicu lagi setelah menjauh).
3. `gateTask` mengirim permintaan ke `bleTxTask`; scan dihentikan, konek GATT, baca record, verifikasi MAC,
   cek rollback, jalankan `kraDecide()`, tulis record baru, verifikasi tulis.
4. Hasil kembali sebagai `EV_TX_DONE`. OK → servo membuka; selain itu → `DENIED` dan alasan tampil di display.
5. Sensor ultrasonik menandai orang lewat → timer tutup → cek ulang sensor → palang menutup.
6. Setiap kejadian dicatat sebagai JSON ke MQTT.

### 2.7 MQTT dan Node-RED
Awalan topik diatur `TOPIC_PREFIX` di `secrets.h` (pakai nama unik kelompok).

| Topik | Arah | Isi |
|---|---|---|
| `<prefix>/gate/log` | gate → Node-RED | `{"gate":"G1","dir":"IN","tag":"A1","result":"OK","before":50000,"after":50000,"rssi":-58}` |
| `<prefix>/gate/status` | gate → Node-RED | heartbeat 10 s (retained): `state`, `dir`, `presence`, `dist`, `heap`, `up`; Last Will `online:false` |
| `<prefix>/gate/cmd` | Node-RED → gate | `{"token":"…","cmd":"open"}`, `{"token":"…","cmd":"close"}`, `{"token":"…","cmd":"mode","value":"OUT"}` |
| `<prefix>/admin/log` | admin → Node-RED | `{"dev":"ADMIN","action":"ISSUE\|TOPUP\|RESET","tag":"A1","before":0,"after":50000}` |

Nilai `result`: `OK`, `DENIED_SALDO_MIN`, `DENIED_ALREADY_INSIDE`, `DENIED_NOT_ENTERED`, `DENIED_UNKNOWN_TAG`,
`DENIED_NO_DEVICE`, `DENIED_BAD_RECORD`, `DENIED_ROLLBACK`, `ERR_CONNECT`, `ERR_WRITE`, `MANUAL_OPEN`, `NO_PASS`, `MODE_CHANGE`.

Aturan hitung di dashboard:
- **Masuk** = jumlah `result=OK` dengan `dir=IN`; **Keluar** = `OK` dengan `dir=OUT`.
- `NO_PASS` (gerbang dibuka tapi tak ada yang lewat) mengurangi hitungan arah yang sama.
- **Di dalam** = Masuk − Keluar − jumlah `action=RESET` dari `admin/log`.
- ESP32 tidak punya jam (RTC): beri **timestamp di Node-RED** saat pesan diterima.

### 2.8 Build dan upload
1. Pasang VS Code + ekstensi PlatformIO.
2. Salin `include/secrets.example.h` → `include/secrets.h`, isi WiFi/MQTT/token. **Kunci `KRA_SECRET` otomatis sama
   untuk gate dan admin** karena keduanya dibangun dari file yang sama. `secrets.h` ada di `.gitignore`;
   **jangan di-commit** ke repo publik.
3. Sesuaikan `KRA_TAGS` di `src/gate/gate_config.h` dengan ID kartu (`A1`, `A2`).
4. Upload per ESP (pilih port yang sesuai):
   ```
   pio run -e card_a -t upload      # ESP 2
   pio run -e card_b -t upload      # ESP 3
   pio run -e admin  -t upload      # ESP 4
   pio run -e gate   -t upload      # ESP 1   (gate_oled jika memakai OLED)
   ```
5. Di Serial Monitor ESP 4 (115200, newline): `issue A1 50000` dan `issue A2 4000` (A2 untuk uji saldo kurang).

### 2.8a Uji awal: hanya ESP32, tanpa komponen (env `gate_bench`)
Untuk mencoba alur BLE + saldo sebelum servo, LED, sensor, dan LCD dirakit, upload ESP 1 dengan:
```
pio run -e gate_bench -t upload
```
Env ini mematikan komponen lewat build flag (`NO_SERVO`, `NO_LEDS`, `NO_SENSOR`, `NO_DISPLAY`, `NO_MQTT`) dan menambah
`RSSI_DEBUG`. Semua keluaran ke **Serial Monitor** (115200). Setelah komponen terpasang, hapus flag yang sesuai di
`platformio.ini` (atau pindah ke env `gate`).

| Komponen | Di mode bench |
|---|---|
| Servo | tidak digerakkan; dicetak `[SERVO] palang BUKA / TUTUP` |
| LED | tidak dipakai; perubahan state dicetak `[GATE] IDLE -> TRANSACTING` dst. |
| Sensor ultrasonik | **disimulasikan**: orang "muncul" 1 s setelah gate terbuka dan "pergi" 0,8 s kemudian, sehingga palang menutup normal |
| LCD/OLED | teks display dicetak `[DISPLAY] baris1 \| baris2 \| baris3 \| baris4` |
| WiFi/MQTT | mati; log tetap dicetak `[LOG] {...}` |
| Tombol arah | tidak perlu; pakai perintah Serial di bawah |

Perintah di Serial Monitor ESP 1 (ketik lalu Enter; juga aktif di env `gate`):
`in` / `out` (ganti arah, hanya saat siaga), `open` / `close` (manual), `p` (bench: tandai ada/tidak ada orang, untuk uji
"orang tanpa kartu"), `help`.

Contoh keluaran satu transaksi sukses (urutan baris bisa sedikit berbeda):
```
[RSSI] kartu A1 rata-rata -52 dBm (5 sampel) DEKAT
[TAG] A1 dekat (RSSI -52 dBm), mode IN -> transaksi
[GATE] IDLE -> TRANSACTING
[LOG] {"gate":"G1","dir":"IN","tag":"A1","result":"OK","before":50000,"after":50000,"rssi":-52}
[SERVO] palang BUKA
[GATE] TRANSACTING -> OPEN_WAIT_PASS
[DISPLAY] BERHASIL A1 | Saldo 50000
[SENSOR-SIM] orang masuk ke gate
[GATE] OPEN_WAIT_PASS -> OPEN_PASSING
[SENSOR-SIM] orang sudah lewat
[GATE] OPEN_PASSING -> OPEN_CLEARING
[SERVO] palang TUTUP
[GATE] OPEN_CLEARING -> IDLE
```

Urutan uji bench:
1. Upload `card_a` (ESP 2), `card_b` (ESP 3), `admin` (ESP 4). Di Serial Monitor ESP 4: `issue A1 50000`, `issue A2 4000`, `check A1`.
2. Upload `gate_bench` ke ESP 1 dan buka Serial Monitor-nya.
3. **Satu kartu pada satu waktu**: jauhkan atau cabut daya kartu lainnya, lalu dekatkan kartu ke ESP 1.
   Lihat baris `[RSSI]`; jika tidak pernah `DEKAT`, naikkan `RSSI_NEAR_DBM` (mis. -75) di `gate_config.h`.
4. Satu pendekatan = satu transaksi. Untuk tap berikutnya, **jauhkan kartu ≥ 1 m (atau matikan sebentar), tunggu ±5 detik**,
   lalu dekatkan lagi.
5. Urutan skenario: IN dengan A1 (OK) → IN lagi (ditolak, belum tap OUT) → `out` → A1 (OK, saldo 47.000) → OUT lagi
   (ditolak, belum tap IN) → `in` → A2 (ditolak, saldo kurang) → `check A1` di ESP 4 untuk memastikan saldo/status di kartu.
6. Orang tanpa kartu: ketik `p`, tunggu 1 detik → `DENIED_NO_DEVICE`; ketik `p` lagi untuk "orang pergi".

### 2.9 Admin (ESP 4) — perintah Serial
| Perintah | Fungsi |
|---|---|
| `list` | scan kartu KRA di sekitar |
| `check A1` | saldo, status, seq, validitas MAC |
| `issue A1 50000` | kartu baru / re-issue: saldo = nilai, status = DI LUAR |
| `topup A1 10000` | tambah saldo (kartu harus valid) |
| `reset A1` | kembalikan status ke DI LUAR (kartu nyangkut di dalam) — dilaporkan ke dashboard |

Dekatkan ESP admin ke kartu (± 1 m, tidak berdekatan dengan gate saat mengisi).

### 2.10 Kalibrasi RSSI (wajib sebelum demo)
RSSI BLE sangat dipengaruhi posisi antena, tubuh manusia, dan lingkungan.
1. Upload env `gate_calib`; Serial Monitor mencetak `[RSSI] kartu A1 rata-rata -58 dBm … DEKAT/jauh`.
2. Taruh kartu pada jarak yang diinginkan "dekat" (mis. 20–30 cm) dengan posisi seperti saat dipakai; catat nilainya.
3. Atur `RSSI_NEAR_DBM` sedikit di bawah nilai itu, lalu pastikan pada ±1 m statusnya "jauh".
   Selisih 5–6 dB antar bacaan itu wajar; `RSSI_HYST_DB` mencegah memicu ulang saat nilai naik-turun.
4. Atur `PRESENCE_CM` sesuai posisi sensor, dan `SERVO_OPEN_US` / `SERVO_CLOSED_US` sesuai maket. Untuk servo 360° (`SERVO_360`), yang diatur adalah
   `SERVO_OPEN_MOVE_MS` / `SERVO_CLOSE_MOVE_MS` (lama berputar).

---

## 3. Testing and Evaluation

### 3.1 Yang sudah diverifikasi (di komputer, tanpa hardware)
| Pemeriksaan | Cara | Hasil |
|---|---|---|
| Aturan saldo/status IN-OUT | `pio test -e native` — 16 unit test (batas saldo, double tap, reset, wrap `seq`, status ilegal, siklus penuh) | 16/16 lulus |
| State machine gate | `bash tools/host-sim/run.sh` — 16 skenario, 77 pemeriksaan (+8 pada varian `gate_bench`) (alur normal, orang kembali saat jeda tutup, timer basi, saldo kurang, orang tanpa kartu, NO_PASS, tombol mode, perintah MQTT, transaksi macet, cooldown, kartu asing, mode OUT) | 77/77 dan 85/85 (bench) lulus |
| Format HMAC | dibandingkan dengan implementasi Python independen; record yang diubah (saldo/status/seq), disalin ke ID lain, atau kosong → ditolak | sesuai |
| Kompilasi seluruh firmware (gate, gate_bench, gate_oled, gate_calib, kartu, admin, dan tiap flag `NO_*`) | g++ `-O2 -Wall -Wextra` terhadap tiruan header yang mengikuti signature library Arduino-ESP32 2.0.17 | tanpa error/warning |

> **Batasan jujur:** toolchain ESP32 tidak dapat diunduh di lingkungan pembuatan kode, jadi firmware **belum
> pernah dikompilasi oleh PlatformIO/Arduino-ESP32 asli dan belum dijalankan di ESP32**. Perilaku radio (RSSI, koneksi GATT,
> koeksistensi BLE + WiFi) harus diuji di perangkat. Jika `pio run` menolak suatu baris, kirim pesan error lengkapnya.

### 3.2 Uji di hardware (isi hasilnya)
Siapkan: A1 saldo Rp 50.000, A2 saldo Rp 4.000 (`issue` lewat ESP 4).

| # | Skenario | Yang diharapkan | Hasil | Catatan |
|---|---|---|---|---|
| 1 | Mode IN, A1 mendekat, orang lewat | Buka; A1 → DI DALAM, saldo tetap; tutup otomatis setelah lewat | ☐ | |
| 2 | Mode IN, A1 tap lagi | Ditolak "Belum tap OUT" | ☐ | |
| 3 | Mode OUT, A1 mendekat | Buka; saldo 50.000 → 47.000; status DI LUAR | ☐ | |
| 4 | Mode OUT, A1 tap lagi | Ditolak "Belum tap IN" | ☐ | |
| 5 | Mode IN, A2 (Rp 4.000) | Ditolak "Saldo kurang" | ☐ | |
| 6 | Orang di depan sensor tanpa kartu > 1 s | Ditolak "Tdk ada kartu", LED merah berkedip | ☐ | |
| 7 | HP/perangkat BLE lain mendekat | Diabaikan | ☐ | |
| 8 | nRF Connect: ubah saldo A1 lalu mendekat | Ditolak "Kartu invalid" | ☐ | |
| 9 | Tangan menghalangi sensor saat jeda tutup | Palang tidak menutup sampai bebas | ☐ | |
| 10 | Dibuka tapi tidak ada yang lewat | Menutup sendiri ±5 s, log `NO_PASS` | ☐ | |
| 11 | Kartu nyangkut INSIDE → `reset A1` di ESP 4 | Bisa masuk lagi; dashboard "di dalam" berkurang | ☐ | |
| 12 | Ganti arah lewat tombol dan MQTT | Display dan log mengikuti arah | ☐ | |
| 13 | Perintah `open`/`close` dari Node-RED (token benar / salah) | Benar: dijalankan. Salah: diabaikan | ☐ | |
| 14 | WiFi/broker dimatikan | Gate tetap bekerja; log terkirim setelah tersambung (maks. 16 terakhir) | ☐ | |
| 15 | Top-up A2 lewat ESP 4 lalu coba masuk | Saldo naik; kini boleh masuk | ☐ | |
| 16 | Ukur jarak: RSSI vs jarak (20/50/100 cm) | Tabel + grafik untuk laporan | ☐ | |

### 3.3 Keterbatasan yang diketahui (cantumkan di laporan)
- **Replay/clone**: ID kartu dan record bersifat statis; perangkat yang menyalin advertising + record yang valid
  bisa dipakai bergantian (saldo tetap konsisten karena `seq`, tapi identitas fisik tidak dibuktikan). Perbaikan
  nyata butuh challenge-response dengan kunci di kartu.
- **Tap tapi tidak lewat**: di mode IN kartu sudah berstatus DI DALAM walau tidak lewat → direset lewat ESP 4.
- **RSSI bukan jarak**: dipengaruhi tubuh/orientasi; ambang harus dikalibrasi, tidak setepat UWB.
- **Connect BLE tanpa timeout**: `BLEClient::connect()` di core 2.0.17 tidak punya parameter timeout; jika kartu
  menghilang saat konek, task transaksi bisa tertahan sampai stack BLE menyerah. Gate menolak (`ERR_CONNECT`) setelah
  `TX_TIMEOUT_MS` dan mengabaikan hasil yang terlambat.
- **Broker MQTT publik tidak aman**: topik bisa disadap/dipalsukan; perintah dilindungi token, tetapi pakai Mosquitto lokal
  bila memungkinkan. WiFi kampus kadang memblokir port 1883 → pakai hotspot.
- **Penyimpanan kartu tanpa enkripsi**: saldo terbaca siapa saja (tidak bisa diubah tanpa kunci).
- **Pasangan satu kartu**: jika dua kartu sah mendekat bersamaan, gate melayani yang lebih dulu terdeteksi.

---

## 4. Conclusion
*(Lengkapi setelah uji hardware: apakah kedekatan BLE cukup andal sebagai pengganti tap kartu, berapa lama satu transaksi
(dari kartu dekat sampai palang terbuka), dan apa yang perlu diperbaiki.)*

---

## 5. References
- Espressif, *Arduino-ESP32 documentation* — https://docs.espressif.com/projects/arduino-esp32/
- Arduino-ESP32 BLE library (core 2.0.17) — https://github.com/espressif/arduino-esp32/tree/2.0.17/libraries/BLE
- FreeRTOS, *Kernel documentation* (queues, mutexes, software timers) — https://www.freertos.org/
- PlatformIO documentation — https://docs.platformio.org/
- PubSubClient (MQTT untuk Arduino) — https://github.com/knolleary/pubsubclient
- ArduinoJson — https://arduinojson.org/
- Node-RED — https://nodered.org/
- MQTT — https://mqtt.org/
- Modul praktikum IoT (Modul 1–7, 9) dan ketentuan proyek akhir.
