#include "wifi_manager.h"

#include <WiFi.h>
#include <esp_err.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <string.h>

#include "ble_provisioning.h"
#include "main.h"
#include "wifi_store.h"

namespace {
enum class WifiState : uint8_t {
  SCANNING,
  CONNECTING,
  CONNECTED,
  FALLBACK,
};

constexpr uint32_t kConnectTimeoutMs = 15000;
constexpr uint32_t kScanTimeoutMs = 15000;
constexpr uint32_t kDisconnectGraceMs = 3000;
constexpr uint32_t kBleGraceMs = 15000;
constexpr uint32_t kBleStartRetryMs = 5000;
constexpr uint32_t kPortalStartRetryMs = 5000;

SemaphoreHandle_t s_lock = nullptr;
bool s_bleRequestPending = false;
char s_bleSsid[33];
char s_blePass[65];
uint8_t s_bleStatus = 0;

WifiState s_state = WifiState::FALLBACK;
SavedWifiNetwork s_candidates[kMaxSavedWifiNetworks];
int s_candidateRssi[kMaxSavedWifiNetworks];
size_t s_candidateCount = 0;
size_t s_candidateIndex = 0;
char s_currentSsid[33];
char s_currentPass[65];
bool s_currentFromBle = false;
uint32_t s_scanStartedAt = 0;
uint32_t s_connectStartedAt = 0;
bool s_disconnectObserved = false;
uint32_t s_disconnectedAt = 0;
bool s_connectSawDisconnected = false;
uint32_t s_bleStopAt = 0;
bool s_portalActive = false;
bool s_initialized = false;
bool s_bleEverAttempted = false;
uint32_t s_lastBleStartAttempt = 0;
bool s_portalEverAttempted = false;
uint32_t s_lastPortalStartAttempt = 0;

void clearSecret(void* buffer, size_t length) {
  volatile uint8_t* p = static_cast<volatile uint8_t*>(buffer);
  while (length-- > 0) {
    *p++ = 0;
  }
}

bool isHexDigit(char value) {
  return (value >= '0' && value <= '9') ||
         (value >= 'a' && value <= 'f') ||
         (value >= 'A' && value <= 'F');
}

bool validBleCredentials(const char* ssid, size_t ssidLength,
                         const char* password, size_t passwordLength) {
  if (ssid == nullptr || password == nullptr || ssidLength < 1 ||
      ssidLength > 32) {
    return false;
  }
  for (size_t i = 0; i < ssidLength; ++i) {
    if (ssid[i] == '\0') return false;
  }
  if (passwordLength == 64) {
    for (size_t i = 0; i < passwordLength; ++i) {
      if (!isHexDigit(password[i])) return false;
    }
    return true;
  }
  if (passwordLength < 8 || passwordLength > 63) return false;
  for (size_t i = 0; i < passwordLength; ++i) {
    const unsigned char c = static_cast<unsigned char>(password[i]);
    if (c < 0x20 || c > 0x7e) return false;
  }
  return true;
}

void clearCandidates() {
  clearSecret(s_candidates, sizeof(s_candidates));
  clearSecret(s_candidateRssi, sizeof(s_candidateRssi));
  s_candidateCount = 0;
  s_candidateIndex = 0;
}

void setBleStatus(uint8_t status) {
  if (s_lock == nullptr) return;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  s_bleStatus = status;
  xSemaphoreGive(s_lock);
}

void stopBle() {
  if (bleProvisioningActive()) {
    bleProvisioningStop();
    Serial.println("BLE: servicio detenido");
  }
  s_bleEverAttempted = false;
}

void ensureBleStarted() {
  if (bleProvisioningActive()) return;
  const uint32_t now = millis();
  if (s_bleEverAttempted && now - s_lastBleStartAttempt < kBleStartRetryMs) {
    return;
  }
  s_bleEverAttempted = true;
  s_lastBleStartAttempt = now;
  const esp_err_t err = bleProvisioningStart();
  if (err == ESP_OK) {
    setBleStatus(0);
    Serial.println("BLE: servicio de aprovisionamiento activo");
  } else {
    Serial.printf("BLE: no se pudo iniciar (%s)\n", esp_err_to_name(err));
  }
}

void stopPortal() {
  if (wm.getConfigPortalActive()) {
    wm.stopConfigPortal();
  }
  s_portalActive = false;
  s_portalEverAttempted = false;
}

void ensurePortalStarted() {
  if (wm.getConfigPortalActive()) {
    s_portalActive = true;
    return;
  }
  const uint32_t now = millis();
  if (s_portalEverAttempted &&
      now - s_lastPortalStartAttempt < kPortalStartRetryMs) {
    return;
  }
  s_portalEverAttempted = true;
  s_lastPortalStartAttempt = now;
  WiFi.scanDelete();
  wm.setConfigPortalBlocking(false);
  wm.startConfigPortal("ECOVERMIC");
  s_portalActive = wm.getConfigPortalActive();
  if (s_portalActive) {
    Serial.println("WiFi: portal ECOVERMIC activo");
  } else {
    Serial.println("WiFi: no se pudo iniciar el portal ECOVERMIC");
  }
}

void enterFallback() {
  clearCandidates();
  clearSecret(s_currentPass, sizeof(s_currentPass));
  s_currentFromBle = false;
  s_bleStopAt = 0;
  s_state = WifiState::FALLBACK;
  ensureBleStarted();
  ensurePortalStarted();
}

void startCandidate() {
  if (s_candidateIndex >= s_candidateCount) {
    enterFallback();
    return;
  }
  const SavedWifiNetwork& candidate = s_candidates[s_candidateIndex];
  memset(s_currentSsid, 0, sizeof(s_currentSsid));
  memset(s_currentPass, 0, sizeof(s_currentPass));
  strncpy(s_currentSsid, candidate.ssid, sizeof(s_currentSsid) - 1);
  strncpy(s_currentPass, candidate.password, sizeof(s_currentPass) - 1);
  s_currentFromBle = false;
  s_state = WifiState::CONNECTING;
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(false, false);
  WiFi.begin(s_currentSsid, s_currentPass);
  s_connectStartedAt = millis();
  s_connectSawDisconnected = false;
  Serial.printf("WiFi: intentando red guardada %s\n", s_currentSsid);
}

void handleScanResult(int16_t scanCount) {
  SavedWifiNetwork saved[kMaxSavedWifiNetworks];
  memset(saved, 0, sizeof(saved));
  const size_t savedCount = wifiStoreLoad(saved, kMaxSavedWifiNetworks);
  s_candidateCount = 0;
  s_candidateIndex = 0;

  if (scanCount >= 0) {
    for (size_t i = 0; i < savedCount; ++i) {
      int bestRssi = -1000;
      for (int16_t n = 0; n < scanCount; ++n) {
        if (strcmp(WiFi.SSID(n).c_str(), saved[i].ssid) == 0) {
          const int rssi = WiFi.RSSI(n);
          if (rssi > bestRssi) bestRssi = rssi;
        }
      }
      if (bestRssi > -1000) {
        s_candidates[s_candidateCount] = saved[i];
        s_candidateRssi[s_candidateCount] = bestRssi;
        ++s_candidateCount;
      }
    }
    for (size_t i = 0; i < s_candidateCount; ++i) {
      for (size_t j = i + 1; j < s_candidateCount; ++j) {
        if (s_candidateRssi[j] > s_candidateRssi[i]) {
          const SavedWifiNetwork swapNet = s_candidates[i];
          s_candidates[i] = s_candidates[j];
          s_candidates[j] = swapNet;
          const int swapRssi = s_candidateRssi[i];
          s_candidateRssi[i] = s_candidateRssi[j];
          s_candidateRssi[j] = swapRssi;
        }
      }
    }
  } else {
    for (size_t i = 0; i < savedCount; ++i) {
      s_candidates[s_candidateCount++] = saved[i];
    }
  }
  WiFi.scanDelete();
  clearSecret(saved, sizeof(saved));

  if (s_candidateCount == 0) {
    Serial.println("WiFi: no se encontraron redes guardadas disponibles");
    enterFallback();
  } else {
    s_candidateIndex = 0;
    startCandidate();
  }
}

void beginSavedScan() {
  clearCandidates();
  clearSecret(s_currentPass, sizeof(s_currentPass));
  s_currentFromBle = false;
  s_bleStopAt = 0;
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(false, false);
  WiFi.scanDelete();

  SavedWifiNetwork saved[kMaxSavedWifiNetworks];
  memset(saved, 0, sizeof(saved));
  const size_t savedCount = wifiStoreLoad(saved, kMaxSavedWifiNetworks);
  clearSecret(saved, sizeof(saved));
  if (savedCount == 0) {
    enterFallback();
    return;
  }

  s_state = WifiState::SCANNING;
  s_scanStartedAt = millis();
  const int16_t result = WiFi.scanNetworks(true, false);
  if (result == WIFI_SCAN_FAILED) {
    Serial.println("WiFi: escaneo fallido; probando redes guardadas");
    handleScanResult(-1);
  } else if (result >= 0) {
    handleScanResult(result);
  }
}

void finishConnected(bool savedOk, bool fromBle) {
  const String connectedSsid = WiFi.SSID();
  Serial.printf("WiFi: conectado a %s (%s)\n", connectedSsid.c_str(),
                WiFi.localIP().toString().c_str());
  clearCandidates();
  clearSecret(s_currentPass, sizeof(s_currentPass));
  s_currentFromBle = false;
  s_disconnectObserved = false;
  s_disconnectedAt = 0;
  s_portalActive = false;
  s_portalEverAttempted = false;
  s_state = WifiState::CONNECTED;
  if (fromBle) {
    setBleStatus(savedOk ? 2 : 4);
    s_bleStopAt = millis() + kBleGraceMs;
  } else {
    s_bleStopAt = 0;
    setBleStatus(0);
    stopBle();
  }
  if (!savedOk) {
    Serial.println("WiFi: no se pudieron guardar las credenciales");
  }
}

void handleBleConnectionFailure() {
  clearSecret(s_currentPass, sizeof(s_currentPass));
  s_currentFromBle = false;
  WiFi.disconnect(false, false);
  setBleStatus(3);
  enterFallback();
}

void handleSavedConnectionFailure() {
  clearSecret(s_currentPass, sizeof(s_currentPass));
  WiFi.disconnect(false, false);
  ++s_candidateIndex;
  if (s_candidateIndex < s_candidateCount) {
    startCandidate();
  } else {
    enterFallback();
  }
}

bool takeBleRequest(char ssid[33], char password[65]) {
  if (s_lock == nullptr) return false;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  const bool pending = s_bleRequestPending;
  if (pending) {
    memcpy(ssid, s_bleSsid, sizeof(s_bleSsid));
    memcpy(password, s_blePass, sizeof(s_blePass));
    clearSecret(s_bleSsid, sizeof(s_bleSsid));
    clearSecret(s_blePass, sizeof(s_blePass));
    s_bleRequestPending = false;
  }
  xSemaphoreGive(s_lock);
  return pending;
}

void startBleConnection(const char* ssid, const char* password) {
  if (wm.getConfigPortalActive() || s_portalActive) {
    stopPortal();
  }
  if (s_state == WifiState::SCANNING) {
    WiFi.scanDelete();
  }
  clearCandidates();
  memset(s_currentSsid, 0, sizeof(s_currentSsid));
  memset(s_currentPass, 0, sizeof(s_currentPass));
  strncpy(s_currentSsid, ssid, sizeof(s_currentSsid) - 1);
  strncpy(s_currentPass, password, sizeof(s_currentPass) - 1);
  s_currentFromBle = true;
  s_state = WifiState::CONNECTING;
  s_bleStopAt = 0;
  setBleStatus(1);
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(false, false);
  WiFi.begin(s_currentSsid, s_currentPass);
  s_connectStartedAt = millis();
  s_connectSawDisconnected = false;
  Serial.printf("WiFi: conectando a %s (BLE)\n", s_currentSsid);
}
}  // namespace

void wifiManagerBegin() {
  if (s_initialized) return;
  s_lock = xSemaphoreCreateMutex();
  if (s_lock == nullptr) {
    Serial.println("WiFi: no se pudo crear el mutex");
  }

  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(false);

  wifi_config_t storedConfig;
  memset(&storedConfig, 0, sizeof(storedConfig));
  if (esp_wifi_get_config(WIFI_IF_STA, &storedConfig) == ESP_OK) {
    const size_t ssidLength = strnlen(
        reinterpret_cast<const char*>(storedConfig.sta.ssid),
        sizeof(storedConfig.sta.ssid));
    const size_t passwordLength = strnlen(
        reinterpret_cast<const char*>(storedConfig.sta.password),
        sizeof(storedConfig.sta.password));
    if (ssidLength >= 1 && ssidLength <= 32 && passwordLength <= 64) {
      char ssid[33];
      char password[65];
      memset(ssid, 0, sizeof(ssid));
      memset(password, 0, sizeof(password));
      memcpy(ssid, storedConfig.sta.ssid, ssidLength);
      memcpy(password, storedConfig.sta.password, passwordLength);
      wifiStoreSave(ssid, password);
      clearSecret(password, sizeof(password));
    }
  }
  clearSecret(&storedConfig, sizeof(storedConfig));

  esp_wifi_set_storage(WIFI_STORAGE_RAM);
  wm.setConfigPortalBlocking(false);

  SavedWifiNetwork saved[kMaxSavedWifiNetworks];
  memset(saved, 0, sizeof(saved));
  const size_t savedCount = wifiStoreLoad(saved, kMaxSavedWifiNetworks);
  clearSecret(saved, sizeof(saved));
  Serial.printf("WiFi: %u redes guardadas\n", static_cast<unsigned>(savedCount));

  s_initialized = true;
  if (savedCount == 0) {
    enterFallback();
  } else {
    beginSavedScan();
  }
}

void wifiManagerLoop() {
  if (!s_initialized) return;

  char requestSsid[33];
  char requestPassword[65];
  memset(requestSsid, 0, sizeof(requestSsid));
  memset(requestPassword, 0, sizeof(requestPassword));
  if (takeBleRequest(requestSsid, requestPassword)) {
    startBleConnection(requestSsid, requestPassword);
    clearSecret(requestPassword, sizeof(requestPassword));
  }

  if (wm.getConfigPortalActive()) {
    s_portalActive = true;
    const bool connected = wm.process();
    if (connected) {
      const String ssid = WiFi.SSID();
      const String password = WiFi.psk();
      const bool savedOk =
          wifiStoreSave(ssid.c_str(), password.c_str());
      s_portalActive = false;
      finishConnected(savedOk, false);
      return;
    }
    if (!wm.getConfigPortalActive()) {
      s_portalActive = false;
    }
  } else {
    s_portalActive = false;
  }

  switch (s_state) {
    case WifiState::SCANNING: {
      const int16_t result = WiFi.scanComplete();
      if (result == WIFI_SCAN_RUNNING) {
        if (millis() - s_scanStartedAt >= kScanTimeoutMs) {
          Serial.println("WiFi: escaneo agotado");
          WiFi.scanDelete();
          handleScanResult(-1);
        }
      } else {
        handleScanResult(result);
      }
      break;
    }
    case WifiState::CONNECTING: {
      const wl_status_t status = WiFi.status();
      if (status != WL_CONNECTED) {
        s_connectSawDisconnected = true;
      }
      if (status == WL_CONNECTED &&
          (s_connectSawDisconnected ||
           millis() - s_connectStartedAt >= 1000)) {
        if (WiFi.SSID() != s_currentSsid) {
          WiFi.disconnect(false, false);
          WiFi.begin(s_currentSsid, s_currentPass);
          s_connectStartedAt = millis();
          s_connectSawDisconnected = false;
          break;
        }
        const bool savedOk = wifiStoreSave(s_currentSsid, s_currentPass);
        finishConnected(savedOk, s_currentFromBle);
      } else if (status == WL_CONNECTED) {
        break;
      } else if (s_currentFromBle) {
        if (status == WL_CONNECT_FAILED || status == WL_NO_SSID_AVAIL ||
            millis() - s_connectStartedAt >= kConnectTimeoutMs) {
          handleBleConnectionFailure();
        }
      } else {
        if (status == WL_CONNECT_FAILED || status == WL_NO_SSID_AVAIL ||
            status == WL_CONNECTION_LOST ||
            millis() - s_connectStartedAt >= kConnectTimeoutMs) {
          handleSavedConnectionFailure();
        }
      }
      break;
    }
    case WifiState::CONNECTED: {
      if (WiFi.status() == WL_CONNECTED) {
        s_disconnectObserved = false;
        s_disconnectedAt = 0;
      } else if (!s_disconnectObserved) {
        s_disconnectObserved = true;
        s_disconnectedAt = millis();
      } else if (millis() - s_disconnectedAt >= kDisconnectGraceMs) {
        Serial.println("WiFi: conexión perdida; buscando redes guardadas");
        s_disconnectObserved = false;
        s_disconnectedAt = 0;
        beginSavedScan();
      }
      break;
    }
    case WifiState::FALLBACK: {
      ensureBleStarted();
      ensurePortalStarted();
      break;
    }
  }

  if (s_bleStopAt != 0 &&
      static_cast<int32_t>(millis() - s_bleStopAt) >= 0) {
    s_bleStopAt = 0;
    stopBle();
    setBleStatus(0);
  }
}

bool wifiManagerIsConnected() {
  return WiFi.status() == WL_CONNECTED;
}

uint8_t wifiManagerBleStatus() {
  if (s_lock == nullptr) return 5;
  xSemaphoreTake(s_lock, portMAX_DELAY);
  const uint8_t status = s_bleStatus;
  xSemaphoreGive(s_lock);
  return status;
}

uint8_t wifiManagerSubmitBleCredentials(const char* ssid, size_t ssidLength,
                                        const char* password,
                                        size_t passwordLength) {
  if (!validBleCredentials(ssid, ssidLength, password, passwordLength)) {
    return 1;
  }
  if (s_lock == nullptr) {
    return 2;
  }
  xSemaphoreTake(s_lock, portMAX_DELAY);
  if (s_bleRequestPending || s_bleStatus == 1) {
    xSemaphoreGive(s_lock);
    return 2;
  }
  memset(s_bleSsid, 0, sizeof(s_bleSsid));
  memset(s_blePass, 0, sizeof(s_blePass));
  memcpy(s_bleSsid, ssid, ssidLength);
  memcpy(s_blePass, password, passwordLength);
  s_bleRequestPending = true;
  s_bleStatus = 1;
  xSemaphoreGive(s_lock);
  return 0;
}
