#include <Arduino.h>
#include <esp_task_wdt.h>
#include "config.h"
#include "modules.h"

#include <WiFi.h>
#include <ArduinoOTA.h>
#include <HTTPClient.h>
#include <Wire.h>
#include <GyverOLED.h>
#include <GyverDS18.h>
#include <TimerMs.h>
#include <GyverHub.h>
#include <LittleFS.h>
#include <PairsFile.h>
#include <PubSubClient.h>

#ifdef USE_SHT31
  #include <SensirionI2cSht3x.h>
  SensirionI2cSht3x sht3x;
#endif

#ifdef USE_SHT41
  #include <SensirionI2cSht4x.h>
  SensirionI2cSht4x sht4x;
#endif

//***********************************************************************************************
// Объекты библиотек
//***********************************************************************************************
GyverOLED<SSH1106_128x64> oled;
GyverDS18Single dsTemp(dsPin);
HTTPClient http;
WiFiClient client;
PubSubClient mqttAlert(client);

TimerMs oledTmr(oledInvertPeriod, 1, 0);
TimerMs heat4xTmr(heat4xPeriod, 1, 0);
TimerMs checkWifiTmr(checkWifiPeriod, 1, 0);
TimerMs sensorReadTmr(sensorReadPeriod, 1, 0);

GyverHub hub;
PairsFile data(&LittleFS, "/data.dat", 3000);

//***********************************************************************************************
// Переменные (безопасные стартовые значения до первого опроса датчиков)
//***********************************************************************************************

float tempBat = 25.0f;
float tempOut = 20.0f;
float humidity = 50.0f;
float pressureBar = -1.0f;
float tempPress = 20.0f;
float tempHumidity = 50.0f;
int8_t rssi = 0;

uint32_t heatTmr = 0;
uint32_t openMonTmr = 0;
uint32_t alarmTmr = 0;
bool heatFlag = 0;
bool oledFlag = 0;

//***********************************************************************************************
// SETUP
//***********************************************************************************************
void setup() {
  // Настройка сторожевого таймера на 30 секунд с перезагрузкой при зависании
  esp_task_wdt_init(30, true);
  esp_task_wdt_add(NULL); // Подключаем текущую задачу (loop) к наблюдению WDT

  pinMode(dsPin, INPUT);
  Serial.begin(115200);
  delay(500);

  if (!LittleFS.begin(true)) {
    Serial.println("Ошибка монтирования LittleFS!");
  }

  data.begin();
  if (data.get("tempBatBorder").toString() == "") data.set("tempBatBorder", 30);
  if (data.get("tempOutBorder").toString() == "") data.set("tempOutBorder", 15);
  if (data.get("pressBatBorder").toString() == "") data.set("pressBatBorder", 1.0f);
  if (data.get("humCorrection").toString() == "") data.set("humCorrection", 0);
  if (data.get("pressCorrection").toString() == "") data.set("pressCorrection", 0.0f);
  if (data.get("pressFullscale").toString() == "") data.set("pressFullscale", 8.0f);
  if (data.get("tempPressCorrection").toString() == "") data.set("tempPressCorrection", 0.0f);
  if (data.get("alarmFlag").toString() == "") data.set("alarmFlag", 0);

  Wire.begin();

  #ifdef USE_SHT31
  sht3x.begin(Wire, SHT31_I2C_ADDR_44);
  sht3x.disableHeater();
  #endif

  #ifdef USE_SHT41
  sht4x.begin(Wire, SHT41_I2C_ADDR_44);
  #endif

  dsTemp.setParasite(0);
  dsTemp.setResolution(12);
  dsTemp.requestTemp();

  readXDB401(); // Первый запуск замера давления

  oled.init();
  oled.setContrast(10);
  oled.textMode(BUF_REPLACE);
  oled.invertDisplay(oledFlag);
  oled.flipH(true);
  oled.flipV(true);

  initWiFi(true);

  // Настройка беспроводной прошивки (OTA) из VS Code
  ArduinoOTA.setHostname("esp32-balcony"); // Сетевое имя платы в сети
  ArduinoOTA.setPassword(OTA_PASS);        // Пароль из config.h 
  ArduinoOTA.onStart([]() {
    Serial.println("\nСтарт OTA обновления...");
  });
  ArduinoOTA.onEnd([]() {
    Serial.println("\nOTA обновление завершено! Перезагрузка...");
  });
  ArduinoOTA.onError([](ota_error_t error) {
    Serial.printf("Ошибка OTA [%u]\n", error);
  });
    ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
    esp_task_wdt_reset(); // Не даём WDT перезагрузить плату во время OTA-прошивки
  });
  ArduinoOTA.begin();

  mqttAlert.setServer("m6.wqtt.ru", 17108);

  hub.mqtt.config("m6.wqtt.ru", 17108, MQTT_LOGIN, MQTT_PASS);
  hub.config(HUB_PREFIX, "Urozhaynaya", "f015");
  hub.onBuild(build);
  hub.begin();
}

//***********************************************************************************************
// LOOP
//***********************************************************************************************
void loop() {
  esp_task_wdt_reset(); // Подтверждаем, что контроллер не завис
  ArduinoOTA.handle();  // Обработка беспроводной прошивки
  data.tick();
  hub.tick();
  mqttAlert.loop();

  static gh::Timer tmr(2000);
  if (tmr) {
    hub.sendUpdate("TempOut");
    hub.sendUpdate("TempBat");
    hub.sendUpdate("Hum");
    hub.sendUpdate("Rssi");
    hub.sendUpdate("Press", String(pressureBar, 2));
    hub.sendUpdate("TempPress", String(tempPress, 1));
  }

  #ifdef USE_SHT31
    if (millis() - heatTmr >= (heatFlag ? heat3xTime : heatPeriod)) {
      heatTmr = millis();
      heatFlag = !heatFlag;
      if (heatFlag) sht3x.enableHeater();
      else sht3x.disableHeater();
    }
  #endif

  #ifdef USE_SHT41
    if (((humidity > heat4xBorder) && heat4xTmr.tick()) || ((millis() - heatTmr) > heatPeriod)) {
      heatTmr = millis();
      sht4x.activateHighestHeaterPowerLong(tempOut, tempHumidity);
      humidity = tempHumidity + data.get("humCorrection").toInt();
      showScreen();
      delay(1000);
    }
  #endif

  if (oledTmr.tick()) {
    oledFlag = !oledFlag;
    oled.invertDisplay(oledFlag);
  }

  // Опрос всех датчиков с фильтрацией сбоев
  if (sensorReadTmr.tick()) {
    #ifdef USE_SHT31
    float rawTempOut, rawHum;
    if (sht3x.measureSingleShot(REPEATABILITY_HIGH, false, rawTempOut, rawHum) == 0) {
      if (!isnan(rawTempOut) && rawTempOut > -50.0f && rawTempOut < 100.0f) {
        tempOut = rawTempOut;
        humidity = rawHum + data.get("humCorrection").toInt();
      }
    }
    #endif

    #ifdef USE_SHT41
    float rawTempOut, rawHum;
    if (sht4x.measureHighPrecision(rawTempOut, rawHum) == 0) {
      if (!isnan(rawTempOut) && rawTempOut > -50.0f && rawTempOut < 100.0f) {
        tempOut = rawTempOut;
        humidity = rawHum + data.get("humCorrection").toInt();
      }
    }
    #endif

    if (dsTemp.ready()) {
      if (dsTemp.readTemp()) {
        float rawTempBat = dsTemp.getTemp();
        if (rawTempBat > -55.0f && rawTempBat < 125.0f && rawTempBat != 85.0f) {
          tempBat = rawTempBat;
        }
      }
      dsTemp.requestTemp();
    }

    readXDB401();
    rssi = WiFi.RSSI();
    showScreen();
  }

  // Проверка уставок и отправка тревог в MAX
  if (millis() - alarmTmr >= ALERT_PERIOD) {
    alarmTmr = millis();
    checkAlarms();
  }

  // Восстановление Wi-Fi
  if (checkWifiTmr.tick() && (WiFi.status() != WL_CONNECTED)) {
    Serial.println("Reconnecting to WiFi...");
    WiFi.disconnect();
    initWiFi(false);
  }

  // Отправка данных на open-monitoring.online
  if ((millis() - openMonTmr) >= openMonPeriod && (millis() - heatTmr) > (heat4xPeriod - 3000)) {
    openMonTmr = millis();
    sendToOpenMon();
  }
}
