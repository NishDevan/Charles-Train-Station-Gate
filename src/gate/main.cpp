// KRA-Gate - firmware GATE (ESP 1): inisialisasi objek RTOS dan pembuatan task.
#include <BLEDevice.h>
#include "gate_common.h"

QueueHandle_t     gGateQ      = nullptr;
QueueHandle_t     gTxQ        = nullptr;
QueueHandle_t     gLogQ       = nullptr;
SemaphoreHandle_t gStateMutex = nullptr;
SemaphoreHandle_t gI2cMutex   = nullptr;
SemaphoreHandle_t gBleMutex   = nullptr;
TimerHandle_t     gCloseTimer = nullptr;
GateSnapshot      gSnap;

void snapshotGet(GateSnapshot& out) {
  xSemaphoreTake(gStateMutex, portMAX_DELAY);
  out = gSnap;
  xSemaphoreGive(gStateMutex);
}

// Susun JSON log lalu kirim ke antrean log. Jika penuh (offline lama), buang yang paling lama.
void logEvent(KraDir dir, const char* tag, KraResult res,
              uint32_t before, uint32_t after, int rssi) {
  LogMsg m;
  snprintf(m.json, sizeof(m.json),
           "{\"gate\":\"%s\",\"dir\":\"%s\",\"tag\":\"%s\",\"result\":\"%s\","
           "\"before\":%lu,\"after\":%lu,\"rssi\":%d}",
           GATE_ID, kraDirName(dir), tag, kraResultName(res),
           (unsigned long)before, (unsigned long)after, rssi);
  Serial.printf("[LOG] %s\n", m.json);
  if (xQueueSend(gLogQ, &m, 0) != pdTRUE) {
    LogMsg drop;
    xQueueReceive(gLogQ, &drop, 0);
    xQueueSend(gLogQ, &m, 0);
  }
}

// Callback software timer: berjalan di task timer FreeRTOS -> HANYA mengirim event, tidak boleh memblokir.
static void closeTimerCb(TimerHandle_t) {
  Event e;
  memset(&e, 0, sizeof(e));
  e.type = EV_CLOSE_TIMER;
  xQueueSend(gGateQ, &e, 0);
}

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println("\n=== KRA-Gate GATE (ESP 1) ===");

  memset(&gSnap, 0, sizeof(gSnap));
  gSnap.state = GS_IDLE;
  gSnap.dir   = DEFAULT_DIR;
  strcpy(gSnap.lastTag, "-");

  gGateQ      = xQueueCreate(16, sizeof(Event));
  gTxQ        = xQueueCreate(2,  sizeof(TxReq));
  gLogQ       = xQueueCreate(16, sizeof(LogMsg));
  gStateMutex = xSemaphoreCreateMutex();
  gI2cMutex   = xSemaphoreCreateMutex();
  gBleMutex   = xSemaphoreCreateMutex();
  gCloseTimer = xTimerCreate("closeT", pdMS_TO_TICKS(CLOSE_DELAY_MS), pdFALSE, nullptr, closeTimerCb);

  if (!gGateQ || !gTxQ || !gLogQ || !gStateMutex || !gI2cMutex || !gBleMutex || !gCloseTimer) {
    Serial.println("FATAL: gagal membuat objek RTOS");
    while (true) delay(1000);
  }

  BLEDevice::init("KRA-GATE");   // satu kali, sebelum task BLE jalan

  // Core 0 = wireless, Core 1 = real-time.
  //                                  fungsi         nama       stack  param   prio  handle  core
  xTaskCreatePinnedToCore(bleScanTask, "bleScan", 4096, nullptr, 2, nullptr, 0);
  xTaskCreatePinnedToCore(bleTxTask,   "bleTx",   8192, nullptr, 3, nullptr, 0);
#ifndef NO_MQTT
  xTaskCreatePinnedToCore(mqttTask,    "mqtt",    6144, nullptr, 1, nullptr, 0);
#else
  Serial.println("[BENCH] WiFi/MQTT NONAKTIF (NO_MQTT)");
#endif
  xTaskCreatePinnedToCore(sensorTask,  "sensor",  3072, nullptr, 3, nullptr, 1);
  xTaskCreatePinnedToCore(gateTask,    "gate",    4096, nullptr, 4, nullptr, 1);
  xTaskCreatePinnedToCore(displayTask, "display", 4096, nullptr, 1, nullptr, 1);
  xTaskCreatePinnedToCore(serialTask,  "serial",  3072, nullptr, 1, nullptr, 1);
}

void loop() {
  vTaskDelete(nullptr);   // semua kerja dilakukan oleh task
}
