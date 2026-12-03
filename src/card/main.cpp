// KRA-Gate - firmware KARTU (ESP 2 = A1, ESP 3 = A2)
// Kartu = "penyimpan data": memancarkan advertising khusus dan menyimpan satu record
// (saldo + status + seq + MAC) di NVS. Kartu TIDAK punya kunci HMAC; keabsahan data
// diperiksa oleh gate/admin.
//
// ID kartu diatur lewat build flag:  -DCARD_ID=\"A1\"  (env card_a / card_b).
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <Preferences.h>
#include <BLEDevice.h>
#include <BLEServer.h>
#include <BLEUtils.h>
#include "kra_protocol.h"

#ifndef CARD_ID
#error "Definisikan CARD_ID, mis. -DCARD_ID=\"A1\" (lihat platformio.ini)"
#endif

static const int PIN_LED = 2;  // LED bawaan: berkedip saat data kartu berubah

static Preferences prefs;
static BLECharacteristic* gChar = nullptr;
static portMUX_TYPE gMux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool gBlink = false;   // diset dari callback BLE, ditangani di loop()
static volatile bool gDirty = false;   // ada record baru yang perlu dicetak/disimpan
static KraRecord gRec;

static void saveRecord(const KraRecord& r) {
  prefs.putBytes("rec", &r, sizeof(r));
}

static void loadRecord(KraRecord& r) {
  // Kartu baru: saldo 0, OUTSIDE, MAC nol -> gate menolak (BAD_RECORD) sampai di-issue ESP 4.
  memset(&r, 0, sizeof(r));
  if (prefs.getBytesLength("rec") == sizeof(r)) prefs.getBytes("rec", &r, sizeof(r));
}

class RecordCb : public BLECharacteristicCallbacks {
  void onWrite(BLECharacteristic* c) override {
    std::string v = c->getValue();
    if (v.size() != sizeof(KraRecord)) {
      // Panjang salah: tolak dengan mengembalikan nilai lama.
      portENTER_CRITICAL(&gMux);
      KraRecord keep = gRec;
      portEXIT_CRITICAL(&gMux);
      c->setValue((uint8_t*)&keep, sizeof(keep));
      return;
    }
    portENTER_CRITICAL(&gMux);
    memcpy(&gRec, v.data(), sizeof(gRec));
    portEXIT_CRITICAL(&gMux);
    gDirty = true;   // NVS ditulis di loop(), bukan di task BLE
    gBlink = true;
  }
};

class ServerCb : public BLEServerCallbacks {
  void onConnect(BLEServer*) override {}
  void onDisconnect(BLEServer*) override {
    BLEDevice::startAdvertising();  // mulai advertising lagi supaya gate bisa menemukan kartu
  }
};

static void startAdvertising() {
  uint8_t tag[KRA_TAG_LEN];
  kraPackTag(CARD_ID, tag);

  std::string mfg;
  mfg += (char)0xFF; mfg += (char)0xFF;      // company id 0xFFFF (testing)
  mfg += 'K'; mfg += 'R';
  mfg += (char)KRA_PROTO_VER;
  mfg.append((const char*)tag, KRA_TAG_LEN);

  BLEAdvertisementData adv;
  adv.setFlags(0x06);                        // LE general discoverable, BR/EDR not supported
  adv.setManufacturerData(mfg);

  BLEAdvertisementData scanResp;
  scanResp.setName(std::string("KRA-") + CARD_ID);  // memudahkan debug di nRF Connect

  BLEAdvertising* a = BLEDevice::getAdvertising();
  a->setAdvertisementData(adv);
  a->setScanResponseData(scanResp);
  a->setMinInterval(0x30);                   // 30 ms -> banyak sampel RSSI untuk gate
  a->setMaxInterval(0x50);                   // 50 ms
  BLEDevice::startAdvertising();
}

static void printRecord(const char* why) {
  KraRecord r;
  portENTER_CRITICAL(&gMux);
  r = gRec;
  portEXIT_CRITICAL(&gMux);
  Serial.printf("[%s] kartu %s | saldo=%lu status=%s seq=%u\n", why, CARD_ID,
                (unsigned long)r.balance,
                r.status == KRA_STATUS_INSIDE ? "DI DALAM" : "DI LUAR", (unsigned)r.seq);
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_LED, OUTPUT);

  prefs.begin("kra-card", false);
  loadRecord(gRec);

  BLEDevice::init(std::string("KRA-") + CARD_ID);
  // Daya advertising tetap (0 dBm) supaya kalibrasi RSSI di gate konsisten.
  BLEDevice::setPower(ESP_PWR_LVL_N0, ESP_BLE_PWR_TYPE_ADV);

  BLEServer* server = BLEDevice::createServer();
  server->setCallbacks(new ServerCb());
  BLEService* svc = server->createService(KRA_SERVICE_UUID);
  gChar = svc->createCharacteristic(KRA_RECORD_UUID,
              BLECharacteristic::PROPERTY_READ | BLECharacteristic::PROPERTY_WRITE);
  gChar->setCallbacks(new RecordCb());
  gChar->setValue((uint8_t*)&gRec, sizeof(gRec));
  svc->start();

  startAdvertising();
  printRecord("boot");
  Serial.println("Kartu siap. Belum di-issue? Gunakan ESP 4 (admin): issue " CARD_ID " <saldo>");
}

void loop() {
  if (gDirty) {
    gDirty = false;
    KraRecord r;
    portENTER_CRITICAL(&gMux);
    r = gRec;
    portEXIT_CRITICAL(&gMux);
    saveRecord(r);
    printRecord("tulis");
  }
  if (gBlink) {
    gBlink = false;
    digitalWrite(PIN_LED, HIGH);
    delay(80);
    digitalWrite(PIN_LED, LOW);
  }
  delay(20);
}
