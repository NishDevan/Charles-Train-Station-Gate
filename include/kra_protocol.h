// KRA-Gate - protokol bersama (gate, kartu, admin).
// File ini sengaja bebas dari Arduino/BLE supaya bisa dites di laptop (env: native).
#pragma once
#include <stdint.h>
#include <string.h>

// ---------------------------------------------------------------- BLE
// Service + characteristic GATT tempat "dompet" kartu disimpan.
#define KRA_SERVICE_UUID "6b7a0001-4b52-4120-8a1e-4b5241474154"
#define KRA_RECORD_UUID  "6b7a0002-4b52-4120-8a1e-4b5241474154"

// Paket advertising kartu (manufacturer data, company id 0xFFFF = "testing"):
//   FF FF | 'K' 'R' | versi | ID kartu (4 byte ASCII, sisa diisi 0)
// Gate/admin hanya menganggap perangkat yang formatnya persis begini.
#define KRA_PROTO_VER   1
#define KRA_TAG_LEN     4
#define KRA_MFG_LEN     (2 + 2 + 1 + KRA_TAG_LEN)

// ---------------------------------------------------------------- Data kartu
enum KraStatus : uint8_t {
  KRA_STATUS_OUTSIDE = 0,  // kartu berada di luar (sudah tap OUT / baru di-issue)
  KRA_STATUS_INSIDE  = 1   // kartu berada di dalam (sudah tap IN)
};

// Satu characteristic berisi saldo + status + seq + MAC, jadi ditulis ATOMIK
// (satu write): saldo dan status tidak mungkin berubah sebagian.
struct __attribute__((packed)) KraRecord {
  uint32_t balance;  // dalam rupiah
  uint8_t  status;   // KraStatus
  uint16_t seq;      // naik setiap perubahan (anti-rollback)
  uint8_t  mac[8];   // HMAC-SHA256 (dipotong 8 byte) atas (tagId, balance, status, seq)
};
static_assert(sizeof(KraRecord) == 15, "KraRecord harus 15 byte (muat di MTU default 23)");

// ---------------------------------------------------------------- Arah gate
enum KraDir : uint8_t { KRA_DIR_IN = 0, KRA_DIR_OUT = 1 };

inline const char* kraDirName(KraDir d) { return d == KRA_DIR_IN ? "IN" : "OUT"; }

// ---------------------------------------------------------------- Hasil transaksi
enum KraResult : uint8_t {
  KRA_OK = 0,
  KRA_DENIED_SALDO_MIN,       // saldo kurang dari minimum masuk / tarif
  KRA_DENIED_ALREADY_INSIDE,  // mode IN tapi kartu masih berstatus INSIDE (belum tap OUT)
  KRA_DENIED_NOT_ENTERED,     // mode OUT tapi kartu berstatus OUTSIDE (belum tap IN)
  KRA_DENIED_UNKNOWN_TAG,     // kartu berformat KRA tapi ID tidak ada di whitelist
  KRA_DENIED_NO_DEVICE,       // sensor mendeteksi orang tapi tidak ada kartu
  KRA_DENIED_BAD_RECORD,      // MAC data kartu salah (belum di-issue / dimodifikasi)
  KRA_DENIED_ROLLBACK,        // seq kartu lebih lama dari yang pernah dilihat gate
  KRA_ERR_CONNECT,            // gagal konek / baca kartu
  KRA_ERR_WRITE,              // gagal menulis / verifikasi tulis kartu
  KRA_MANUAL_OPEN,            // dibuka manual oleh petugas (MQTT)
  KRA_NO_PASS,                // gate terbuka tapi tidak ada yang lewat (timeout)
  KRA_MODE_CHANGE             // arah gate diganti (IN <-> OUT)
};

inline const char* kraResultName(KraResult r) {
  switch (r) {
    case KRA_OK:                     return "OK";
    case KRA_DENIED_SALDO_MIN:       return "DENIED_SALDO_MIN";
    case KRA_DENIED_ALREADY_INSIDE:  return "DENIED_ALREADY_INSIDE";
    case KRA_DENIED_NOT_ENTERED:     return "DENIED_NOT_ENTERED";
    case KRA_DENIED_UNKNOWN_TAG:     return "DENIED_UNKNOWN_TAG";
    case KRA_DENIED_NO_DEVICE:       return "DENIED_NO_DEVICE";
    case KRA_DENIED_BAD_RECORD:      return "DENIED_BAD_RECORD";
    case KRA_DENIED_ROLLBACK:        return "DENIED_ROLLBACK";
    case KRA_ERR_CONNECT:            return "ERR_CONNECT";
    case KRA_ERR_WRITE:              return "ERR_WRITE";
    case KRA_MANUAL_OPEN:            return "MANUAL_OPEN";
    case KRA_NO_PASS:                return "NO_PASS";
    case KRA_MODE_CHANGE:            return "MODE_CHANGE";
  }
  return "?";
}

// ---------------------------------------------------------------- ID kartu
// ID kartu dipaket jadi 4 byte (ASCII, sisa 0) -> dipakai di advertising & HMAC.
inline void kraPackTag(const char* id, uint8_t out[KRA_TAG_LEN]) {
  memset(out, 0, KRA_TAG_LEN);
  for (int i = 0; i < KRA_TAG_LEN && id[i]; i++) out[i] = (uint8_t)id[i];
}
