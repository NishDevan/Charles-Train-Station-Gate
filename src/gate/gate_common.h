// KRA-Gate - deklarasi bersama antar task gate.
//
// Arsitektur (actor model): task tidak saling memanggil fungsi, tetapi berkirim pesan lewat queue.
//   Core 0 (wireless) : bleScanTask, bleTxTask, mqttTask
//   Core 1 (real-time): sensorTask, gateTask (pengambil keputusan), displayTask
#pragma once
#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/timers.h>
#include "kra_protocol.h"
#include "gate_config.h"

// ---------------------------------------------------------------- pesan
enum EventType : uint8_t {
  EV_TAG_NEAR = 1,   // bleScanTask : kartu dekat (RSSI rata-rata >= ambang)
  EV_PRESENCE,       // sensorTask  : ada/tidaknya orang di gate (flag 1/0)
  EV_TX_DONE,        // bleTxTask   : transaksi kartu selesai (result, saldo)
  EV_CLOSE_TIMER,    // software timer : jeda tutup habis
  EV_MQTT_CMD,       // mqttTask    : perintah petugas (flag = CmdCode)
  EV_MODE_BTN        // ISR tombol  : ganti arah gate
};

enum CmdCode : uint8_t { CMD_NONE = 0, CMD_OPEN, CMD_CLOSE, CMD_MODE_IN, CMD_MODE_OUT };

struct Event {
  EventType type;
  int8_t    tagIdx;                     // indeks whitelist; KRA_TAG_COUNT = kartu tak dikenal
  int16_t   rssi;                       // RSSI rata-rata (dBm)
  uint8_t   flag;
  char      tag[KRA_TAG_LEN + 1];       // ID kartu (untuk log)
  uint8_t   addr[6];
  uint8_t   addrType;
  KraResult result;
  uint32_t  balBefore;
  uint32_t  balAfter;
};

struct TxReq {
  int8_t   tagIdx;
  int16_t  rssi;
  uint8_t  addr[6];
  uint8_t  addrType;
  KraDir   dir;
  uint32_t reqMs;                       // untuk membuang permintaan basi
};

struct LogMsg { char json[192]; };

// ---------------------------------------------------------------- status gate
enum GateState : uint8_t {
  GS_IDLE = 0,
  GS_TRANSACTING,
  GS_DENIED,
  GS_OPEN_WAIT_PASS,   // terbuka, menunggu orang lewat
  GS_OPEN_PASSING,     // orang sedang di gate
  GS_OPEN_CLEARING     // orang sudah lewat, menunggu jeda tutup (software timer)
};

inline const char* gateStateName(GateState s) {
  switch (s) {
    case GS_IDLE:           return "IDLE";
    case GS_TRANSACTING:    return "TRANSACTING";
    case GS_DENIED:         return "DENIED";
    case GS_OPEN_WAIT_PASS: return "OPEN_WAIT_PASS";
    case GS_OPEN_PASSING:   return "OPEN_PASSING";
    case GS_OPEN_CLEARING:  return "OPEN_CLEARING";
  }
  return "?";
}

// Salinan status gate untuk task lain (display, MQTT). Dilindungi gStateMutex.
struct GateSnapshot {
  GateState state;
  KraDir    dir;
  bool      presence;
  uint16_t  distCm;
  KraResult lastResult;
  char      lastTag[KRA_TAG_LEN + 1];
  uint32_t  balBefore;
  uint32_t  balAfter;
  int16_t   lastRssi;
};

// ---------------------------------------------------------------- objek RTOS (didefinisikan di main.cpp)
extern QueueHandle_t     gGateQ;      // semua event -> gateTask
extern QueueHandle_t     gTxQ;        // gateTask -> bleTxTask
extern QueueHandle_t     gLogQ;       // gateTask -> mqttTask (JSON log)
extern SemaphoreHandle_t gStateMutex; // melindungi gSnap
extern SemaphoreHandle_t gI2cMutex;   // melindungi bus I2C (display)
extern SemaphoreHandle_t gBleMutex;   // serialisasi scan vs transaksi GATT
extern TimerHandle_t     gCloseTimer; // one-shot: auto-close setelah orang lewat
extern GateSnapshot      gSnap;

void snapshotGet(GateSnapshot& out);
void bleRearm(int tagIdx);   // izinkan kartu memicu transaksi lagi tanpa harus menjauh (dipakai saat error)
void logEvent(KraDir dir, const char* tag, KraResult res,
              uint32_t before, uint32_t after, int rssi);

// ---------------------------------------------------------------- task
void bleScanTask(void*);
void bleTxTask(void*);
void sensorTask(void*);
void gateTask(void*);
void displayTask(void*);
void mqttTask(void*);      // tidak dibuat jika NO_MQTT
void serialTask(void*);    // perintah via Serial Monitor: in | out | open | close | p | help
