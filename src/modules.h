#pragma once
#include <Arduino.h>
#include <GyverHub.h>

void initWiFi(bool showMsg = false);
void showScreen();
void sendToOpenMon();
void readXDB401();
void checkAlarms();
void build(gh::Builder& b);
void logPrint(const String& msg);