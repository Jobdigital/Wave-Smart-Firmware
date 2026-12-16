#ifndef WIFI_MANAGER_H
#define WIFI_MANAGER_H

#include <Arduino.h>

void wifiManagerBegin();
void wifiManagerLoop();
bool wifiManagerIsConnected();
uint8_t wifiManagerBleStatus();
uint8_t wifiManagerSubmitBleCredentials(const char* ssid, size_t ssidLength,
                                        const char* password,
                                        size_t passwordLength);

#endif
