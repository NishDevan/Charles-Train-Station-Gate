// Task gate (core 1) - PENGAMBIL KEPUTUSAN. Satu-satunya pemilik state gate, servo, dan LED.
// Semua masukan datang sebagai Event lewat gGateQ (kartu dekat, orang ada/tidak, hasil transaksi,
// timer tutup, perintah MQTT, tombol mode). Tidak ada variabel state yang dibagi langsung antar task;
// task lain hanya membaca salinan (gSnap) yang dilindungi gStateMutex.
//
// Alur:
//   IDLE --kartu dekat--> TRANSACTING --OK--> OPEN_WAIT_PASS/OPEN_PASSING --orang lewat--> OPEN_CLEARING
//     ^                        |                                                               |
//     |                     ditolak                                          timer 50 ms + cek ulang sensor
//     +-------- DENIED <-------+                                                               |
//     +----------------------------------------------------------- gate menutup <---------------+
#include "gate_common.h"

namespace {

// ---------------------------------------------------------------- state (milik gateTask saja)
GateState state      = GS_IDLE;
KraDir    dir        = DEFAULT_DIR;
bool      presence   = false;
uint32_t  presenceSince = 0;
bool      noDevArmed = true;         // "orang tanpa kartu" hanya dinilai sekali per kehadiran
uint32_t  stateSince = 0;
uint32_t  closeDeadline = 0;
int       activeIdx  = -1;           // kartu yang sedang dilayani (untuk cooldown)
bool      txOutstanding = false;     // ada transaksi BLE yang belum selesai (walau gate sudah menyerah)
uint32_t  txStartMs  = 0;

uint32_t  cooldownUntil[KRA_TAG_COUNT + 1];
bool      cooldownOn[KRA_TAG_COUNT + 1];

inline bool reached(uint32_t now, uint32_t t) { return (int32_t)(now - t) >= 0; }

// ---------------------------------------------------------------- perangkat keras
void servoWriteUs(int us) {
#ifndef NO_SERVO
  uint32_t duty = (uint32_t)(((uint64_t)us * 65535ULL) / 20000ULL);   // 50 Hz, 16 bit
  ledcWrite(SERVO_CH, duty);
#else
  (void)us;
#endif
}

#ifdef SERVO_360
// Servo continuous: posisi hanya diperkirakan dari lama berputar.
bool     barrierOpen = false;   // tujuan terakhir (saat boot dianggap tertutup)
bool     servoMoving = false;
uint32_t servoStart  = 0;
uint32_t servoDur    = 0;

void barrierSet(bool open) {
  if (open == barrierOpen) return;   // sudah di/ menuju posisi itu: jangan diputar lagi
  uint32_t now  = millis();
  uint32_t full = open ? SERVO_OPEN_MOVE_MS : SERVO_CLOSE_MOVE_MS;
  uint32_t dur  = full;
  if (servoMoving) {                 // dibalik di tengah jalan: kembali sejauh yang sudah ditempuh
    uint32_t oldFull = open ? SERVO_CLOSE_MOVE_MS : SERVO_OPEN_MOVE_MS;
    uint32_t done    = now - servoStart;
    uint32_t left    = done < servoDur ? servoDur - done : 0;
    dur = full * (oldFull - left) / oldFull;
  }
  barrierOpen = open;
  servoStart  = now;
  servoDur    = dur;
  servoMoving = true;
  servoWriteUs(open ? SERVO_OPEN_SPIN_US : SERVO_CLOSE_SPIN_US);
}

void servoStep(uint32_t now) {
  if (servoMoving && (now - servoStart) >= servoDur) {
    servoWriteUs(SERVO_STOP_US);
    servoMoving = false;
  }
}

// Lama gateTask boleh menunggu event tanpa melewati saat servo harus berhenti.
uint32_t loopWaitMs() {
  if (!servoMoving) return 50;
  uint32_t done = millis() - servoStart;
  if (done >= servoDur) return 0;
  return (servoDur - done) < 50 ? (servoDur - done) : 50;
}
#else
// Servo posisi (180 derajat): cukup kirim sudut tujuan.
void barrierSet(bool open) { servoWriteUs(open ? SERVO_OPEN_US : SERVO_CLOSED_US); }
void servoStep(uint32_t) {}
uint32_t loopWaitMs() { return 50; }
#endif

void hwInit() {
#ifndef NO_LEDS
  pinMode(PIN_LED_RED, OUTPUT);
  pinMode(PIN_LED_GREEN, OUTPUT);
  digitalWrite(PIN_LED_RED, HIGH);
  digitalWrite(PIN_LED_GREEN, LOW);
#endif
#ifndef NO_SERVO
  ledcSetup(SERVO_CH, 50, 16);
  ledcAttachPin(PIN_SERVO, SERVO_CH);
#endif
#ifdef SERVO_360
  servoWriteUs(SERVO_STOP_US);       // jangan berputar saat boot; palang dianggap sudah tertutup
#else
  servoWriteUs(SERVO_CLOSED_US);
#endif
}

void updateLeds(uint32_t now) {
#ifndef NO_LEDS
  bool open = (state == GS_OPEN_WAIT_PASS || state == GS_OPEN_PASSING || state == GS_OPEN_CLEARING);
  bool red;
  if (open)                 red = false;
  else if (state == GS_DENIED) red = ((now / 150) % 2) == 0;   // berkedip
  else                      red = true;
  digitalWrite(PIN_LED_RED, red ? HIGH : LOW);
  digitalWrite(PIN_LED_GREEN, open ? HIGH : LOW);
#else
  (void)now;
#endif
}

// ---------------------------------------------------------------- status & snapshot
void publishSnapshot() {
  xSemaphoreTake(gStateMutex, portMAX_DELAY);
  gSnap.state    = state;
  gSnap.dir      = dir;
  gSnap.presence = presence;
  xSemaphoreGive(gStateMutex);
}

void setState(GateState s) {
  GateState old = state;
  state = s;
  stateSince = millis();
  publishSnapshot();
  if (old != s) Serial.printf("[GATE] %s -> %s\n", gateStateName(old), gateStateName(s));
}

void setLast(KraResult r, const char* tag, uint32_t before, uint32_t after, int rssi) {
  xSemaphoreTake(gStateMutex, portMAX_DELAY);
  gSnap.lastResult = r;
  strncpy(gSnap.lastTag, tag, KRA_TAG_LEN);
  gSnap.lastTag[KRA_TAG_LEN] = 0;
  gSnap.balBefore = before;
  gSnap.balAfter  = after;
  gSnap.lastRssi  = (int16_t)rssi;
  xSemaphoreGive(gStateMutex);
}

void startCooldown(int idx, uint32_t now, uint32_t ms = COOLDOWN_MS) {
  if (idx < 0 || idx > KRA_TAG_COUNT) return;
  cooldownOn[idx] = true;
  cooldownUntil[idx] = now + ms;
}

// ---------------------------------------------------------------- aksi
void openGate() {
  Serial.println("[SERVO] palang BUKA");
  barrierSet(true);
  setState(presence ? GS_OPEN_PASSING : GS_OPEN_WAIT_PASS);
}

void closeGate() {
  xTimerStop(gCloseTimer, 0);
  Serial.println("[SERVO] palang TUTUP");
  barrierSet(false);
  uint32_t now = millis();
  startCooldown(activeIdx, now);
  activeIdx = -1;
  noDevArmed = !presence;            // jika masih ada orang berdiri, jangan langsung dianggap "tanpa kartu"
  setState(GS_IDLE);
}

void deny(KraResult r, const char* tag, int idx, uint32_t before, uint32_t after, int rssi) {
  uint32_t now = millis();
  setLast(r, tag, before, after, rssi);
  logEvent(dir, tag, r, before, after, rssi);
  bool transient = (r == KRA_ERR_CONNECT || r == KRA_ERR_WRITE);
  startCooldown(idx, now, transient ? 1000 : COOLDOWN_MS);   // error teknis: boleh coba lagi lebih cepat
  if (transient) bleRearm(idx);                              // ...dan tanpa harus menjauh dulu
  activeIdx = -1;
  setState(GS_DENIED);
}

// ---------------------------------------------------------------- penanganan event
void onTagNear(const Event& e) {
  uint32_t now = millis();
  int idx = e.tagIdx;
  if (idx < 0 || idx > KRA_TAG_COUNT) return;
  if (state != GS_IDLE || txOutstanding) {
    bleRearm(idx);                   // gate sedang sibuk: jangan "hangus"-kan kartu, picu lagi nanti
    return;
  }
  if (cooldownOn[idx] && !reached(now, cooldownUntil[idx])) return;   // sengaja tetap disarmed

  noDevArmed = false;                // ada perangkat -> bukan kasus "orang tanpa kartu"

  if (idx == KRA_TAG_COUNT) {        // berformat KRA tapi tidak ada di whitelist
    deny(KRA_DENIED_UNKNOWN_TAG, e.tag, idx, 0, 0, e.rssi);
    return;
  }

  TxReq rq;
  memset(&rq, 0, sizeof(rq));
  rq.tagIdx = (int8_t)idx;
  rq.rssi   = e.rssi;
  memcpy(rq.addr, e.addr, 6);
  rq.addrType = e.addrType;
  rq.dir    = dir;
  rq.reqMs  = now;
  if (xQueueSend(gTxQ, &rq, 0) != pdTRUE) {
    deny(KRA_ERR_CONNECT, KRA_TAGS[idx], idx, 0, 0, e.rssi);
    return;
  }
  Serial.printf("[TAG] %s dekat (RSSI %d dBm), mode %s -> transaksi\n", KRA_TAGS[idx], (int)e.rssi, kraDirName(dir));
  txOutstanding = true;
  txStartMs = now;
  activeIdx = idx;
  setLast(KRA_OK, KRA_TAGS[idx], 0, 0, e.rssi);
  setState(GS_TRANSACTING);
}

void onTxDone(const Event& e) {
  txOutstanding = false;
  if (state != GS_TRANSACTING) {
    // Transaksi selesai setelah gate menyerah (timeout). Catat saja; gate tidak dibuka.
    logEvent(dir, e.tagIdx >= 0 && e.tagIdx < KRA_TAG_COUNT ? KRA_TAGS[e.tagIdx] : "?",
             e.result, e.balBefore, e.balAfter, e.rssi);
    return;
  }
  const char* tag = (e.tagIdx >= 0 && e.tagIdx < KRA_TAG_COUNT) ? KRA_TAGS[e.tagIdx] : "?";
  if (e.result == KRA_OK) {
    setLast(KRA_OK, tag, e.balBefore, e.balAfter, e.rssi);
    logEvent(dir, tag, KRA_OK, e.balBefore, e.balAfter, e.rssi);
    openGate();
  } else {
    deny(e.result, tag, e.tagIdx, e.balBefore, e.balAfter, e.rssi);
  }
}

void onPresence(const Event& e) {
  uint32_t now = millis();
  presence = e.flag != 0;
  if (presence) presenceSince = now;
  else          noDevArmed = true;

  switch (state) {
    case GS_OPEN_WAIT_PASS:
      if (presence) setState(GS_OPEN_PASSING);
      break;
    case GS_OPEN_PASSING:
      if (!presence) {               // orang sudah lewat -> mulai jeda tutup (software timer)
        closeDeadline = now + CLOSE_DELAY_MS;
        xTimerChangePeriod(gCloseTimer, pdMS_TO_TICKS(CLOSE_DELAY_MS), 0);   // juga menyalakan timer
        setState(GS_OPEN_CLEARING);
      }
      break;
    case GS_OPEN_CLEARING:
      if (presence) {                // ada orang lagi di lajur -> batalkan penutupan
        xTimerStop(gCloseTimer, 0);
        setState(GS_OPEN_PASSING);
      }
      break;
    default:
      break;
  }
  publishSnapshot();
}

void onCloseTimer() {
  uint32_t now = millis();
  if (state != GS_OPEN_CLEARING) return;           // event basi
  if (!reached(now, closeDeadline)) return;        // event dari timer lama
  if (presence) {                                  // cek ulang ultrasonik: masih ada orang -> jangan tutup
    setState(GS_OPEN_PASSING);
    return;
  }
  closeGate();
}

void setDir(KraDir d) {
  dir = d;
  publishSnapshot();
  logEvent(dir, "-", KRA_MODE_CHANGE, 0, 0, 0);
}

void onModeButton() {
  if (state != GS_IDLE) return;                    // arah hanya boleh diganti saat gate siaga
  setDir(dir == KRA_DIR_IN ? KRA_DIR_OUT : KRA_DIR_IN);
}

void onMqttCmd(const Event& e) {
  switch ((CmdCode)e.flag) {
    case CMD_OPEN:
      if (state == GS_IDLE || state == GS_DENIED) {
        activeIdx = -1;
        setLast(KRA_MANUAL_OPEN, "-", 0, 0, 0);
        logEvent(dir, "-", KRA_MANUAL_OPEN, 0, 0, 0);
        openGate();
      }
      break;
    case CMD_CLOSE:
      if (state == GS_OPEN_WAIT_PASS || state == GS_OPEN_PASSING || state == GS_OPEN_CLEARING) closeGate();
      break;
    case CMD_MODE_IN:
      if (state == GS_IDLE && dir != KRA_DIR_IN) setDir(KRA_DIR_IN);
      break;
    case CMD_MODE_OUT:
      if (state == GS_IDLE && dir != KRA_DIR_OUT) setDir(KRA_DIR_OUT);
      break;
    default:
      break;
  }
}

void handle(const Event& e) {
  switch (e.type) {
    case EV_TAG_NEAR:    onTagNear(e);    break;
    case EV_PRESENCE:    onPresence(e);   break;
    case EV_TX_DONE:     onTxDone(e);     break;
    case EV_CLOSE_TIMER: onCloseTimer();  break;
    case EV_MQTT_CMD:    onMqttCmd(e);    break;
    case EV_MODE_BTN:    onModeButton();  break;
  }
}

// Pemeriksaan berbasis waktu (dipanggil setiap ≤ 50 ms).
void periodic(uint32_t now) {
  servoStep(now);
  if (txOutstanding && (now - txStartMs) > 45000UL) txOutstanding = false;   // pengaman jika bleTxTask macet
  switch (state) {
    case GS_IDLE:
      if (presence && noDevArmed && (now - presenceSince) >= NO_DEVICE_MS) {
        noDevArmed = false;          // sekali per kehadiran; aktif lagi setelah lajur kosong
        deny(KRA_DENIED_NO_DEVICE, "-", -1, 0, 0, 0);
      }
      break;
    case GS_TRANSACTING:
      if ((now - stateSince) >= TX_TIMEOUT_MS) deny(KRA_ERR_CONNECT, "-", activeIdx, 0, 0, 0);
      break;
    case GS_DENIED:
      if ((now - stateSince) >= DENIED_HOLD_MS) setState(GS_IDLE);
      break;
    case GS_OPEN_CLEARING:
      // Pengaman: event timer bisa datang <1 ms lebih awal (tick FreeRTOS vs millis) lalu diabaikan,
      // atau hilang karena antrean penuh. Tanpa ini gate tertahan terbuka selamanya.
      if (reached(now, closeDeadline)) onCloseTimer();
      break;
    case GS_OPEN_WAIT_PASS:
      if ((now - stateSince) >= OPEN_TIMEOUT_MS) {
        logEvent(dir, "-", KRA_NO_PASS, 0, 0, 0);   // dibuka tapi tidak ada yang lewat
        closeGate();
      }
      break;
    default:
      break;
  }
}

// ---------------------------------------------------------------- ISR tombol mode
volatile uint32_t gLastIsrTick = 0;

void IRAM_ATTR modeIsr() {
  uint32_t t = xTaskGetTickCountFromISR();
  if ((t - gLastIsrTick) < pdMS_TO_TICKS(250)) return;   // debounce
  gLastIsrTick = t;
  Event e;
  memset(&e, 0, sizeof(e));
  e.type = EV_MODE_BTN;
  BaseType_t woken = pdFALSE;
  xQueueSendFromISR(gGateQ, &e, &woken);
  if (woken) portYIELD_FROM_ISR();
}

}  // namespace

void gateTask(void*) {
  hwInit();
  pinMode(PIN_MODE_BTN, INPUT_PULLUP);   // tanpa tombol terpasang: pull-up menahan HIGH, aman
  attachInterrupt(digitalPinToInterrupt(PIN_MODE_BTN), modeIsr, FALLING);

  setState(GS_IDLE);
  Serial.printf("Gate siap. Arah: %s | tarif Rp %lu | min. saldo masuk Rp %lu\n",
                kraDirName(dir), (unsigned long)FARE, (unsigned long)MIN_BALANCE);

  Event e;
  for (;;) {
    if (xQueueReceive(gGateQ, &e, pdMS_TO_TICKS(loopWaitMs())) == pdTRUE) handle(e);
    uint32_t now = millis();
    periodic(now);
    updateLeds(now);
  }
}
