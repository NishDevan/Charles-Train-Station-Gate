// KRA-Gate - firmware ADMIN (ESP 4)
// Lewat Serial Monitor (115200, newline): cek saldo, top-up, issue kartu, reset status.
//   help
//   list                     scan kartu KRA di sekitar
//   check <ID>               tampilkan saldo, status, seq, validitas MAC
//   issue <ID> <saldo>       kartu baru / re-issue: saldo = nilai, status = LUAR
//   topup <ID> <jumlah>      tambah saldo (kartu harus valid)
//   reset <ID>               kembalikan status ke LUAR (kartu "nyangkut" di dalam)
// Dekatkan ESP admin ke kartu (± 1 m). Hasil dikirim best-effort ke MQTT <prefix>/admin/log.
#include <Arduino.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include "kra_auth.h"
#include "kra_client.h"

static const uint32_t MAX_BALANCE = 10000000UL;  // batas wajar saldo (Rp 10 juta)

static WiFiClient gNet;
static PubSubClient gMqtt(gNet);
static KraLink gLink;
static char gLine[96];
static size_t gLen = 0;

// ---------------------------------------------------------------- util
static void rupiah(char* out, size_t n, uint32_t v) {
  snprintf(out, n, "Rp %lu", (unsigned long)v);
}

static bool validTag(const char* id) {
  size_t n = id ? strlen(id) : 0;
  return n >= 1 && n <= KRA_TAG_LEN;
}

static void publishAdmin(const char* action, const char* tag, uint32_t before, uint32_t after) {
  if (WiFi.status() != WL_CONNECTED) { Serial.println("(MQTT: WiFi belum tersambung, log tidak dikirim)"); return; }
  if (!gMqtt.connected()) {
    char cid[40];
    snprintf(cid, sizeof(cid), "kra-admin-%08lX", (unsigned long)(ESP.getEfuseMac() & 0xFFFFFFFF));
    if (!gMqtt.connect(cid)) { Serial.println("(MQTT: gagal konek broker, log tidak dikirim)"); return; }
  }
  char topic[80], json[160];
  snprintf(topic, sizeof(topic), "%s/admin/log", TOPIC_PREFIX);
  snprintf(json, sizeof(json),
           "{\"dev\":\"ADMIN\",\"action\":\"%s\",\"tag\":\"%s\",\"before\":%lu,\"after\":%lu}",
           action, tag, (unsigned long)before, (unsigned long)after);
  gMqtt.publish(topic, json);
}

// Cari kartu lalu hubungkan. Mengembalikan true jika koneksi GATT siap.
static bool connectCard(const char* id) {
  uint8_t addr[6], type;
  int rssi;
  Serial.printf("Mencari kartu %s ...\n", id);
  if (!kraFindCard(id, addr, type, rssi, 3) && !kraFindCard(id, addr, type, rssi, 3)) {
    Serial.println("GAGAL: kartu tidak terlihat. Dekatkan kartu & pastikan menyala.");
    return false;
  }
  Serial.printf("Ketemu (RSSI %d dBm), menghubungkan...\n", rssi);
  if (!gLink.open(addr, type)) { Serial.println("GAGAL: tidak bisa konek GATT."); return false; }
  return true;
}

static void printRecord(const char* id, const KraRecord& r, bool macOk) {
  char b[24];
  rupiah(b, sizeof(b), r.balance);
  Serial.printf("Kartu %s | saldo %s | status %s | seq %u | MAC %s\n", id, b,
                r.status == KRA_STATUS_INSIDE ? "DI DALAM" : "DI LUAR", (unsigned)r.seq,
                macOk ? "VALID" : "TIDAK VALID (belum di-issue / data diubah)");
}

// ---------------------------------------------------------------- perintah
static void cmdList() {
  Serial.println("Scan 4 detik...");
  BLEScan* scan = BLEDevice::getScan();
  scan->setActiveScan(false);
  BLEScanResults res = scan->start(4, false);
  int n = 0;
  for (int i = 0; i < res.getCount(); i++) {
    BLEAdvertisedDevice d = res.getDevice(i);
    char id[KRA_TAG_LEN + 1];
    if (!kraParseAdv(d, id)) continue;
    Serial.printf("  kartu %-4s  RSSI %d dBm\n", id, d.getRSSI());
    n++;
  }
  if (!n) Serial.println("  (tidak ada kartu KRA)");
  scan->clearResults();
}

static void cmdCheck(const char* id) {
  if (!connectCard(id)) return;
  KraRecord r;
  bool ok = gLink.read(r);
  gLink.close();
  if (!ok) { Serial.println("GAGAL: baca data kartu."); return; }
  printRecord(id, r, kraVerify(id, r));
}

static void cmdIssue(const char* id, uint32_t balance) {
  if (balance > MAX_BALANCE) { Serial.println("GAGAL: saldo melebihi batas."); return; }
  if (!connectCard(id)) return;
  KraRecord cur;
  if (!gLink.read(cur)) { gLink.close(); Serial.println("GAGAL: baca data kartu."); return; }
  KraRecord next;
  memset(&next, 0, sizeof(next));
  next.balance = balance;
  next.status  = KRA_STATUS_OUTSIDE;
  next.seq     = (uint16_t)(cur.seq + 1);   // seq tidak pernah mundur (anti-rollback di gate)
  kraSign(id, next);
  bool ok = gLink.write(next);
  gLink.close();
  if (!ok) { Serial.println("GAGAL: tulis/verifikasi data kartu."); return; }
  Serial.println("BERHASIL: kartu di-issue.");
  printRecord(id, next, true);
  publishAdmin("ISSUE", id, cur.balance, next.balance);
}

static void cmdTopup(const char* id, uint32_t amount) {
  if (amount == 0) { Serial.println("GAGAL: jumlah harus > 0."); return; }
  if (!connectCard(id)) return;
  KraRecord cur;
  if (!gLink.read(cur)) { gLink.close(); Serial.println("GAGAL: baca data kartu."); return; }
  if (!kraVerify(id, cur)) {
    gLink.close();
    Serial.println("GAGAL: MAC kartu tidak valid. Kartu baru? Gunakan: issue <ID> <saldo>");
    return;
  }
  if (cur.balance > MAX_BALANCE || amount > MAX_BALANCE - cur.balance) {
    gLink.close();
    Serial.println("GAGAL: saldo akan melebihi batas.");
    return;
  }
  KraRecord next = cur;
  next.balance = cur.balance + amount;
  next.seq     = (uint16_t)(cur.seq + 1);
  kraSign(id, next);
  bool ok = gLink.write(next);
  gLink.close();
  if (!ok) { Serial.println("GAGAL: tulis/verifikasi data kartu."); return; }
  Serial.println("BERHASIL: top-up.");
  printRecord(id, next, true);
  publishAdmin("TOPUP", id, cur.balance, next.balance);
}

static void cmdReset(const char* id) {
  if (!connectCard(id)) return;
  KraRecord cur;
  if (!gLink.read(cur)) { gLink.close(); Serial.println("GAGAL: baca data kartu."); return; }
  if (!kraVerify(id, cur)) {
    gLink.close();
    Serial.println("GAGAL: MAC kartu tidak valid; reset ditolak. Gunakan issue jika kartu rusak.");
    return;
  }
  KraRecord next = cur;
  next.status = KRA_STATUS_OUTSIDE;
  next.seq    = (uint16_t)(cur.seq + 1);
  kraSign(id, next);
  bool ok = gLink.write(next);
  gLink.close();
  if (!ok) { Serial.println("GAGAL: tulis/verifikasi data kartu."); return; }
  Serial.println("BERHASIL: status direset ke DI LUAR.");
  printRecord(id, next, true);
  // Dashboard memakai RESET ini untuk membetulkan hitungan "penumpang di dalam".
  publishAdmin("RESET", id, cur.balance, next.balance);
}

static void help() {
  Serial.println(
      "Perintah:\n"
      "  list\n"
      "  check <ID>\n"
      "  issue <ID> <saldo>\n"
      "  topup <ID> <jumlah>\n"
      "  reset <ID>\n"
      "Contoh: issue A1 50000");
}

static void handleLine(char* line) {
  char* cmd = strtok(line, " \t");
  if (!cmd) return;
  char* a1 = strtok(nullptr, " \t");
  char* a2 = strtok(nullptr, " \t");

  if (!strcmp(cmd, "help"))  { help(); return; }
  if (!strcmp(cmd, "list"))  { cmdList(); return; }

  if (!validTag(a1)) { Serial.println("ID kartu tidak valid (1-4 karakter). Ketik: help"); return; }

  if (!strcmp(cmd, "check")) { cmdCheck(a1); return; }
  if (!strcmp(cmd, "reset")) { cmdReset(a1); return; }

  if (!strcmp(cmd, "issue") || !strcmp(cmd, "topup")) {
    char* end = nullptr;
    unsigned long v = a2 ? strtoul(a2, &end, 10) : 0;
    if (!a2 || *end != 0) { Serial.println("Jumlah harus angka. Contoh: issue A1 50000"); return; }
    if (!strcmp(cmd, "issue")) cmdIssue(a1, (uint32_t)v);
    else                       cmdTopup(a1, (uint32_t)v);
    return;
  }
  Serial.println("Perintah tidak dikenal. Ketik: help");
}

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("\n=== KRA-Gate ADMIN (ESP 4) ===");

  BLEDevice::init("KRA-ADMIN");

  // WiFi/MQTT opsional: admin tetap berfungsi tanpa jaringan.
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  gMqtt.setServer(MQTT_HOST, MQTT_PORT);
  gMqtt.setSocketTimeout(3);
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 6000) delay(200);
  Serial.println(WiFi.status() == WL_CONNECTED ? "WiFi tersambung (log MQTT aktif)."
                                               : "WiFi tidak tersambung (mode offline).");
  help();
}

void loop() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      gLine[gLen] = 0;
      gLen = 0;
      handleLine(gLine);
      Serial.print("> ");
    } else if (gLen < sizeof(gLine) - 1) {
      gLine[gLen++] = c;
    }
  }
  if (gMqtt.connected()) gMqtt.loop();
  delay(5);
}
