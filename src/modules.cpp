#include <esp_task_wdt.h>
#include "modules.h"
#include "config.h"
#include <WiFi.h>
#include <HTTPClient.h>
#include <Wire.h>
#include <GyverOLED.h>
#include <PairsFile.h>
#include <PubSubClient.h>

// Ссылки на глобальные объекты и переменные из main.cpp
extern GyverOLED<SSH1106_128x64> oled;
extern HTTPClient http;
extern PairsFile data;
extern PubSubClient mqttAlert;
extern GyverHub hub;

extern float tempBat;
extern float tempOut;
extern float humidity;
extern float pressureBar;
extern float tempPress;
extern int8_t rssi;
extern uint32_t heatTmr;
extern bool heatFlag;

//***********************************************************************************************
// Чтение датчика давления и температуры XDB401 по I2C
//***********************************************************************************************
void readXDB401() {
  static uint8_t xdbFailCount = 0;
  bool readSuccess = false;

  // 1. Проверяем регистр статуса 0x30 (если бит 3 == 0, измерение завершено)
  Wire.beginTransmission(XDB401_ADDR);
  Wire.write(0x30);
  if (Wire.endTransmission(false) == 0) {
    Wire.requestFrom((uint8_t)XDB401_ADDR, (uint8_t)1);
    if (Wire.available()) {
      uint8_t status = Wire.read();
      if ((status & 0x08) == 0) {
        Wire.beginTransmission(XDB401_ADDR);
        Wire.write(0x06);
        Wire.endTransmission(false);
        Wire.requestFrom((uint8_t)XDB401_ADDR, (uint8_t)5);

        if (Wire.available() == 5) {
          uint32_t x = Wire.read(); // 0x06
          uint32_t y = Wire.read(); // 0x07
          uint32_t z = Wire.read(); // 0x08
          uint32_t a = Wire.read(); // 0x09
          uint32_t b = Wire.read(); // 0x0A

          // Расчет давления (24-битное число со знаком)
          float fullscale = data.get("pressFullscale").toFloat();
          if (fullscale <= 0.1f) fullscale = 8.0f; // Защита от случайного нуля

          int32_t m = (x << 16) | (y << 8) | z;
          if (m >= 8388608L) {
            pressureBar = ((float)(m - 16777216L) / 8388608.0f) * fullscale;
          } else {
            pressureBar = ((float)m / 8388608.0f) * fullscale;
          }
          pressureBar += data.get("pressCorrection").toFloat();

          // Расчет температуры (16-битное число со знаком)
          int32_t n = (a << 8) | b;
          if (n >= 32768L) {
            tempPress = (float)(n - 65536L) / 256.0f;
          } else {
            tempPress = (float)n / 256.0f;
          }
          tempPress += data.get("tempPressCorrection").toFloat();

          readSuccess = true;
        }
      }
    }
  }

  // Защита от зависания старых показаний при потере связи с датчиком
  if (readSuccess) {
    xdbFailCount = 0;
  } else {
    if (xdbFailCount < 10) xdbFailCount++;
    if (xdbFailCount >= 5) pressureBar = -1.0f;
  }

  // 2. Запускаем следующее измерение (запись 0x0A в регистр 0x30)
  Wire.beginTransmission(XDB401_ADDR);
  Wire.write(0x30);
  Wire.write(0x0A);
  Wire.endTransmission();
}

//***********************************************************************************************
// Проверка уставок и отправка тревог в MAX через WQTT.RU
//***********************************************************************************************
void checkAlarms() {
  // 1. Не проверяем тревоги в первые 10 секунд после старта
  if (millis() < 10000) return;

  // 2. Если отслеживание тревог выключено вручную — выходим
  if (!data.get("alarmFlag").toBool()) return;

  float batBorder   = data.get("tempBatBorder").toFloat();
  float outBorder   = data.get("tempOutBorder").toFloat();
  float pressBorder = data.get("pressBatBorder").toFloat();

  String alertMsg = "";

  // Проверка температуры батареи (отсеиваем -127°C и +85°C)
  bool validBat = (!isnan(tempBat) && tempBat > -55.0f && tempBat < 125.0f && tempBat != 85.0f);
  if (validBat && tempBat < batBorder) {
    alertMsg += "⚠️ Низкая T батареи: " + String(tempBat, 1) + "°C (уставка " + String(batBorder, 1) + "°C)\n";
  }

  // Проверка температуры воздуха
  bool validOut = (!isnan(tempOut) && tempOut > -50.0f && tempOut < 100.0f);
  if (validOut && tempOut < outBorder) {
    alertMsg += "⚠️ Низкая T воздуха: " + String(tempOut, 1) + "°C (уставка " + String(outBorder, 1) + "°C)\n";
  }

  // Проверка давления воды (игнорируем стартовое или ошибочное -1.0)
  bool validPress = (!isnan(pressureBar) && pressureBar > -0.5f && pressureBar <= 6.0f);
  if (validPress && pressureBar < pressBorder) {
    alertMsg += "⚠️ Низкое давление: " + String(pressureBar, 2) + " bar (уставка " + String(pressBorder, 2) + " bar)\n";
  }

  // Отправляем сообщение в WQTT -> MAX при наличии тревог
  if (alertMsg.length() > 0) {
    if (!mqttAlert.connected()) {
      String clientId = "ESP32_Alert_" + String((uint32_t)ESP.getEfuseMac(), HEX);
      mqttAlert.connect(clientId.c_str(), MQTT_LOGIN, MQTT_PASS);
    }

    if (mqttAlert.connected()) {
      mqttAlert.publish(MQTT_ALERT_TOPIC, alertMsg.c_str());
      Serial.println("Отправлена тревога в MAX:\n" + alertMsg);
      logPrint("Тревога отправлена в MAX: " + alertMsg);
    }
  }
}

//***********************************************************************************************
// Билдер интерфейса GyverHub
//***********************************************************************************************
void build(gh::Builder& b) {
  bool isAdmin = (b.build.client.id == HUB_CLIENT_ID);

  if (isAdmin) {
    b.Menu("Контроль батареи;Настройки контроля");
  } else {
    b.Menu("Контроль батареи");
  }

  // ПУНКТ 0: "Контроль батареи" (доступен всем)
  b.show(b.menu() == 0);

  b.Title("Климат на балконе").fontSize(30).color(gh::Colors::Default);

  if (b.beginRow()) {
    b.Label_("TempOut", tempOut).label("Температура воздуха").color(gh::Colors::Red);
    b.Label_("Hum", humidity).label("Влажность").color(gh::Colors::Aqua);
    b.endRow();
  }

  if (b.beginRow()) {
    b.Label_("TempBat", tempBat).label("Температура батареи").color(gh::Colors::Red);
    b.Label_("Rssi", rssi).label("RSSI").color(gh::Colors::Aqua);
    b.endRow();
  }

  if (b.beginRow()) {
    b.Label_("Press", pressureBar).label("Давление (bar)").color(gh::Colors::Green);
    b.Label_("TempPress", tempPress).label("Температура датчика").color(gh::Colors::Orange);
    b.endRow();
  }

  bool alarmOn = data.get("alarmFlag").toBool();
  if (b.beginRow()) {
    b.Label_("AlarmState", alarmOn ? "Тревоги ON" : "Тревоги OFF")
      .label("Статус контроля")
      .color(alarmOn ? gh::Colors::Green : gh::Colors::Default);
    b.endRow();
  }

  // ПУНКТ 1: "Настройки контроля" (только для HUB_CLIENT_ID)
  b.show(isAdmin && (b.menu() == 1));

  b.Title("Настройки контроля").fontSize(26).color(gh::Colors::Default);

  if (b.beginRow()) {
    b.Spinner_("pressFullscale", &data).range(1.0, 15.0, 0.1).label("Макс. шкала P (bar)");
    b.Spinner_("pressCorrection", &data).range(-0.5, 0.5, 0.01).label("Сдвиг нуля P (bar)");
    b.endRow();
  }

  if (b.beginRow()) {
    b.Spinner_("tempPressCorrection", &data).range(-20.0, 20.0, 0.5).label("Поправка T датчика");
    b.Spinner_("humCorrection", &data).range(-10, 10, 1).label("Поправка влажности");
    b.endRow();
  }

  if (b.beginRow()) {
    b.Spinner_("tempBatBorder", &data).range(0, 50, 1).label("Уставка T батареи");
    b.Spinner_("tempOutBorder", &data).range(0, 25, 1).label("Уставка T воздуха");
    b.endRow();
  }

  if (b.beginRow()) {
    b.Spinner_("pressBatBorder", &data).range(0.0, 5.0, 0.1).label("Уставка давления");
    b.Switch_("alarmFlag", &data).label("Отслеживание тревог");
    b.endRow();
  }
}

//***********************************************************************************************
// Установка Wi-Fi соединения
//***********************************************************************************************
void initWiFi(bool showMsg) {
  //если showMsg=true, показываем на экране, что идёт попытка подключения
  if (showMsg) {
    oled.clear();
    oled.setScale(2);
    oled.setCursor(0, 2);
    oled.print("WiFi...");
    oled.update();
  }
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASS);
  Serial.print("Connecting to WiFi ..");

  uint32_t startAttempt = millis();
  // Ждём не более 10 секунд (10000 мс) и не забываем сбрасывать Watchdog!
  while (WiFi.status() != WL_CONNECTED && (millis() - startAttempt) < 10000) {
    esp_task_wdt_reset();
    Serial.print('.');
    delay(500);
  }

  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("\nWiFi OK, IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("\nWiFi не подключен, переход в автономный режим...");
  }
}

//***********************************************************************************************
// Вывод показаний на OLED-экран
//***********************************************************************************************
void showScreen() {
  oled.clear();
  oled.setScale(2);
  oled.setCursor(0, 0);
  oled.print("Tбат ");
  oled.print(tempBat, 1);

  oled.setCursor(0, 2);
  oled.print("Tout ");
  oled.print(tempOut, 1);
  oled.print(" ");

  #ifdef USE_SHT41
    float counterDown = (heat4xPeriod - (millis() - heatTmr)) / 1000;
    if (humidity > heat4xBorder) {
      oled.print(counterDown, 0);
    }
  #endif

  #ifdef USE_SHT31
    oled.print((heatFlag) ? " On" : " Off");
  #endif

  oled.setCursor(0, 4);
  oled.print("rH   ");
  oled.print(humidity, 1);

  oled.setCursor(0, 6);
  // Если Wi-Fi пропал — каждые 2 секунды чередуем давление и "WiFi OFF"
  if (WiFi.status() != WL_CONNECTED && ((millis() / 2000) % 2 == 0)) {
    oled.print("WiFi OFF");
  } else {
    oled.print("Давл ");
    oled.print(pressureBar, 2);
  }
  oled.update();
}

//***********************************************************************************************
// Отправка данных на open-monitoring.online
//***********************************************************************************************
void sendToOpenMon() {
  String buf;
  buf.reserve(200);
  buf += "http://open-monitoring.online/get?cid=3844&key=";
  buf += OPENMON_KEY;
  buf += "&p1=";
  buf += String(tempOut, 2);
  buf += "&p2=";
  buf += String(humidity, 1);
  buf += "&p3=";
  buf += String(tempBat, 2);
  buf += "&p4=";
  buf += rssi;
  buf += "&p5=";
  buf += String(pressureBar, 2);
  buf += "&p6=";
  buf += String(tempPress, 2);

  http.begin(buf.c_str());
  int httpCode = http.GET();
  if (httpCode > 0) {
    Serial.print("OpenMon ответ: ");
    Serial.println(http.getString());
    logPrint("OpenMon [" + String(pressureBar, 2) + " bar]: " + http.getString());
  }
  http.end();
}

//***********************************************************************************************
// Вывод логов в консоль GyberHub
//***********************************************************************************************
void logPrint(const String& msg) {
  Serial.println(msg);
  // Отправляем в консоль GyverHub, только если она сейчас открыта у клиента
  if (hub.focused()) {
    hub.sendCLI(msg);
  }
}
