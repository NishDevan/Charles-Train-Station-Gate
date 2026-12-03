// Sisi "central" BLE (dipakai gate dan admin): parsing advertising kartu,
// cari kartu lewat scan, dan koneksi GATT baca/tulis record.
// API sudah dicek terhadap header Arduino-ESP32 2.0.17.
#pragma once
#include <Arduino.h>
#include <BLEDevice.h>
#include <BLEUtils.h>
#include <BLEScan.h>
#include <BLEClient.h>
#include "kra_protocol.h"

// Parse advertising: true jika perangkat berformat KRA; id = ID kartu (string, NUL-terminated).
inline bool kraParseAdv(BLEAdvertisedDevice& d, char id[KRA_TAG_LEN + 1]) {
  if (!d.haveManufacturerData()) return false;
  std::string m = d.getManufacturerData();
  if (m.size() != KRA_MFG_LEN) return false;
  if ((uint8_t)m[0] != 0xFF || (uint8_t)m[1] != 0xFF) return false;
  if (m[2] != 'K' || m[3] != 'R' || (uint8_t)m[4] != KRA_PROTO_VER) return false;
  memcpy(id, m.data() + 5, KRA_TAG_LEN);
  id[KRA_TAG_LEN] = 0;
  return true;
}

inline void kraCopyAddr(BLEAdvertisedDevice& d, uint8_t addr[6], uint8_t& type) {
  memcpy(addr, *d.getAddress().getNative(), 6);
  type = (uint8_t)d.getAddressType();
}

// Koneksi GATT ke satu kartu. Satu BLEClient dipakai ulang (tidak di-delete) -> tidak bocor memori.
// Catatan: BLEClient::connect() di Arduino-ESP32 2.0.17 tidak punya parameter timeout;
// jika kartu hilang saat connect, ia kembali setelah timeout stack BLE (puluhan detik).
class KraLink {
 public:
  bool open(const uint8_t addr[6], uint8_t addrType) {
    close();
    if (!_client) _client = BLEDevice::createClient();
    uint8_t a[6];
    memcpy(a, addr, 6);
    if (!_client->connect(BLEAddress(a), (esp_ble_addr_type_t)addrType)) return false;
    BLERemoteService* svc = _client->getService(BLEUUID(KRA_SERVICE_UUID));
    if (!svc) { close(); return false; }
    _ch = svc->getCharacteristic(BLEUUID(KRA_RECORD_UUID));
    if (!_ch || !_ch->canRead() || !_ch->canWrite()) { close(); return false; }
    return true;
  }

  bool read(KraRecord& out) {
    if (!_ch) return false;
    std::string v = _ch->readValue();
    if (v.size() != sizeof(KraRecord)) return false;
    memcpy(&out, v.data(), sizeof(KraRecord));
    return true;
  }

  // Tulis dengan response, lalu baca balik dan bandingkan (verifikasi tulis).
  bool write(const KraRecord& rec) {
    if (!_ch) return false;
    KraRecord copy = rec;
    _ch->writeValue((uint8_t*)&copy, sizeof(copy), true);
    KraRecord chk;
    if (!read(chk)) return false;
    return memcmp(&chk, &rec, sizeof(rec)) == 0;
  }

  void close() {
    _ch = nullptr;
    if (_client && _client->isConnected()) _client->disconnect();
  }

 private:
  BLEClient* _client = nullptr;
  BLERemoteCharacteristic* _ch = nullptr;
};

// Cari satu kartu dengan ID tertentu lewat scan (blocking, dipakai admin).
inline bool kraFindCard(const char* tagId, uint8_t addr[6], uint8_t& addrType,
                        int& rssi, uint32_t seconds = 3) {
  BLEScan* scan = BLEDevice::getScan();
  scan->setActiveScan(false);
  scan->setInterval(100);
  scan->setWindow(99);
  BLEScanResults res = scan->start(seconds, false);
  bool found = false;
  int best = -999;
  for (int i = 0; i < res.getCount(); i++) {
    BLEAdvertisedDevice d = res.getDevice(i);
    char id[KRA_TAG_LEN + 1];
    if (!kraParseAdv(d, id)) continue;
    if (strncmp(id, tagId, KRA_TAG_LEN) != 0) continue;
    if (d.getRSSI() > best) {
      best = d.getRSSI();
      kraCopyAddr(d, addr, addrType);
      found = true;
    }
  }
  rssi = best;
  scan->clearResults();
  return found;
}
