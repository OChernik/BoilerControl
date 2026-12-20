#pragma once
#include <Arduino.h>

//***********************************************************************************************
// Ключи и пароли (впишите свои актуальные данные)
//***********************************************************************************************
#define WIFI_SSID       "YOUR_WIFI_SSID"
#define WIFI_PASS       "YOUR_WIFI_PASS"
#define MQTT_LOGIN      "YOUR_MQTT_LOGIN"
#define MQTT_PASS       "YOUR_MQTT_PASS"

#define HUB_PREFIX      "YOUR_HUB_PREFIX"
#define HUB_CLIENT_ID   "YOUR_HUB_CLIENT_ID"
#define OPENMON_KEY     "YOUR_OPENMON_KEY"
#define OTA_PASS        "YOUR_OTA_PASS"

//***********************************************************************************************
// Настройки уведомлений MAX через WQTT.RU
//***********************************************************************************************
#define MQTT_ALERT_TOPIC  "urozhaynaya/alarm"
#define ALERT_PERIOD      (15 * 60 * 1000L)   // Повтор тревоги раз в 15 минут

//***********************************************************************************************
// Выбор датчика температуры и влажности воздуха (раскомментируйте нужный)
//***********************************************************************************************
// #define USE_SHT41
#define USE_SHT31

//***********************************************************************************************
// Пины, адреса и тайминги
//***********************************************************************************************
#define dsPin             16
#define XDB401_ADDR       0x7F
#define XDB401_FULLSCALE  8.0f                // Диапазон датчика давления, bar

#define sensorReadPeriod  1000
#define openMonPeriod     (5 * 60 * 1000L)
#define checkWifiPeriod   (30 * 1000L)
#define heat4xPeriod      (120 * 1000L)
#define heatPeriod        (24 * 60 * 60 * 1000L)
#define oledInvertPeriod  (60 * 1000L)

#ifdef USE_SHT31
  #define heat3xTime      (5 * 60 * 1000L)
#endif

#ifdef USE_SHT41
  #define heat4xBorder    75
#endif
