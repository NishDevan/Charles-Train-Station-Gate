// SALIN file ini menjadi include/secrets.h lalu isi nilainya.
// include/secrets.h sudah ada di .gitignore -> JANGAN di-commit ke repo publik.
#pragma once

// WiFi (pakai hotspot HP kalau WiFi kampus memblokir port 1883)
#define WIFI_SSID     "isi-nama-wifi"
#define WIFI_PASS     "isi-password-wifi"

// Broker MQTT (Mosquitto lokal di laptop lebih aman daripada broker publik)
#define MQTT_HOST     "192.168.1.10"
#define MQTT_PORT     1883

// Awalan topik unik kelompok supaya tidak bentrok di broker publik
//   <prefix>/gate/log     gate -> Node-RED (JSON transaksi)
//   <prefix>/gate/status  gate -> Node-RED (heartbeat)
//   <prefix>/gate/cmd     Node-RED -> gate (override petugas)
//   <prefix>/admin/log    admin -> Node-RED (issue/topup/reset)
#define TOPIC_PREFIX  "iotXX/kra"

// Token yang harus ada di setiap perintah /gate/cmd (broker publik bisa dipalsukan)
#define CMD_TOKEN     "ganti-token-ini"

// Kunci HMAC data kartu. HARUS sama persis di gate dan admin. Min. 16 karakter.
#define KRA_SECRET    "ganti-kunci-rahasia-ini-16+"
