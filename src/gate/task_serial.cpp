// Task serial (core 1): perintah lewat Serial Monitor (115200, kirim dengan Enter).
// Berguna saat uji bench (tanpa tombol, tanpa MQTT) maupun untuk debugging.
//   in      mode masuk          out     mode keluar        (hanya saat gate siaga/IDLE)
//   open    buka manual         close   tutup manual
//   p       (hanya NO_SENSOR) ada/tidak orang di gate, untuk uji "orang tanpa kartu"
//   help    tampilkan perintah
#include <ctype.h>
#include "gate_common.h"

namespace {

void postCmd(CmdCode c) {
  Event e;
  memset(&e, 0, sizeof(e));
  e.type = EV_MQTT_CMD;     // jalur yang sama dengan perintah petugas dari MQTT
  e.flag = (uint8_t)c;
  xQueueSend(gGateQ, &e, 0);
}

void help() {
  Serial.println("Perintah: in | out | open | close | p | help");
}

void handle(char* line, bool& manualPresence) {
  for (char* c = line; *c; c++) *c = (char)tolower((unsigned char)*c);
  if (!strcmp(line, "in"))         postCmd(CMD_MODE_IN);
  else if (!strcmp(line, "out"))   postCmd(CMD_MODE_OUT);
  else if (!strcmp(line, "open"))  postCmd(CMD_OPEN);
  else if (!strcmp(line, "close")) postCmd(CMD_CLOSE);
  else if (!strcmp(line, "help"))  help();
  else if (!strcmp(line, "p")) {
#ifdef NO_SENSOR
    manualPresence = !manualPresence;
    Event e;
    memset(&e, 0, sizeof(e));
    e.type = EV_PRESENCE;
    e.flag = manualPresence ? 1 : 0;
    xQueueSend(gGateQ, &e, 0);
    Serial.printf("[SERIAL] orang di gate: %s\n", manualPresence ? "ADA" : "TIDAK ADA");
#else
    (void)manualPresence;
    Serial.println("Sensor sungguhan aktif; perintah p hanya untuk mode NO_SENSOR.");
#endif
  }
  else if (line[0]) Serial.println("Perintah tidak dikenal. Ketik: help");
}

}  // namespace

void serialTask(void*) {
  char line[24];
  size_t n = 0;
  bool manualPresence = false;
  help();
  for (;;) {
    while (Serial.available()) {
      int c = Serial.read();
      if (c < 0 || c == '\r') continue;
      if (c == '\n') {
        line[n] = 0;
        n = 0;
        handle(line, manualPresence);
      } else if (n < sizeof(line) - 1) {
        line[n++] = (char)c;
      }
    }
    vTaskDelay(pdMS_TO_TICKS(30));
  }
}
