// Task display (core 1): LCD I2C 20x4 (default; LCD 16x2 tetap bisa: ubah LCD_COLS/LCD_ROWS), OLED SSD1306 (-DUSE_OLED),
// atau tanpa layar (-DNO_DISPLAY: teks dicetak ke Serial sebagai "[DISPLAY] baris1 | baris2 | baris3 | baris4").
// Membaca salinan status gate (gSnap) dan hanya menulis saat teks berubah.
// Bus I2C dilindungi gI2cMutex.
#include "gate_common.h"

#ifdef NO_DISPLAY
  // tidak ada library layar
#elif defined(USE_OLED)
  #include <Wire.h>
  #include <Adafruit_GFX.h>
  #include <Adafruit_SSD1306.h>
  static Adafruit_SSD1306 oled(128, 64, &Wire, -1);
#else
  #include <Wire.h>
  #include <LiquidCrystal_I2C.h>
  static LiquidCrystal_I2C lcd(LCD_ADDR, LCD_COLS, LCD_ROWS);
#endif

namespace {

const char* denyText(KraResult r) {
  switch (r) {
    case KRA_DENIED_SALDO_MIN:      return "Saldo kurang";
    case KRA_DENIED_ALREADY_INSIDE: return "Belum tap OUT";
    case KRA_DENIED_NOT_ENTERED:    return "Belum tap IN";
    case KRA_DENIED_UNKNOWN_TAG:    return "Kartu asing";
    case KRA_DENIED_NO_DEVICE:      return "Tdk ada kartu";
    case KRA_DENIED_BAD_RECORD:     return "Kartu invalid";
    case KRA_DENIED_ROLLBACK:       return "Data kartu lama";
    case KRA_ERR_CONNECT:           return "Gagal baca kartu";
    case KRA_ERR_WRITE:             return "Gagal tulis";
    default:                        return "Ditolak";
  }
}

constexpr int NLINES = 4;       // baris yang disusun (LCD 16x2 hanya menampilkan baris 1-2)
constexpr int LINE_CAP = 21;    // 20 karakter + NUL

// Susun empat baris teks (maks. 20 karakter) dari status gate.
void buildLines(const GateSnapshot& s, char L[NLINES][LINE_CAP]) {
  const char* dirTxt = (s.dir == KRA_DIR_IN) ? "GATE MASUK" : "GATE KELUAR";
  for (int i = 0; i < NLINES; i++) L[i][0] = '\0';
  snprintf(L[0], LINE_CAP, "KRA-GATE %s", GATE_ID);
  switch (s.state) {
    case GS_IDLE:
      snprintf(L[1], LINE_CAP, "%s", dirTxt);
      snprintf(L[2], LINE_CAP, "Dekatkan kartu");
      snprintf(L[3], LINE_CAP, "Tarif Rp%lu", (unsigned long)FARE);
      break;
    case GS_TRANSACTING:
      snprintf(L[1], LINE_CAP, "Memproses...");
      snprintf(L[2], LINE_CAP, "Kartu %s", s.lastTag);
      snprintf(L[3], LINE_CAP, "Jangan jauhkan kartu");
      break;
    case GS_DENIED:
      snprintf(L[1], LINE_CAP, "DITOLAK");
      snprintf(L[2], LINE_CAP, "%s", denyText(s.lastResult));
      snprintf(L[3], LINE_CAP, "Kartu %s", s.lastTag);
      break;
    default:  // GS_OPEN_*
      if (s.lastResult == KRA_MANUAL_OPEN) {
        snprintf(L[1], LINE_CAP, "GATE DIBUKA");
        snprintf(L[2], LINE_CAP, "Oleh petugas");
      } else {
        snprintf(L[1], LINE_CAP, "SILAKAN LEWAT");
        snprintf(L[2], LINE_CAP, "Kartu %s", s.lastTag);
        if (s.dir == KRA_DIR_IN) {
          snprintf(L[3], LINE_CAP, "Saldo Rp%lu", (unsigned long)s.balAfter);
        } else {
          char tmp[48];                                   // dipotong rapi ke 20 kolom LCD
          snprintf(tmp, sizeof(tmp), "-%lu sisa %lu", (unsigned long)(s.balBefore - s.balAfter),
                   (unsigned long)s.balAfter);
          snprintf(L[3], LINE_CAP, "%.20s", tmp);
        }
      }
      break;
  }
}

void render(const char L[NLINES][LINE_CAP]) {
#ifdef NO_DISPLAY
  Serial.printf("[DISPLAY] %s | %s | %s | %s\n", L[0], L[1], L[2], L[3]);
#else
  xSemaphoreTake(gI2cMutex, portMAX_DELAY);
#ifdef USE_OLED
  oled.clearDisplay();
  oled.setTextColor(SSD1306_WHITE);
  oled.setTextSize(2);
  oled.setCursor(0, 0);
  oled.print(L[1]);       // OLED 128x64: dua baris besar (judul + status)
  oled.setCursor(0, 32);
  oled.print(L[2]);
  oled.display();
#else
  char row[LINE_CAP];
  for (int i = 0; i < LCD_ROWS && i < NLINES; i++) {
    snprintf(row, sizeof(row), "%-20s", L[i]);            // pad spasi: menimpa sisa teks lama
    row[LCD_COLS] = '\0';
    lcd.setCursor(0, i);
    lcd.print(row);
  }
#endif
  xSemaphoreGive(gI2cMutex);
#endif  // NO_DISPLAY
}

}  // namespace

void displayTask(void*) {
#ifndef NO_DISPLAY
  xSemaphoreTake(gI2cMutex, portMAX_DELAY);
  Wire.begin(PIN_SDA, PIN_SCL);
#ifdef USE_OLED
  bool ok = oled.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR);
  if (!ok) Serial.println("OLED tidak ditemukan (cek wiring / alamat I2C)");
#else
  lcd.init();
  lcd.backlight();
#endif
  xSemaphoreGive(gI2cMutex);
#else
  Serial.println("[BENCH] LCD/OLED NONAKTIF (NO_DISPLAY): teks display dicetak ke Serial");
#endif

  {
    char boot[NLINES][LINE_CAP] = {"KRA-GATE", "Kode Redeem", "Auditore Gate", "Memulai..."};
    render(boot);
  }
  vTaskDelay(pdMS_TO_TICKS(1200));

  char prev[NLINES][LINE_CAP] = {"", "", "", ""};
  for (;;) {
    GateSnapshot s;
    snapshotGet(s);
    char cur[NLINES][LINE_CAP];
    buildLines(s, cur);
    bool changed = false;
    for (int i = 0; i < NLINES; i++) if (strcmp(cur[i], prev[i]) != 0) changed = true;
    if (changed) {
      render(cur);
      for (int i = 0; i < NLINES; i++) strcpy(prev[i], cur[i]);
    }
    vTaskDelay(pdMS_TO_TICKS(150));
  }
}
