// KRA-Gate - konfigurasi gate (pin, tarif, ambang RSSI, waktu). Ubah di sini.
#pragma once
#include <stdint.h>
#include "kra_protocol.h"

// ---------------------------------------------------------------- identitas
#define GATE_ID "G1"
static const KraDir DEFAULT_DIR = KRA_DIR_IN;   // arah saat boot; bisa diganti runtime

// ---------------------------------------------------------------- pin
static const int PIN_SERVO     = 18;
static const int PIN_LED_RED   = 25;
static const int PIN_LED_GREEN = 26;
static const int PIN_TRIG      = 27;
static const int PIN_ECHO      = 34;   // input-only. WAJIB pembagi tegangan 5V -> 3.3V dari HC-SR04!
static const int PIN_MODE_BTN  = 32;   // ke GND saat ditekan (INPUT_PULLUP)
static const int PIN_SDA       = 21;
static const int PIN_SCL       = 22;

// ---------------------------------------------------------------- display
static const uint8_t LCD_ADDR  = 0x27;  // alamat I2C LCD (kadang 0x3F)
static const uint8_t LCD_COLS  = 20;    // LCD 2004A = 20 kolom x 4 baris (LCD 1602: 16 x 2 - hanya baris 1-2 dipakai)
static const uint8_t LCD_ROWS  = 4;
static const uint8_t OLED_ADDR = 0x3C;  // alamat I2C OLED SSD1306

// ---------------------------------------------------------------- tarif (rupiah)
static const uint32_t FARE        = 3000;   // dipotong saat tap OUT
static const uint32_t MIN_BALANCE = 5000;   // saldo minimum untuk boleh masuk
static_assert(MIN_BALANCE >= FARE, "MIN_BALANCE harus >= FARE supaya penumpang yang masuk pasti bisa keluar");

// ---------------------------------------------------------------- whitelist kartu
// Hanya kartu berformat KRA dengan ID di daftar ini yang diproses. Sesuaikan dengan CARD_ID.
static const char* const KRA_TAGS[] = {"A1", "A2"};
static const int KRA_TAG_COUNT = (int)(sizeof(KRA_TAGS) / sizeof(KRA_TAGS[0]));

// ---------------------------------------------------------------- RSSI (KALIBRASI!)
// Ukur RSSI kartu pada jarak yang Anda inginkan (mis. 30 cm) lewat log serial, lalu atur.
static const int      RSSI_NEAR_DBM     = -78;   // rata-rata >= nilai ini -> kartu "dekat"
static const int      RSSI_HYST_DB      = 6;     // kartu dianggap "menjauh" jika rata-rata < NEAR - HYST
                                                 // (baru setelah itu kartu yang sama boleh memicu lagi)
static const int      RSSI_WINDOW       = 5;     // jumlah sampel moving average
static const int      RSSI_MIN_SAMPLES  = 3;     // minimal sampel sebelum dianggap valid
static const uint32_t RSSI_STALE_MS     = 1500;  // sampel lebih tua dari ini dibuang
static const uint32_t SCAN_RESTART_MS   = 30000; // restart scan berkala (membersihkan daftar hasil)

// ---------------------------------------------------------------- sensor ultrasonik
static const uint16_t PRESENCE_CM       = 50;    // jarak < ini = ada orang di gate
static const uint32_t SENSOR_PERIOD_MS  = 60;
static const uint8_t  PRESENCE_ON_N     = 2;     // sampel berturut-turut untuk "ada"
static const uint8_t  PRESENCE_OFF_N    = 5;    // sampel berturut-turut untuk "tidak ada"

// ---------------------------------------------------------------- waktu gate (ms)
static const uint32_t NO_DEVICE_MS      = 1000;  // orang berdiri tanpa kartu selama ini -> ditolak
static const uint32_t DENIED_HOLD_MS    = 2000;  // lama tampilan "ditolak" (LED merah berkedip)
static const uint32_t OPEN_TIMEOUT_MS   = 5000;  // gate terbuka tapi tak ada yang lewat -> tutup
static const uint32_t CLOSE_DELAY_MS    = 50; // jeda setelah orang lewat sebelum menutup
static const uint32_t COOLDOWN_MS       = 5000;  // kartu yang sama diabaikan selama ini setelah transaksi
static const uint32_t TX_TIMEOUT_MS     = 7000;  // batas waktu satu transaksi BLE

// ---------------------------------------------------------------- MODE BENCH (uji tanpa komponen)
// Komponen yang belum terpasang dimatikan lewat build flag (lihat env gate_bench di platformio.ini):
//   -DNO_SERVO    servo tidak digerakkan (hanya dicetak ke Serial)
//   -DNO_LEDS     LED merah/hijau tidak dipakai
//   -DNO_SENSOR   HC-SR04 tidak dipakai; orang lewat DISIMULASIKAN setiap gate terbuka
//   -DNO_DISPLAY  LCD/OLED tidak dipakai; teks display dicetak ke Serial
//   -DNO_MQTT     WiFi + MQTT tidak dipakai
// Hapus flag-nya satu per satu saat komponennya sudah terpasang.
static const uint32_t SIM_PASS_DELAY_MS    = 1000;  // NO_SENSOR: orang "muncul" sekian ms setelah gate terbuka
static const uint32_t SIM_PASS_DURATION_MS = 800;   // NO_SENSOR: lama orang "berdiri" di gate

// ---------------------------------------------------------------- servo (gerbang maket)
static const int SERVO_CH        = 0;
// MG996R: lebar pulsa 500-2500 us = ~0-180 derajat (sekitar 11 us/derajat; 90 derajat ~ 1000 us dari posisi tutup).
// Nilai di bawah hanya titik awal: kalibrasi dengan env gate_calib sampai palang mendatar saat TUTUP dan tegak saat BUKA.
// Servo MG996R WAJIB dicatu 5-6 V terpisah (min. 2-3 A), GND disatukan dengan ESP32 - lihat cad/v2/README.md.
static const int SERVO_CLOSED_US = 600;     // palang mendatar (menutup)
static const int SERVO_OPEN_US   = 1700;    // palang tegak (sesuaikan dengan maket)

// ---- Servo 360 derajat (continuous rotation), aktif dengan flag -DSERVO_360 (lihat platformio.ini).
// Pulsa mengatur ARAH & KECEPATAN, bukan sudut: servo diputar selama waktu tertentu lalu dihentikan.
// Tidak ada umpan balik posisi, jadi palang HARUS dalam posisi tertutup saat ESP dinyalakan.
static const int      SERVO_STOP_US       = 0;     // 0 = tanpa pulsa (servo diam)
static const int      SERVO_OPEN_SPIN_US  = 1700;  // arah buka  (jika terbalik, tukar dengan nilai di bawah)
static const int      SERVO_CLOSE_SPIN_US = 1300;  // arah tutup
static const uint32_t SERVO_OPEN_MOVE_MS  = 725;  // KALIBRASI: lama berputar sampai palang tegak
static const uint32_t SERVO_CLOSE_MOVE_MS = 790;  // KALIBRASI: lama berputar sampai palang mendatar
