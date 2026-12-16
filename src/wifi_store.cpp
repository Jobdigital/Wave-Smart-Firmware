#include "wifi_store.h"

#include <nvs.h>
#include <string.h>

namespace {
constexpr char kNvsNamespace[] = "wifisave";
constexpr char kNvsKey[] = "networks";
constexpr uint32_t kStoreMagic = 0x45434657;  // ECFW
constexpr uint8_t kStoreVersion = 1;

struct WifiStoreBlob {
  uint32_t magic;
  uint8_t version;
  uint8_t count;
  SavedWifiNetwork networks[kMaxSavedWifiNetworks];
};

void clearMemory(void* buffer, size_t length) {
  volatile uint8_t* p = static_cast<volatile uint8_t*>(buffer);
  while (length-- > 0) {
    *p++ = 0;
  }
}

bool validSsid(const char* ssid) {
  if (ssid == nullptr) return false;
  const size_t length = strnlen(ssid, sizeof(SavedWifiNetwork::ssid));
  return length >= 1 && length <= 32;
}

bool isHexDigit(char value) {
  return (value >= '0' && value <= '9') ||
         (value >= 'a' && value <= 'f') ||
         (value >= 'A' && value <= 'F');
}

bool validPassword(const char* password) {
  if (password == nullptr) return false;
  const size_t length = strnlen(password, sizeof(SavedWifiNetwork::password));
  if (length == 0) return true;
  if (length == 64) {
    for (size_t i = 0; i < length; ++i) {
      if (!isHexDigit(password[i])) return false;
    }
    return true;
  }
  if (length < 8 || length > 63) return false;
  for (size_t i = 0; i < length; ++i) {
    const unsigned char c = static_cast<unsigned char>(password[i]);
    if (c < 0x20 || c > 0x7e) return false;
  }
  return true;
}

bool validNetwork(const SavedWifiNetwork& network) {
  return network.ssid[sizeof(network.ssid) - 1] == '\0' &&
         network.password[sizeof(network.password) - 1] == '\0' &&
         validSsid(network.ssid) && validPassword(network.password);
}

bool readStore(WifiStoreBlob* blob) {
  memset(blob, 0, sizeof(*blob));
  nvs_handle_t nvs;
  if (nvs_open(kNvsNamespace, NVS_READONLY, &nvs) != ESP_OK) {
    return false;
  }
  size_t length = sizeof(*blob);
  const esp_err_t err = nvs_get_blob(nvs, kNvsKey, blob, &length);
  nvs_close(nvs);
  if (err != ESP_OK || length != sizeof(*blob) ||
      blob->magic != kStoreMagic || blob->version != kStoreVersion ||
      blob->count > kMaxSavedWifiNetworks) {
    memset(blob, 0, sizeof(*blob));
    return false;
  }
  for (size_t i = 0; i < blob->count; ++i) {
    if (!validNetwork(blob->networks[i])) {
      memset(blob, 0, sizeof(*blob));
      return false;
    }
  }
  return true;
}

bool writeStore(WifiStoreBlob* blob) {
  blob->magic = kStoreMagic;
  blob->version = kStoreVersion;
  nvs_handle_t nvs;
  esp_err_t err = nvs_open(kNvsNamespace, NVS_READWRITE, &nvs);
  if (err == ESP_OK) {
    err = nvs_set_blob(nvs, kNvsKey, blob, sizeof(*blob));
    if (err == ESP_OK) {
      err = nvs_commit(nvs);
    }
    nvs_close(nvs);
  }
  if (err == ESP_OK) {
    WifiStoreBlob check;
    memset(&check, 0, sizeof(check));
    size_t length = sizeof(check);
    if (nvs_open(kNvsNamespace, NVS_READONLY, &nvs) == ESP_OK) {
      const esp_err_t readErr = nvs_get_blob(nvs, kNvsKey, &check, &length);
      nvs_close(nvs);
      const bool ok = readErr == ESP_OK && length == sizeof(check) &&
                      check.magic == kStoreMagic &&
                      check.version == kStoreVersion &&
                      check.count == blob->count &&
                      memcmp(check.networks, blob->networks,
                             sizeof(check.networks)) == 0;
      clearMemory(&check, sizeof(check));
      return ok;
    }
    return false;
  }
  return false;
}
}  // namespace

size_t wifiStoreLoad(SavedWifiNetwork out[], size_t maxCount) {
  if (out == nullptr || maxCount == 0) return 0;
  WifiStoreBlob blob;
  if (!readStore(&blob)) {
    return 0;
  }
  const size_t count = blob.count < maxCount ? blob.count : maxCount;
  for (size_t i = 0; i < count; ++i) {
    out[i] = blob.networks[i];
  }
  clearMemory(&blob, sizeof(blob));
  return count;
}

bool wifiStoreSave(const char* ssid, const char* password) {
  if (!validSsid(ssid) || !validPassword(password)) {
    return false;
  }
  WifiStoreBlob blob;
  if (!readStore(&blob)) {
    memset(&blob, 0, sizeof(blob));
  }

  int existing = -1;
  for (size_t i = 0; i < blob.count; ++i) {
    if (strcmp(blob.networks[i].ssid, ssid) == 0) {
      existing = static_cast<int>(i);
      break;
    }
  }

  size_t insertIndex = 0;
  if (existing >= 0) {
    insertIndex = static_cast<size_t>(existing);
  } else if (blob.count < kMaxSavedWifiNetworks) {
    insertIndex = blob.count;
    ++blob.count;
  } else {
    insertIndex = kMaxSavedWifiNetworks - 1;
  }

  while (insertIndex > 0) {
    blob.networks[insertIndex] = blob.networks[insertIndex - 1];
    --insertIndex;
  }
  memset(&blob.networks[0], 0, sizeof(blob.networks[0]));
  strncpy(blob.networks[0].ssid, ssid, sizeof(blob.networks[0].ssid) - 1);
  strncpy(blob.networks[0].password, password,
          sizeof(blob.networks[0].password) - 1);

  const bool ok = writeStore(&blob);
  clearMemory(&blob, sizeof(blob));
  return ok;
}
