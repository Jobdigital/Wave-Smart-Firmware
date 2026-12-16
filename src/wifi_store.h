#ifndef WIFI_STORE_H
#define WIFI_STORE_H

#include <Arduino.h>

constexpr size_t kMaxSavedWifiNetworks = 5;

struct SavedWifiNetwork {
  char ssid[33];
  char password[65];
};

size_t wifiStoreLoad(SavedWifiNetwork out[], size_t maxCount);
bool wifiStoreSave(const char* ssid, const char* password);

#endif
