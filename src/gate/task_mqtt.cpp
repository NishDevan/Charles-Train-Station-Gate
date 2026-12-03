// Task MQTT (core 0): WiFi + broker. Satu task memiliki objek PubSubClient (tidak thread-safe).
//   publish  <prefix>/gate/log     JSON transaksi (dari gLogQ)
//   publish  <prefix>/gate/status  heartbeat tiap 10 s (retained "offline" via Last Will)
//   subscribe <prefix>/gate/cmd    {"token":"..","cmd":"open|close|mode","value":"IN|OUT"}
// Gate tetap bekerja penuh walau WiFi/broker mati (log menunggu di antrean, yang terlama dibuang).
#ifndef NO_MQTT   // env gate_bench mematikan WiFi + MQTT

#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include "gate_common.h"

#if __has_include("secrets.h")
#include "secrets.h"
#else
#error "Salin include/secrets.example.h menjadi include/secrets.h lalu isi nilainya."
#endif

namespace {

char topicLog[64], topicStatus[64], topicCmd[64];

void postCmd(CmdCode c) {
  Event e;
  memset(&e, 0, sizeof(e));
  e.type = EV_MQTT_CMD;
  e.flag = (uint8_t)c;
  xQueueSend(gGateQ, &e, 0);
}

// Callback PubSubClient (dipanggil dari mq.loop() di mqttTask).
void onMessage(char* /*topic*/, byte* payload, unsigned int len) {
  JsonDocument doc;
  if (deserializeJson(doc, payload, len)) return;                    // JSON rusak -> abaikan

  const char* token = doc["token"] | "";
  if (strcmp(token, CMD_TOKEN) != 0) {                               // token salah -> abaikan
    Serial.println("[MQTT] perintah ditolak: token salah");
    return;
  }
  const char* cmd = doc["cmd"] | "";
  if (!strcmp(cmd, "open"))       postCmd(CMD_OPEN);
  else if (!strcmp(cmd, "close")) postCmd(CMD_CLOSE);
  else if (!strcmp(cmd, "mode")) {
    const char* v = doc["value"] | "";
    if (!strcmp(v, "IN"))       postCmd(CMD_MODE_IN);
    else if (!strcmp(v, "OUT")) postCmd(CMD_MODE_OUT);
  }
}

void publishStatus(PubSubClient& mq) {
  GateSnapshot s;
  snapshotGet(s);
  char json[220];
  snprintf(json, sizeof(json),
           "{\"gate\":\"%s\",\"online\":true,\"state\":\"%s\",\"dir\":\"%s\","
           "\"presence\":%d,\"dist\":%u,\"heap\":%lu,\"up\":%lu}",
           GATE_ID, gateStateName(s.state), kraDirName(s.dir), s.presence ? 1 : 0,
           (unsigned)s.distCm, (unsigned long)ESP.getFreeHeap(), (unsigned long)(millis() / 1000));
  mq.publish(topicStatus, json, true);   // retained: pelanggan baru langsung tahu status terakhir
}

}  // namespace

void mqttTask(void*) {
  snprintf(topicLog,    sizeof(topicLog),    "%s/gate/log",    TOPIC_PREFIX);
  snprintf(topicStatus, sizeof(topicStatus), "%s/gate/status", TOPIC_PREFIX);
  snprintf(topicCmd,    sizeof(topicCmd),    "%s/gate/cmd",    TOPIC_PREFIX);

  WiFiClient net;
  PubSubClient mq(net);
  mq.setServer(MQTT_HOST, MQTT_PORT);
  mq.setCallback(onMessage);
  mq.setBufferSize(512);
  mq.setSocketTimeout(3);

  char clientId[40];
  snprintf(clientId, sizeof(clientId), "kra-gate-%08lX", (unsigned long)(ESP.getEfuseMac() & 0xFFFFFFFF));
  char lwt[80];
  snprintf(lwt, sizeof(lwt), "{\"gate\":\"%s\",\"online\":false}", GATE_ID);

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASS);

  uint32_t lastTry = 0, lastBeat = 0;
  for (;;) {
    if (WiFi.status() == WL_CONNECTED) {
      if (!mq.connected()) {
        if (millis() - lastTry > 3000) {
          lastTry = millis();
          if (mq.connect(clientId, nullptr, nullptr, topicStatus, 1, true, lwt)) {
            mq.subscribe(topicCmd);
            Serial.println("[MQTT] tersambung");
            publishStatus(mq);
          }
        }
      } else {
        mq.loop();
        LogMsg m;
        while (xQueueReceive(gLogQ, &m, 0) == pdTRUE) mq.publish(topicLog, m.json);
        if (millis() - lastBeat > 10000) {
          lastBeat = millis();
          publishStatus(mq);
        }
      }
    }
    vTaskDelay(pdMS_TO_TICKS(25));
  }
}

#endif  // NO_MQTT
