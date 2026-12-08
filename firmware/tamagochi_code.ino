#include <SPI.h>
#include <WiFi.h>
#include <PubSubClient.h>
#include <Adafruit_GFX.h>
#include <Adafruit_GC9A01A.h>
#include "secrets.h"

// ================= НАЛАШТУВАННЯ WI-FI ТА MQTT =================
// налаштування вайфай перенесено в secrets
const char* MQTT_BROKER = "broker.hivemq.com";
const int   MQTT_PORT   = 1883;

const char* TOPIC_WEATHER = "weather_tama_44/weather"; // Вхід: "sun,22" / "rain,12" / "snow,-3" / "clouds,8"
const char* TOPIC_CMD     = "weather_tama_44/cmd";     // Вхід: "feed" / "play" / "sleep"
const char* TOPIC_STATUS  = "weather_tama_44/status";  // Вихід: JSON зі станом

// ================= ПІНИ (ТВОЯ ПОТОЧНА ЗБІРКА) =================
#define TFT_SCLK        6
#define TFT_MOSI        4
#define TFT_DC          8
#define TFT_CS         10
#define TFT_RST        13

#define POT_SCROLL_PIN  1
#define POT_YESNO_PIN   2

// Інвертовано, щоб YES було зліва, а NO/CANCEL — справа
#define INVERT_YESNO    true

// Час утримання для підтвердження дії (500 мс — оптимальний стандарт UI)
#define HOLD_CONFIRM_MS 500

Adafruit_GC9A01A tft = Adafruit_GC9A01A(TFT_CS, TFT_DC, TFT_MOSI, TFT_SCLK, TFT_RST);
WiFiClient espClient;
PubSubClient mqtt(espClient);

// ================= СТАН ТАМАГОЧІ =================
int hunger = 80;
int happy  = 85;
int energy = 90;
bool isSleeping = false;

// Погода
String weatherType = "sun"; // "sun", "rain", "snow", "clouds"
int weatherTemp = 18;
String lastWeatherUpdate = "Default";

// Екрани: 0=Головний, 1=Статистика, 2=Детальна погода, 3=Налаштування
int currentScreen = 0;

// Нижнє меню на головному екрані (6 пунктів)
const int MENU_COUNT = 6;
const char* mainMenu[MENU_COUNT] = {
  "FEED",
  "SLEEP",
  "PLAY",
  "STATS",
  "WEATHER",
  "SETTINGS"
};
int menuIndex = 0;
int lastMenuIndex = -1;

// Налаштування
const int SETTINGS_COUNT = 3;
const char* settingsItems[SETTINGS_COUNT] = {
  "Test Weather",
  "Reset Stats",
  "Reconnect Net"
};
int settingsIndex = 0;
int lastSettingsIndex = -1;

// Стан потенціометра YES/NO та утримання (Hold-to-Confirm)
int holdZone = 1;            // 0=NO, 1=WAIT, 2=YES
unsigned long holdStartMs = 0;
bool holdTriggered = false;  // Блокує повторне спрацьовування до повернення в WAIT
int lastVisualLevel = 0;     // -10..0..+10 (плавний градієнт)
int lastHoldStep = -1;       // 0..12 (кроки заповнення кнопки)
float waitWavePhase = 0.0;

// Таймери
unsigned long lastStatTick = 0;
unsigned long lastBlinkTick = 0;
unsigned long lastWaveTick = 0;
unsigned long lastMqttTry = 0;
unsigned long lastStatusPub = 0;
unsigned long actionMsgUntil = 0;
String actionMsg = "";
bool eyesClosed = false;

// ================= ПРОТОТИПИ =================
void drawMainScreenFull();
void drawTopWeatherBar();
void drawTamagotchi(bool blinkOnly);
void drawBottomActionButton(int level, int holdStep, int activeZone);
void drawWaitWave(float phase, bool clearOnly);
void drawStatsScreen();
void drawWeatherDetailScreen();
void drawSettingsScreen(bool fullRedraw);
void executeYesAction();
void executeNoAction();
void doFeed();
void doPlay();
void doToggleSleep();
void publishStatus();
void drawSideIndicators();

// Плавне змішування двох кольорів RGB565 (t: 0..255)
uint16_t blendRGB565(uint16_t c1, uint16_t c2, uint8_t t) {
  uint8_t r1 = (c1 >> 11) & 0x1F, g1 = (c1 >> 5) & 0x3F, b1 = c1 & 0x1F;
  uint8_t r2 = (c2 >> 11) & 0x1F, g2 = (c2 >> 5) & 0x3F, b2 = c2 & 0x1F;
  uint8_t r = r1 + (((int)r2 - r1) * t) / 255;
  uint8_t g = g1 + (((int)g2 - g1) * t) / 255;
  uint8_t b = b1 + (((int)b2 - b1) * t) / 255;
  return (r << 11) | (g << 5) | b;
}

// ================= MQTT CALLBACK =================
void mqttCallback(char* topic, byte* payload, unsigned int length) {
  String msg = "";
  for (unsigned int i = 0; i < length; i++) msg += (char)payload[i];
  msg.trim();

  String t = String(topic);
  if (t == TOPIC_WEATHER) {
    int comma = msg.indexOf(',');
    if (comma > 0) {
      String prevType = weatherType;
      weatherType = msg.substring(0, comma);
      weatherType.toLowerCase();
      weatherTemp = msg.substring(comma + 1).toInt();
      lastWeatherUpdate = "MQTT Live";

      if (weatherType != prevType && (weatherType == "rain" || weatherType == "snow")) {
        happy = max(0, happy - 5);
      }
      if (currentScreen == 0) {
        drawTopWeatherBar();
        drawTamagotchi(false);
      } else if (currentScreen == 2) {
        drawWeatherDetailScreen();
      }
    }
  } else if (t == TOPIC_CMD) {
    msg.toLowerCase();
    if (msg == "feed") doFeed();
    else if (msg == "play") doPlay();
    else if (msg == "sleep") doToggleSleep();
  }
}

void setupWiFiAndMQTT() {
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  mqtt.setServer(MQTT_BROKER, MQTT_PORT);
  mqtt.setCallback(mqttCallback);
}

void handleNetwork() {
  if (WiFi.status() != WL_CONNECTED) return;

  if (!mqtt.connected() && millis() - lastMqttTry > 5000) {
    lastMqttTry = millis();
    String clientId = "ESP32S2-Tama-" + String(random(1000, 9999));
    if (mqtt.connect(clientId.c_str())) {
      mqtt.subscribe(TOPIC_WEATHER);
      mqtt.subscribe(TOPIC_CMD);
      publishStatus();
    }
  }
  mqtt.loop();

  if (mqtt.connected() && millis() - lastStatusPub > 15000) {
    lastStatusPub = millis();
    publishStatus();
  }
}

void publishStatus() {
  if (!mqtt.connected()) return;
  String payload = "{\"hunger\":" + String(hunger) +
                   ",\"happy\":" + String(happy) +
                   ",\"energy\":" + String(energy) +
                   ",\"sleeping\":" + String(isSleeping ? "true" : "false") +
                   ",\"weather\":\"" + weatherType + "\"}";
  mqtt.publish(TOPIC_STATUS, payload.c_str());
}

// ================= SETUP =================
void setup() {
  Serial.begin(115200);
  analogReadResolution(12);

  tft.begin();
  tft.setRotation(0);

  setupWiFiAndMQTT();
  drawMainScreenFull();
}

// ================= LOOP =================
void loop() {
  handleNetwork();

  int rawScroll = analogRead(POT_SCROLL_PIN);
  int rawYesNo  = analogRead(POT_YESNO_PIN);
  if (INVERT_YESNO) rawYesNo = 4095 - rawYesNo;

  // Визначення зони:
  // Вліво (<1250) -> 2 (YES)
  // Центр (1650..2450) -> 1 (WAIT)
  // Вправо (>2850) -> 0 (NO / CANCEL)
  int currentZone = 1;
  if (rawYesNo < 1250) currentZone = 2;
  else if (rawYesNo > 2850) currentZone = 0;

  // Якщо повернулися в центр (WAIT) — скидаємо блокування
  if (rawYesNo > 1650 && rawYesNo < 2450) {
    holdTriggered = false;
  }

  // Плавний рівень для градієнта (поки не почався відлік)
  int visualLevel = 0;
  if (rawYesNo < 1650) {
    visualLevel = map(constrain(rawYesNo, 1250, 1650), 1650, 1250, 0, 10);
  } else if (rawYesNo > 2450) {
    visualLevel = -map(constrain(rawYesNo, 2450, 2850), 2450, 2850, 0, 10);
  }

  // Логіка відліку при утриманні в YES або NO
  if (currentZone != 1 && !holdTriggered) {
    if (holdZone != currentZone) {
      // Щойно зайшли в зону YES або NO — старт таймера
      holdZone = currentZone;
      holdStartMs = millis();
      lastHoldStep = -1;
    }

    unsigned long elapsed = millis() - holdStartMs;
    int holdStep = constrain(map(elapsed, 0, HOLD_CONFIRM_MS, 0, 12), 0, 12);

    if (holdStep != lastHoldStep) {
      lastHoldStep = holdStep;
      drawBottomActionButton(visualLevel, holdStep, currentZone);
    }

    if (elapsed >= HOLD_CONFIRM_MS) {
      holdTriggered = true;
      if (currentZone == 2) executeYesAction();
      else if (currentZone == 0) executeNoAction();
    }
  } else {
    // Ми в зоні градієнта або WAIT (або дія вже виконалась)
    if (holdZone != 1) {
      holdZone = 1;
      lastHoldStep = -1;
      drawBottomActionButton(visualLevel, -1, 1);
    } else if (visualLevel != lastVisualLevel) {
      lastVisualLevel = visualLevel;
      drawBottomActionButton(visualLevel, -1, 1);
    }

    // Повільна анімація хвильки, коли потенціометр у центрі (WAIT)
    if (visualLevel == 0 && millis() - lastWaveTick > 90) {
      lastWaveTick = millis();
      waitWavePhase += 0.35;
      if (waitWavePhase > 6.283) waitWavePhase -= 6.283;
      drawWaitWave(waitWavePhase, false);
    }
  }

  // Обробка скролу (перший потенціометр)
  if (currentScreen == 0) {
    menuIndex = constrain(map(rawScroll, 0, 4095, 0, MENU_COUNT - 1), 0, MENU_COUNT - 1);
    if (menuIndex != lastMenuIndex) {
      lastMenuIndex = menuIndex;
      drawBottomActionButton(lastVisualLevel, (holdZone != 1 && !holdTriggered) ? lastHoldStep : -1, holdZone);
    }
  } else if (currentScreen == 3) {
    settingsIndex = constrain(map(rawScroll, 0, 4095, 0, SETTINGS_COUNT - 1), 0, SETTINGS_COUNT - 1);
    if (settingsIndex != lastSettingsIndex) {
      lastSettingsIndex = settingsIndex;
      drawSettingsScreen(false);
    }
  }

  // Пасивна зміна статів кожні 30 секунд
  if (millis() - lastStatTick > 30000) {
    lastStatTick = millis();
    if (isSleeping) {
      energy = min(100, energy + 8);
      hunger = max(0, hunger - 2);
    } else {
      hunger = max(0, hunger - 3);
      energy = max(0, energy - 2);
      int happyDrop = (weatherType == "rain" || weatherType == "snow") ? 4 : 2;
      happy = max(0, happy - happyDrop);
    }
    if (currentScreen == 0) {
      drawTamagotchi(false);
      drawSideIndicators();
    } else if (currentScreen == 1) {
      drawStatsScreen();
    }
  }

  // Моргання на головному екрані
  if (currentScreen == 0 && !isSleeping && millis() - lastBlinkTick > 3500) {
    lastBlinkTick = millis();
    eyesClosed = true;
    drawTamagotchi(true);
    delay(140);
    eyesClosed = false;
    drawTamagotchi(true);
  }

  // Прибираємо тимчасовий напис дії
  if (actionMsg != "" && millis() > actionMsgUntil) {
    actionMsg = "";
    if (currentScreen == 0) drawTamagotchi(false);
  }

  delay(20);
}

// ================= ВИКОНАННЯ КОМАНД YES / NO =================
void executeYesAction() {
  if (currentScreen == 0) {
    if (menuIndex == 0) doFeed();
    else if (menuIndex == 1) doToggleSleep();
    else if (menuIndex == 2) doPlay();
    else if (menuIndex == 3) { currentScreen = 1; drawStatsScreen(); }
    else if (menuIndex == 4) { currentScreen = 2; drawWeatherDetailScreen(); }
    else if (menuIndex == 5) { currentScreen = 3; lastSettingsIndex = -1; drawSettingsScreen(true); }
  } else if (currentScreen == 3) {
    if (settingsIndex == 0) {
      if (weatherType == "sun")       { weatherType = "rain";   weatherTemp = 9; }
      else if (weatherType == "rain") { weatherType = "snow";   weatherTemp = -4; }
      else if (weatherType == "snow") { weatherType = "clouds"; weatherTemp = 12; }
      else                            { weatherType = "sun";    weatherTemp = 23; }
      lastWeatherUpdate = "Manual Test";
      currentScreen = 0;
      drawMainScreenFull();
    } else if (settingsIndex == 1) {
      hunger = 100; happy = 100; energy = 100; isSleeping = false;
      publishStatus();
      currentScreen = 0;
      drawMainScreenFull();
    } else if (settingsIndex == 2) {
      WiFi.disconnect();
      WiFi.begin(WIFI_SSID, WIFI_PASS);
      currentScreen = 0;
      drawMainScreenFull();
    }
  }
}

void executeNoAction() {
  if (currentScreen != 0) {
    currentScreen = 0;
    lastMenuIndex = -1;
    drawMainScreenFull();
  }
}

// ================= ДІЇ ТАМАГОЧІ =================
void showActionFeedback(String text) {
  actionMsg = text;
  actionMsgUntil = millis() + 1800;
  if (currentScreen == 0) {
  drawTamagotchi(false);
  drawSideIndicators();
}
}

void doFeed() {
  isSleeping = false;
  hunger = min(100, hunger + 20);
  happy  = min(100, happy + 5);
  publishStatus();
  showActionFeedback("YUMMY! +20");
}

void doPlay() {
  if (energy < 15) {
    showActionFeedback("TOO TIRED!");
    return;
  }
  isSleeping = false;
  happy  = min(100, happy + 20);
  energy = max(0, energy - 15);
  hunger = max(0, hunger - 5);
  publishStatus();
  showActionFeedback("FUN! +20");
}

void doToggleSleep() {
  isSleeping = !isSleeping;
  publishStatus();
  showActionFeedback(isSleeping ? "ZZZ..." : "AWAKE!");
}

// ================= ПОВІЛЬНА ХВИЛЬКА WAIT =================
void drawWaitWave(float phase, bool clearOnly) {
  tft.fillRect(86, 220, 68, 9, GC9A01A_BLACK);
  if (clearOnly) return;

  int prevX = 88;
  int prevY = 224 + (int)(sin(phase) * 3.0);
  for (int x = 92; x <= 152; x += 4) {
    float angle = phase + (x - 88) * 0.14;
    int y = 224 + (int)(sin(angle) * 3.0);
    tft.drawLine(prevX, prevY, x, y, GC9A01A_CYAN);
    prevX = x;
    prevY = y;
  }
}

// ================= НИЖНЯ КНОПКА: ГРАДІЄНТ + ЗАПОВНЕННЯ ВІДЛІКУ =================
void drawBottomActionButton(int level, int holdStep, int activeZone) {
  uint16_t baseBg = 0x10A4; // Темно-синій
  uint16_t borderColor = GC9A01A_CYAN;
  uint16_t textColor = GC9A01A_WHITE;
  String label = "";

  if (currentScreen == 0) {
    label = "< " + String(mainMenu[menuIndex]) + " >";
  } else if (currentScreen == 3) {
    label = "YES / NO";
  } else {
    label = "WAIT / BACK";
  }

  if (holdStep >= 0 && activeZone != 1) {
    // РЕЖИМ ВІДЛІКУ: плавне заповнення кнопки відповідним кольором
    drawWaitWave(0, true);
    int fillW = map(holdStep, 0, 12, 0, 144);

    if (activeZone == 2) {
      // YES (Зліва -> заповнення зеленим зліва направо)
      tft.fillRoundRect(46, 189, 148, 28, 8, 0x0240); // Темно-зелений фон
      if (fillW > 4) {
        tft.fillRoundRect(48, 191, fillW, 24, 6, GC9A01A_GREEN);
      }
      borderColor = GC9A01A_GREEN;
      textColor = (holdStep >= 6) ? GC9A01A_BLACK : GC9A01A_WHITE;
      label = (currentScreen == 0) ? "YES: " + String(mainMenu[menuIndex]) : "YES >>";
    } else {
      // NO / CANCEL (Справа -> заповнення червоним справа наліво)
      tft.fillRoundRect(46, 189, 148, 28, 8, 0x4000); // Темно-червоний фон
      if (fillW > 4) {
        tft.fillRoundRect(48 + (144 - fillW), 191, fillW, 24, 6, GC9A01A_RED);
      }
      borderColor = GC9A01A_RED;
      textColor = GC9A01A_WHITE;
      label = (currentScreen == 0) ? "CANCEL" : "<< BACK";
    }
    tft.drawRoundRect(46, 189, 148, 28, 8, borderColor);
  } else {
    // ЗВИЧАЙНИЙ РЕЖИМ: плавний градієнт або WAIT
    uint16_t bgColor = baseBg;

    if (level > 0) {
      uint8_t t = map(level, 0, 10, 0, 190);
      bgColor = blendRGB565(baseBg, GC9A01A_GREEN, t);
      borderColor = GC9A01A_GREEN;
      drawWaitWave(0, true);
    } else if (level < 0) {
      uint8_t t = map(-level, 0, 10, 0, 190);
      bgColor = blendRGB565(baseBg, GC9A01A_RED, t);
      borderColor = GC9A01A_RED;
      drawWaitWave(0, true);
    } else {
      drawWaitWave(waitWavePhase, false);
    }

    tft.fillRoundRect(46, 189, 148, 28, 8, bgColor);
    tft.drawRoundRect(46, 189, 148, 28, 8, borderColor);
  }

  int textX = 120 - (label.length() * 6);
  tft.setTextSize(2);
  tft.setTextColor(textColor);
  tft.setCursor(textX, 196);
  tft.print(label);
}

// ================= БОКОВІ ДУГИ-ІНДИКАТОРИ (СИТІСТЬ ТА ЕНЕРГІЯ) =================
void drawArcBar(int startDeg, int endDeg, int val, uint16_t activeColor) {
  int r = 110;
  int totalSpan = abs(endDeg - startDeg);
  int activeSpan = map(constrain(val, 0, 100), 0, 100, 0, totalSpan);
  int dir = (endDeg > startDeg) ? 1 : -1;

  for (int i = 0; i <= totalSpan; i += 2) {
    float rad = (startDeg + i * dir) * 3.14159 / 180.0;
    int x = 120 + (int)(cos(rad) * r);
    int y = 120 + (int)(sin(rad) * r);
    uint16_t col = (i <= activeSpan) ? activeColor : 0x2104; // Сірий фон для порожньої частини
    tft.fillCircle(x, y, 2, col);
  }
}

void drawSideIndicators() {
  // --- ЗЛІВА: Ситість (Hunger) ---
  // Міні-яблучко (емблема їжі)
  tft.fillCircle(28, 65, 5, GC9A01A_ORANGE);
  tft.fillRect(28, 58, 3, 2, GC9A01A_GREEN);
  // Дуга знизу вгору (155° -> 200°)
  uint16_t hungerCol = (hunger < 30) ? GC9A01A_RED : GC9A01A_ORANGE;
  drawArcBar(155, 200, hunger, hungerCol);

  // --- СПРАВА: Енергія (Energy) ---
  // Міні-блискавка (емблема енергії)
  tft.fillTriangle(213, 57, 208, 64, 212, 64, GC9A01A_YELLOW);
  tft.fillTriangle(211, 63, 216, 63, 211, 71, GC9A01A_YELLOW);
  // Дуга знизу вгору (25° -> -20°)
  uint16_t energyCol = (energy < 30) ? GC9A01A_RED : GC9A01A_YELLOW;
  drawArcBar(25, -20, energy, energyCol);
}

// ================= МАЛЮВАННЯ: ГОЛОВНИЙ ЕКРАН =================
void drawMainScreenFull() {
  tft.fillScreen(GC9A01A_BLACK);
  tft.drawCircle(120, 120, 119, 0x2104);
  drawTopWeatherBar();
  drawSideIndicators();
  drawTamagotchi(false);
  tft.drawFastHLine(45, 184, 150, 0x2104);
  drawBottomActionButton(lastVisualLevel, -1, 1);
}

void drawWeatherIconSmall(int cx, int cy) {
  if (weatherType == "sun") {
    tft.fillCircle(cx, cy, 7, GC9A01A_YELLOW);
    for (int a = 0; a < 360; a += 45) {
      float rad = a * 3.14159 / 180.0;
      tft.drawLine(cx + cos(rad) * 9, cy + sin(rad) * 9, cx + cos(rad) * 12, cy + sin(rad) * 12, GC9A01A_YELLOW);
    }
  } else if (weatherType == "rain") {
    tft.fillCircle(cx - 4, cy - 2, 6, 0xBDF7);
    tft.fillCircle(cx + 4, cy - 2, 6, 0xBDF7);
    tft.fillCircle(cx, cy - 6, 6, 0xBDF7);
    tft.drawLine(cx - 4, cy + 6, cx - 6, cy + 11, GC9A01A_CYAN);
    tft.drawLine(cx + 2, cy + 6, cx,     cy + 11, GC9A01A_CYAN);
  } else if (weatherType == "snow") {
    tft.drawLine(cx - 8, cy, cx + 8, cy, GC9A01A_WHITE);
    tft.drawLine(cx, cy - 8, cx, cy + 8, GC9A01A_WHITE);
    tft.drawLine(cx - 6, cy - 6, cx + 6, cy + 6, GC9A01A_CYAN);
    tft.drawLine(cx - 6, cy + 6, cx + 6, cy - 6, GC9A01A_CYAN);
  } else {
    tft.fillCircle(cx - 5, cy, 6, 0xC618);
    tft.fillCircle(cx + 4, cy, 6, 0xC618);
    tft.fillCircle(cx, cy - 4, 7, 0xC618);
  }
}

void drawTopWeatherBar() {
  tft.fillRect(55, 12, 130, 32, GC9A01A_BLACK);
  drawWeatherIconSmall(84, 28);

  tft.setTextSize(2);
  tft.setTextColor(GC9A01A_WHITE);
  tft.setCursor(105, 21);
  if (weatherTemp > 0) tft.print("+");
  tft.print(weatherTemp);
  tft.print("C");

  uint16_t netColor = mqtt.connected() ? GC9A01A_GREEN : 0x4208;
  tft.fillCircle(168, 28, 3, netColor);

  tft.drawFastHLine(45, 45, 150, 0x2104);
}

void drawTamagotchi(bool blinkOnly) {
  int cx = 120;
  int cy = 115;

  uint16_t bodyColor = GC9A01A_GREEN;
  if (isSleeping) bodyColor = 0x3A59;
  else if (hunger < 30 || happy < 30) bodyColor = GC9A01A_ORANGE;
  else if (weatherType == "snow") bodyColor = GC9A01A_CYAN;

  if (!blinkOnly) {
    tft.fillRect(38, 48, 164, 134, GC9A01A_BLACK);

    tft.fillCircle(cx - 32, cy - 38, 12, bodyColor);
    tft.fillCircle(cx + 32, cy - 38, 12, bodyColor);

    tft.fillCircle(cx, cy, 48, bodyColor);
    tft.fillCircle(cx, cy + 6, 40, bodyColor);

    tft.fillCircle(cx - 26, cy + 6, 6, 0xF810);
    tft.fillCircle(cx + 26, cy + 6, 6, 0xF810);

    if (isSleeping) {
      tft.drawCircle(cx, cy + 16, 5, GC9A01A_BLACK);
      tft.setTextColor(GC9A01A_CYAN);
      tft.setTextSize(2);
      tft.setCursor(cx + 44, cy - 42);
      tft.print("Zzz");
    } else if (happy >= 50 && hunger >= 40) {
      tft.fillCircle(cx, cy + 12, 10, GC9A01A_BLACK);
      tft.fillRect(cx - 12, cy + 1, 24, 12, bodyColor);
    } else {
      tft.drawFastHLine(cx - 10, cy + 18, 20, GC9A01A_BLACK);
      tft.drawFastHLine(cx - 10, cy + 19, 20, GC9A01A_BLACK);
    }

    if (actionMsg != "") {
      tft.fillRoundRect(55, 160, 130, 20, 6, GC9A01A_WHITE);
      tft.setTextColor(GC9A01A_BLACK);
      tft.setTextSize(1);
      tft.setCursor(78, 166);
      tft.print(actionMsg);
    }
  }

  tft.fillRect(cx - 28, cy - 18, 56, 18, bodyColor);
  if (isSleeping || eyesClosed) {
    tft.drawFastHLine(cx - 24, cy - 8, 14, GC9A01A_BLACK);
    tft.drawFastHLine(cx - 24, cy - 7, 14, GC9A01A_BLACK);
    tft.drawFastHLine(cx + 10, cy - 8, 14, GC9A01A_BLACK);
    tft.drawFastHLine(cx + 10, cy - 7, 14, GC9A01A_BLACK);
  } else {
    tft.fillCircle(cx - 17, cy - 10, 7, GC9A01A_BLACK);
    tft.fillCircle(cx + 17, cy - 10, 7, GC9A01A_BLACK);
    tft.fillCircle(cx - 15, cy - 12, 2, GC9A01A_WHITE);
    tft.fillCircle(cx + 19, cy - 12, 2, GC9A01A_WHITE);
  }
}

// ================= ПІДЕКРАН 1: СТАТИСТИКА =================
void drawStatBar(int y, const char* name, int val, uint16_t color) {
  tft.setTextSize(1);
  tft.setTextColor(GC9A01A_WHITE);
  tft.setCursor(45, y);
  tft.print(name);
  tft.setCursor(165, y);
  tft.print(val);
  tft.print("%");

  tft.drawRoundRect(45, y + 12, 150, 14, 4, 0x7BEF);
  int w = map(constrain(val, 0, 100), 0, 100, 0, 146);
  if (w > 0) tft.fillRoundRect(47, y + 14, w, 10, 3, color);
}

void drawStatsScreen() {
  tft.fillScreen(GC9A01A_BLACK);
  tft.drawCircle(120, 120, 118, GC9A01A_CYAN);

  tft.setTextSize(2);
  tft.setTextColor(GC9A01A_CYAN);
  tft.setCursor(85, 24);
  tft.print("STATS");

  drawStatBar(58,  "HUNGER", hunger, GC9A01A_ORANGE);
  drawStatBar(98,  "HAPPY",  happy,  GC9A01A_GREEN);
  drawStatBar(138, "ENERGY", energy, GC9A01A_YELLOW);

  drawBottomActionButton(lastVisualLevel, -1, 1);
}

// ================= ПІДЕКРАН 2: ДЕТАЛЬНА ПОГОДА =================
void drawWeatherDetailScreen() {
  tft.fillScreen(GC9A01A_BLACK);
  tft.drawCircle(120, 120, 118, GC9A01A_YELLOW);

  tft.setTextSize(2);
  tft.setTextColor(GC9A01A_YELLOW);
  tft.setCursor(74, 24);
  tft.print("WEATHER");

  drawWeatherIconSmall(120, 70);

  tft.setTextSize(3);
  tft.setTextColor(GC9A01A_WHITE);
  tft.setCursor(82, 95);
  if (weatherTemp > 0) tft.print("+");
  tft.print(weatherTemp);
  tft.print("C");

  tft.setTextSize(2);
  tft.setTextColor(GC9A01A_CYAN);
  String cond = weatherType;
  cond.toUpperCase();
  tft.setCursor(120 - cond.length() * 6, 130);
  tft.print(cond);

  tft.setTextSize(1);
  tft.setTextColor(0x7BEF);
  tft.setCursor(62, 160);
  tft.print("Src: " + lastWeatherUpdate);

  drawBottomActionButton(lastVisualLevel, -1, 1);
}

// ================= ПІДЕКРАН 3: НАЛАШТУВАННЯ =================
void drawSettingsScreen(bool fullRedraw) {
  if (fullRedraw) {
    tft.fillScreen(GC9A01A_BLACK);
    tft.drawCircle(120, 120, 118, GC9A01A_MAGENTA);

    tft.setTextSize(2);
    tft.setTextColor(GC9A01A_MAGENTA);
    tft.setCursor(68, 24);
    tft.print("SETTINGS");

    tft.setTextSize(1);
    tft.setTextColor(0x7BEF);
    tft.setCursor(48, 164);
    tft.print("WiFi: ");
    tft.print(WiFi.status() == WL_CONNECTED ? "OK" : "OFF");
    tft.print(" | MQTT: ");
    tft.print(mqtt.connected() ? "OK" : "OFF");

    drawBottomActionButton(lastVisualLevel, -1, 1);
  }

  tft.fillRect(30, 56, 180, 96, GC9A01A_BLACK);
  for (int i = 0; i < SETTINGS_COUNT; i++) {
    int y = 62 + i * 30;
    if (i == settingsIndex) {
      tft.fillRoundRect(34, y - 4, 172, 24, 6, GC9A01A_MAGENTA);
      tft.setTextColor(GC9A01A_WHITE);
    } else {
      tft.setTextColor(0xBDF7);
    }
    tft.setTextSize(2);
    tft.setCursor(44, y);
    tft.print(settingsItems[i]);
  }
}