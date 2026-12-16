#include "ble_provisioning.h"

#include <Arduino.h>
#include <esp_err.h>
#include <protocomm.h>
#include <protocomm_ble.h>
#include <protocomm_security1.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "device_identity.h"
#include "wifi_manager.h"

// Arduino's weak btInUse() returns false if no Arduino BT library is linked,
// causing initArduino() to release the BTDM memory that protocomm needs.
extern "C" bool btInUse() { return true; }

namespace {
constexpr size_t kMaxSsidLength = 32;
constexpr size_t kMaxPasswordLength = 64;
constexpr uint8_t kServiceUuid[16] = {
    0x07, 0xed, 0x9b, 0x2d, 0x0f, 0x06, 0x7c, 0x87,
    0x9b, 0x43, 0x43, 0x6b, 0x4d, 0x24, 0x75, 0x17,
};

protocomm_t* s_pc = nullptr;
// protocomm_ble_start keeps a pointer to config.service_uuid, so this must
// outlive the call; a stack-local config left the advertised UUID corrupted.
protocomm_ble_config_t s_bleConfig = {};
protocomm_ble_name_uuid_t s_endpoints[] = {
    {"prov-session", 0xff51},
    {"proto-ver", 0xff53},
    {"device-info", 0xff54},
    {"wifi-config", 0xff55},
};

uint8_t s_config[kMaxSsidLength + kMaxPasswordLength];
size_t s_configLength = 0;
size_t s_configExpected = 0;
size_t s_ssidLength = 0;
size_t s_passwordLength = 0;
uint32_t s_configSession = 0;
bool s_configActive = false;

void clearConfig() {
  volatile uint8_t* p = s_config;
  for (size_t i = 0; i < sizeof(s_config); ++i) {
    p[i] = 0;
  }
  s_configLength = 0;
  s_configExpected = 0;
  s_ssidLength = 0;
  s_passwordLength = 0;
  s_configActive = false;
}

bool validHex64(const uint8_t* value, size_t length) {
  if (length != 64) return false;
  for (size_t i = 0; i < length; ++i) {
    const char c = static_cast<char>(value[i]);
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
          (c >= 'A' && c <= 'F'))) {
      return false;
    }
  }
  return true;
}

bool validCredentials(const uint8_t* ssid, size_t ssidLength,
                      const uint8_t* password, size_t passwordLength) {
  if (ssidLength < 1 || ssidLength > kMaxSsidLength) return false;
  for (size_t i = 0; i < ssidLength; ++i) {
    if (ssid[i] == 0) return false;
  }
  if (passwordLength == 64) {
    return validHex64(password, passwordLength);
  }
  if (passwordLength < 8 || passwordLength > 63) return false;
  for (size_t i = 0; i < passwordLength; ++i) {
    if (password[i] < 0x20 || password[i] > 0x7e) return false;
  }
  return true;
}

esp_err_t deviceInfoHandler(uint32_t sessionId, const uint8_t* input,
                            ssize_t inputLength, uint8_t** output,
                            ssize_t* outputLength, void* context) {
  (void)sessionId;
  (void)context;
  if (input == nullptr || inputLength != 4 ||
      memcmp(input, "info", 4) != 0) {
    return ESP_ERR_INVALID_ARG;
  }
  char response[80];
  const int length = snprintf(
      response, sizeof(response), "{\"version\":1,\"device_id\":\"%s\"}",
      deviceIdentity());
  if (length < 0 || static_cast<size_t>(length) >= sizeof(response)) {
    return ESP_ERR_INVALID_SIZE;
  }
  *output = static_cast<uint8_t*>(malloc(static_cast<size_t>(length)));
  if (*output == nullptr) {
    return ESP_ERR_NO_MEM;
  }
  memcpy(*output, response, static_cast<size_t>(length));
  *outputLength = length;
  return ESP_OK;
}

esp_err_t wifiConfigHandler(uint32_t sessionId, const uint8_t* input,
                            ssize_t inputLength, uint8_t** output,
                            ssize_t* outputLength, void* context) {
  (void)context;
  if (input == nullptr || inputLength < 1 || output == nullptr ||
      outputLength == nullptr) {
    return ESP_ERR_INVALID_ARG;
  }

  uint8_t response = 1;
  if (input[0] == 'S' && inputLength == 1) {
    response = wifiManagerBleStatus();
  } else if (input[0] == 'B' && inputLength == 3 &&
             (!s_configActive || s_configSession == sessionId)) {
    clearConfig();
    const size_t ssidLength = input[1];
    const size_t passwordLength = input[2];
    if (ssidLength >= 1 && ssidLength <= kMaxSsidLength &&
        ((passwordLength >= 8 && passwordLength <= 63) ||
         passwordLength == 64)) {
      s_ssidLength = ssidLength;
      s_passwordLength = passwordLength;
      s_configExpected = ssidLength + passwordLength;
      s_configSession = sessionId;
      s_configActive = true;
      response = 0;
    }
  } else if (input[0] == 'D' && inputLength >= 2 && inputLength <= 18 &&
             s_configActive && s_configSession == sessionId &&
             static_cast<size_t>(inputLength - 1) <=
                 s_configExpected - s_configLength) {
    memcpy(s_config + s_configLength, input + 1,
           static_cast<size_t>(inputLength - 1));
    s_configLength += static_cast<size_t>(inputLength - 1);
    response = 0;
  } else if (input[0] == 'C' && inputLength == 1 && s_configActive &&
             s_configSession == sessionId &&
             s_configLength == s_configExpected) {
    char ssid[kMaxSsidLength + 1];
    char password[kMaxPasswordLength + 1];
    memset(ssid, 0, sizeof(ssid));
    memset(password, 0, sizeof(password));
    memcpy(ssid, s_config, s_ssidLength);
    memcpy(password, s_config + s_ssidLength, s_passwordLength);
    if (validCredentials(reinterpret_cast<const uint8_t*>(ssid), s_ssidLength,
                         reinterpret_cast<const uint8_t*>(password),
                         s_passwordLength)) {
      response = wifiManagerSubmitBleCredentials(ssid, s_ssidLength, password,
                                                 s_passwordLength);
    }
    memset(password, 0, sizeof(password));
    clearConfig();
  } else if (s_configActive && s_configSession == sessionId) {
    clearConfig();
  }

  *output = static_cast<uint8_t*>(malloc(1));
  if (*output == nullptr) {
    return ESP_ERR_NO_MEM;
  }
  (*output)[0] = response;
  *outputLength = 1;
  return ESP_OK;
}
}  // namespace

esp_err_t bleProvisioningStart() {
  if (s_pc != nullptr) {
    return ESP_OK;
  }
  const char* identity = deviceIdentity();
  if (identity == nullptr || strlen(identity) != 12) {
    return ESP_ERR_INVALID_ARG;
  }

  memset(&s_bleConfig, 0, sizeof(s_bleConfig));
  memcpy(s_bleConfig.service_uuid, kServiceUuid, sizeof(kServiceUuid));
  s_bleConfig.nu_lookup_count =
      static_cast<ssize_t>(sizeof(s_endpoints) / sizeof(s_endpoints[0]));
  s_bleConfig.nu_lookup = s_endpoints;
  snprintf(s_bleConfig.device_name, sizeof(s_bleConfig.device_name),
           "MINIVERMIC_%s", identity);

  s_pc = protocomm_new();
  if (s_pc == nullptr) {
    return ESP_ERR_NO_MEM;
  }
  clearConfig();

  esp_err_t err = protocomm_ble_start(s_pc, &s_bleConfig);
  if (err == ESP_OK) {
    err = protocomm_set_security(s_pc, "prov-session",
                                 &protocomm_security1, nullptr);
  }
  if (err == ESP_OK) {
    err = protocomm_set_version(
        s_pc, "proto-ver",
        "{\"version\":1,\"security\":1,\"stage\":\"identity\"}");
  }
  if (err == ESP_OK) {
    err = protocomm_add_endpoint(s_pc, "device-info", deviceInfoHandler,
                                 nullptr);
  }
  if (err == ESP_OK) {
    err = protocomm_add_endpoint(s_pc, "wifi-config", wifiConfigHandler,
                                 nullptr);
  }
  if (err != ESP_OK) {
    protocomm_ble_stop(s_pc);
    protocomm_delete(s_pc);
    s_pc = nullptr;
    clearConfig();
    return err;
  }
  return ESP_OK;
}

esp_err_t bleProvisioningStop() {
  if (s_pc == nullptr) {
    return ESP_OK;
  }
  const esp_err_t err = protocomm_ble_stop(s_pc);
  protocomm_delete(s_pc);
  s_pc = nullptr;
  clearConfig();
  return err;
}

bool bleProvisioningActive() {
  return s_pc != nullptr;
}
