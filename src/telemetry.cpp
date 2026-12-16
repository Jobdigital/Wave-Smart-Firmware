#include "telemetry.h"

#include <atomic>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <WiFi.h>
#include <cJSON.h>
#include <esp_err.h>
#include <esp_websocket_client.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <mbedtls/md.h>
#include <nvs.h>

#include "device_identity.h"

namespace {
constexpr char kTelemetryUri[] = "wss://ecovermic.localto.net/telemetry/device";
constexpr char kNvsNamespace[] = "provkeys";
constexpr char kTelemetryKey[] = "dev_tel_v1";
constexpr size_t kTelemetryKeyLength = 32;
constexpr int kTemperatureDeltaTenths = 5;   // 0.5 C
constexpr int kHumidityDeltaTenths = 20;     // 2.0 %
constexpr int kSoilMoistureDeltaPercent = 3; // 3 %
constexpr time_t kMinimumValidTime = 1700000000;

constexpr char kRootCertificatesPem[] =
    "-----BEGIN CERTIFICATE-----\n"
    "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\n"
    "-----END CERTIFICATE-----\n"
    "-----BEGIN CERTIFICATE-----\n"
    "MIIFKTCCAxGgAwIBAgIRAOxGNJNgz0sP+KmC2Tqpyj0wDQYJKoZIhvcNAQELBQAw\n"
    "LjELMAkGA1UEBhMCVVMxDTALBgNVBAoTBElTUkcxEDAOBgNVBAMTB1Jvb3QgWVIw\n"
    "HhcNMjUwOTAzMDAwMDAwWhcNNDUwOTAyMjM1OTU5WjAuMQswCQYDVQQGEwJVUzEN\n"
    "MAsGA1UEChMESVNSRzEQMA4GA1UEAxMHUm9vdCBZUjCCAiIwDQYJKoZIhvcNAQEB\n"
    "BQADggIPADCCAgoCggIBANvGJnN78CTJdWL3+eGfsLN5TrNBJs+VH9hRXqRbwxu9\n"
    "sGNiB0BD1fcOxbSUQCJIM1xE13Db+5Cw1w0s0EBYsvuIP/6joF0w8cuImbgR1OGg\n"
    "YbSQ4OpzI+DG8SGuTlcE873OCS+kh3srlo6vl43M5OJg4Aeo1sfHp6kTJDoIiFBN\n"
    "JAY+OKfX/FUvYKuhjT+no49lmqmupSBI5PkBQiqrEGtWU5uxU/cQWHGu8jSjFBzn\n"
    "ZqvbNPLMXMLFxCb3WTfrJBXXjqvWG+v4bjzxjjeAtOlU7qarRDvNOyAuQYLln904\n"
    "M+faKx8hnLCpJ15ZqaEgcNlY+9MMWcC5yvL2A2j3l9+2buggZX+dOE91zYmIdawT\n"
    "vSZuVvlbRrAlLxIB6pwMBjneXCjYQ8+3BCCjssbSNpZU3hTcBDdhfAlEDlYr6pEa\n"
    "tnMdmDT5BqnKC92bd0EhM1fbLHioLccLCuievT8ZkPhZrq7Mii7gNXAcUEAR8+lz\n"
    "Yal+9zTg7C5DALyVOeG/CqfRAMn1KSHCR0NSA6P8tn/mGRlnCct5rtVCLnVySVpU\n"
    "6H1qGg3DgTOuskf8eahTMiYbI5ezPJmO5ertalskQ1utp74+eDy92PI4ftHKTbq9\n"
    "IWhH4YZKh3WnJEIt+oQvlYZbY8tpEroKrFB6PFGzrJIDRyts4HqvuH52RFj2zv/B\n"
    "AgMBAAGjQjBAMA4GA1UdDwEB/wQEAwIBBjAPBgNVHRMBAf8EBTADAQH/MB0GA1Ud\n"
    "DgQWBBTe51tg0CJtQCh9Pw0B/qS1UrRRlDANBgkqhkiG9w0BAQsFAAOCAgEAWHnf\n"
    "713Bdkq7t5yN2dNIgQakUb94X9WuyhMEHHkgx4oDpSUlnG0w4g94MoqaEUE31ZjR\n"
    "LU7L5LD1g9ujFHTQu8AD215AHMVQFbm6j8hQxdXHAzDajFNQnOlDJrLjzIx176oy\n"
    "AjvUtejZx2NNmdb5fd0WGVGsCdoAJ3N8ozo7ajE8t6vfxStZb4BQ9WYJGHUDrv2N\n"
    "i5tJF6CNiPnlzs3BUfECRbE4JSk+jvy8+VoGiFE8qsH/j78x2fjgQhAQFV7P7Zxy\n"
    "dBTZ1wEkNpZNW2qnaK1SKBLa+xf6E06YRIq5uaI+HWH8SY1y5VbRgzq40EKg3yxP\n"
    "06fz+uYAUIFJoLNfhwRCc3Q6pQVuMX3yAjHAes4gk4moGcLQ5p7HAh39yeylZc1J\n"
    "41sx/jKwLIkPE6Rr1Nf4pxdsxf9SA4yOEiAkDgq04DVxn8hgYFdUtBCuiuVC2heA\n"
    "EiqVEa+8QZjuw8Gj0EbHXcRd1nInvGqRS1o9Is7YBdQN57X1AYveGBNNqjICSb7c\n"
    "awuw1EawTDrs13VUlJVEsbQ0/O/1aaV73mCdOQ8azqL2KTv1Ewu1xbquE2S+kdQU\n"
    "To9TUwat3wUA6cwXh1EfpS/3fJ0aGah5hdpRyoCLDlsSn8tkrjMfFFX0viC+GxHc\n"
    "sI1ANRYvqSFC2X1VRZfDg+wD6E21BccmifG4yWc=\n"
    "-----END CERTIFICATE-----\n";

const char* g_identity = nullptr;
uint8_t g_secret[kTelemetryKeyLength];
bool g_secretLoaded = false;
bool g_reportedKeyError = false;
bool g_timeSynced = false;
bool g_wsStarted = false;
esp_websocket_client_handle_t g_wsClient = nullptr;
std::atomic<bool> g_authenticated{false};
std::atomic<bool> g_publishNow{false};

bool g_haveLastSample = false;
bool g_lastDhtOk = false;
bool g_lastSoilOk = false;
int16_t g_lastTemperatureTenths = 0;
int16_t g_lastHumidityTenths = 0;
int g_lastSoilMoisture = 0;
bool g_hasSent = false;
uint32_t g_lastSendMs = 0;

char g_serialLine[96];
size_t g_serialLength = 0;
bool g_serialOverflow = false;

void clearSecret(void* buffer, size_t length) {
  volatile uint8_t* p = static_cast<volatile uint8_t*>(buffer);
  while (length-- > 0) {
    *p++ = 0;
  }
}

esp_err_t readTelemetryKey(uint8_t out[kTelemetryKeyLength]) {
  nvs_handle_t nvs;
  esp_err_t err = nvs_open(kNvsNamespace, NVS_READONLY, &nvs);
  if (err != ESP_OK) {
    return err;
  }
  size_t length = kTelemetryKeyLength;
  err = nvs_get_blob(nvs, kTelemetryKey, out, &length);
  nvs_close(nvs);
  if (err == ESP_OK && length != kTelemetryKeyLength) {
    return ESP_ERR_INVALID_SIZE;
  }
  return err;
}

bool uppercaseHex(const char* value, size_t length) {
  for (size_t i = 0; i < length; ++i) {
    if (!((value[i] >= '0' && value[i] <= '9') ||
          (value[i] >= 'A' && value[i] <= 'F'))) {
      return false;
    }
  }
  return true;
}

void respondSerial(const char* response) {
  Serial.println(response);
}

void processSerialCommand(char* command, size_t length) {
  if ((length == 9 && memcmp(command, "TELSTATUS", 9) == 0) ||
      (length == 86 && memcmp(command, "TELSTORE|", 9) == 0)) {
    bool exists = false;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(kNvsNamespace, NVS_READONLY, &nvs);
    if (err == ESP_OK) {
      size_t size = 0;
      err = nvs_get_blob(nvs, kTelemetryKey, nullptr, &size);
      nvs_close(nvs);
      if (err == ESP_OK) {
        exists = true;
      } else if (err != ESP_ERR_NVS_NOT_FOUND) {
        respondSerial("FACTORY_ERROR:NVS_READ");
        return;
      }
    } else if (err != ESP_ERR_NVS_NOT_FOUND) {
      respondSerial("FACTORY_ERROR:NVS_READ");
      return;
    }

    if (length == 9) {
      char response[48];
      snprintf(response, sizeof(response), "TEL_%s:%s",
               exists ? "EXISTS" : "READY", g_identity);
      respondSerial(response);
      return;
    }
    if (exists) {
      respondSerial("FACTORY_ERROR:EXISTS");
      return;
    }
    if (memcmp(command + 9, g_identity, 12) != 0 || command[21] != '|' ||
        !uppercaseHex(command + 22, 64)) {
      respondSerial("FACTORY_ERROR:FORMAT");
      return;
    }

    uint8_t key[kTelemetryKeyLength];
    uint8_t check[kTelemetryKeyLength];
    for (size_t i = 0; i < kTelemetryKeyLength; ++i) {
      const char high = command[22 + i * 2];
      const char low = command[23 + i * 2];
      key[i] = static_cast<uint8_t>(
          ((high <= '9' ? high - '0' : high - 'A' + 10) << 4) |
          (low <= '9' ? low - '0' : low - 'A' + 10));
    }

    nvs_handle_t writeNvs;
    err = nvs_open(kNvsNamespace, NVS_READWRITE, &writeNvs);
    if (err != ESP_OK) {
      clearSecret(key, sizeof(key));
      respondSerial("FACTORY_ERROR:NVS_WRITE");
      return;
    }
    err = nvs_set_blob(writeNvs, kTelemetryKey, key, sizeof(key));
    if (err == ESP_OK) {
      err = nvs_commit(writeNvs);
    }
    size_t checkLength = sizeof(check);
    if (err == ESP_OK) {
      err = nvs_get_blob(writeNvs, kTelemetryKey, check, &checkLength);
    }
    nvs_close(writeNvs);
    const bool verified = err == ESP_OK && checkLength == sizeof(check) &&
                          memcmp(key, check, sizeof(key)) == 0;
    clearSecret(key, sizeof(key));
    clearSecret(check, sizeof(check));
    if (verified) {
      g_secretLoaded = false;
      g_reportedKeyError = false;
      respondSerial("TEL_OK");
    } else {
      respondSerial("FACTORY_ERROR:NVS_WRITE");
    }
    return;
  }
  if (length >= 3 && memcmp(command, "TEL", 3) == 0) {
    respondSerial("FACTORY_ERROR:FORMAT");
  }
}

void pollSerialCommands() {
  while (Serial.available() > 0) {
    const char character = static_cast<char>(Serial.read());
    if (character == '\n' || character == '\r') {
      if (g_serialLength > 0) {
        if (g_serialOverflow) {
          respondSerial("FACTORY_ERROR:FORMAT");
        } else {
          g_serialLine[g_serialLength] = '\0';
          processSerialCommand(g_serialLine, g_serialLength);
        }
        clearSecret(g_serialLine, sizeof(g_serialLine));
        g_serialLength = 0;
        g_serialOverflow = false;
      }
      continue;
    }
    if (g_serialLength < sizeof(g_serialLine) - 1) {
      g_serialLine[g_serialLength++] = character;
    } else {
      g_serialOverflow = true;
    }
  }
}

void onWebsocketEvent(void* arg, esp_event_base_t base, int32_t eventId,
                      void* eventData) {
  (void)arg;
  (void)base;
  if (eventId == WEBSOCKET_EVENT_CONNECTED) {
    g_authenticated.store(false);
    return;
  }
  if (eventId == WEBSOCKET_EVENT_DISCONNECTED || eventId == WEBSOCKET_EVENT_ERROR ||
      eventId == WEBSOCKET_EVENT_CLOSED) {
    g_authenticated.store(false);
    Serial.println("Telemetry WebSocket disconnected");
    return;
  }
  if (eventId != WEBSOCKET_EVENT_DATA) {
    return;
  }
  const esp_websocket_event_data_t* frame =
      static_cast<const esp_websocket_event_data_t*>(eventData);
  if (frame == nullptr || frame->op_code != 1 || frame->data_ptr == nullptr ||
      frame->payload_offset != 0 || frame->data_len <= 0 ||
      frame->data_len != frame->payload_len || frame->data_len > 512) {
    return;
  }

  char jsonText[513];
  memcpy(jsonText, frame->data_ptr, frame->data_len);
  jsonText[frame->data_len] = '\0';
  cJSON* json = cJSON_Parse(jsonText);
  if (json == nullptr) {
    Serial.println("Telemetry WebSocket invalid JSON");
    return;
  }

  const cJSON* type = cJSON_GetObjectItemCaseSensitive(json, "type");
  if (cJSON_IsString(type) && strcmp(type->valuestring, "challenge") == 0) {
    const cJSON* nonce = cJSON_GetObjectItemCaseSensitive(json, "nonce");
    if (cJSON_IsString(nonce) && nonce->valuestring != nullptr &&
        strlen(nonce->valuestring) == 64 &&
        strspn(nonce->valuestring, "0123456789abcdef") == 64) {
      char input[96];
      unsigned char digest[32];
      char mac[65];
      const int inputLength = snprintf(input, sizeof(input), "telemetry-v1:%s:%s",
                                       g_identity, nonce->valuestring);
      const mbedtls_md_info_t* md =
          mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
      if (md != nullptr && inputLength > 0 &&
          inputLength < static_cast<int>(sizeof(input)) &&
          mbedtls_md_hmac(md, g_secret, sizeof(g_secret),
                          reinterpret_cast<const unsigned char*>(input),
                          inputLength, digest) == 0) {
        for (size_t i = 0; i < sizeof(digest); ++i) {
          snprintf(mac + i * 2, 3, "%02x", digest[i]);
        }
        char reply[160];
        const int replyLength = snprintf(
            reply, sizeof(reply),
            "{\"type\":\"auth\",\"deviceId\":\"%s\",\"mac\":\"%s\"}",
            g_identity, mac);
        clearSecret(digest, sizeof(digest));
        clearSecret(input, sizeof(input));
        if (replyLength <= 0 || replyLength >= static_cast<int>(sizeof(reply)) ||
            g_wsClient == nullptr ||
            esp_websocket_client_send_text(
                g_wsClient, reply, replyLength, pdMS_TO_TICKS(1000)) != replyLength) {
          Serial.println("Telemetry authentication send failed");
        }
      } else {
        clearSecret(digest, sizeof(digest));
        clearSecret(input, sizeof(input));
        Serial.println("Telemetry authentication failed");
      }
    } else {
      Serial.println("Telemetry challenge invalid");
    }
  } else if (cJSON_IsString(type) &&
             strcmp(type->valuestring, "authenticated") == 0) {
    g_authenticated.store(true);
    g_publishNow.store(true);
    Serial.println("Telemetry authenticated");
  } else if (cJSON_IsString(type) &&
             strcmp(type->valuestring, "request") == 0) {
    g_publishNow.store(true);
  }
  cJSON_Delete(json);
}

bool syncClock() {
  if (time(nullptr) >= kMinimumValidTime) {
    return true;
  }
  configTime(0, 0, "pool.ntp.org", "time.google.com");
  const uint32_t startedAt = millis();
  while (millis() - startedAt < 30000) {
    pollSerialCommands();
    if (time(nullptr) >= kMinimumValidTime) {
      return true;
    }
    if (WiFi.status() != WL_CONNECTED) {
      return false;
    }
    vTaskDelay(pdMS_TO_TICKS(200));
  }
  return false;
}

bool startWebsocket() {
  if (g_wsClient != nullptr) {
    return true;
  }
  esp_websocket_client_config_t config = {};
  config.uri = kTelemetryUri;
  config.cert_pem = kRootCertificatesPem;
  config.cert_len = 0;
  config.task_stack = 8192;
  config.buffer_size = 1024;
  config.ping_interval_sec = 20;
  config.pingpong_timeout_sec = 30;
  config.disable_auto_reconnect = false;
  config.user_agent = "Ecovermic-Arduino";

  esp_websocket_client_handle_t client = esp_websocket_client_init(&config);
  if (client == nullptr) {
    Serial.println("Telemetry WebSocket init failed");
    return false;
  }
  g_wsClient = client;
  esp_err_t err = esp_websocket_register_events(
      client, WEBSOCKET_EVENT_ANY, onWebsocketEvent, nullptr);
  if (err == ESP_OK) {
    err = esp_websocket_client_start(client);
  }
  if (err != ESP_OK) {
    Serial.printf("Telemetry WebSocket start failed: %s\n",
                  esp_err_to_name(err));
    esp_websocket_client_destroy(client);
    g_wsClient = nullptr;
    return false;
  }
  g_wsStarted = true;
  return true;
}

bool importantChange(bool dhtOk, int16_t temperatureTenths,
                     int16_t humidityTenths, bool soilOk, int soilMoisture) {
  if (!g_haveLastSample) {
    return true;
  }
  if (dhtOk != g_lastDhtOk || soilOk != g_lastSoilOk) {
    return true;
  }
  if (dhtOk) {
    const int temperatureDelta =
        temperatureTenths > g_lastTemperatureTenths
            ? temperatureTenths - g_lastTemperatureTenths
            : g_lastTemperatureTenths - temperatureTenths;
    const int humidityDelta =
        humidityTenths > g_lastHumidityTenths
            ? humidityTenths - g_lastHumidityTenths
            : g_lastHumidityTenths - humidityTenths;
    if (temperatureDelta >= kTemperatureDeltaTenths ||
        humidityDelta >= kHumidityDeltaTenths) {
      return true;
    }
  }
  if (soilOk) {
    const int moistureDelta =
        soilMoisture > g_lastSoilMoisture
            ? soilMoisture - g_lastSoilMoisture
            : g_lastSoilMoisture - soilMoisture;
    if (moistureDelta >= kSoilMoistureDeltaPercent) {
      return true;
    }
  }
  return false;
}

void telemetryTask(void* arg) {
  (void)arg;
  for (;;) {
    pollSerialCommands();

    if (!g_secretLoaded) {
      uint8_t key[kTelemetryKeyLength];
      const esp_err_t err = readTelemetryKey(key);
      if (err == ESP_OK) {
        memcpy(g_secret, key, sizeof(key));
        clearSecret(key, sizeof(key));
        g_secretLoaded = true;
        g_reportedKeyError = false;
      } else {
        clearSecret(key, sizeof(key));
        if (!g_reportedKeyError) {
          if (err == ESP_ERR_NVS_NOT_FOUND) {
            Serial.println("Telemetry disabled: telemetry key not provisioned");
          } else {
            Serial.printf("Telemetry key read failed: %s\n",
                          esp_err_to_name(err));
          }
          g_reportedKeyError = true;
        }
        vTaskDelay(pdMS_TO_TICKS(200));
        continue;
      }
    }

    if (WiFi.status() != WL_CONNECTED) {
      vTaskDelay(pdMS_TO_TICKS(200));
      continue;
    }

    if (!g_timeSynced) {
      if (!syncClock()) {
        vTaskDelay(pdMS_TO_TICKS(200));
        continue;
      }
      g_timeSynced = true;
    }

    if (!g_wsStarted) {
      if (!startWebsocket()) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        continue;
      }
    }

    vTaskDelay(pdMS_TO_TICKS(50));
  }
}
}  // namespace

void telemetryBegin() {
  g_identity = deviceIdentity();
  Serial.print("ESP ID: ");
  Serial.println(g_identity);
  if (xTaskCreate(telemetryTask, "telemetry", 8192, nullptr, 1, nullptr) !=
      pdPASS) {
    Serial.println("Telemetry task creation failed");
  }
}

void telemetryPublish(bool dhtOk, int16_t temperatureTenths,
                      int16_t humidityTenths, bool soilOk, int soilAdc,
                      int soilMoisture) {
  if (!g_authenticated.load()) {
    return;
  }
  const bool forced = g_publishNow.exchange(false);
  if (!forced && !importantChange(dhtOk, temperatureTenths, humidityTenths,
                                  soilOk, soilMoisture)) {
    return;
  }

  char t[20] = "null";
  char h[20] = "null";
  char s[20] = "null";
  char m[20] = "null";
  if (dhtOk) {
    const int magnitude =
        temperatureTenths < 0 ? -temperatureTenths : temperatureTenths;
    snprintf(t, sizeof(t), "%s%d.%d", temperatureTenths < 0 ? "-" : "",
             magnitude / 10, magnitude % 10);
    snprintf(h, sizeof(h), "%d.%d", humidityTenths / 10,
             humidityTenths % 10);
  }
  if (soilOk) {
    snprintf(s, sizeof(s), "%d", soilAdc);
    snprintf(m, sizeof(m), "%d", soilMoisture);
  }

  char payload[160];
  const int length = snprintf(
      payload, sizeof(payload),
      "{\"type\":\"readings\",\"temperature\":%s,\"humidity\":%s,"
      "\"soilAdc\":%s,\"soilMoisture\":%s}",
      t, h, s, m);
  if (length <= 0 || length >= static_cast<int>(sizeof(payload))) {
    return;
  }
  const uint32_t now = millis();
  if (g_hasSent && now - g_lastSendMs < 1000) {
    g_publishNow.store(true);
    return;
  }
  if (g_wsClient == nullptr ||
      esp_websocket_client_send_text(g_wsClient, payload, length,
                                     pdMS_TO_TICKS(1000)) != length) {
    if (forced) {
      g_publishNow.store(true);
    }
    Serial.println("Telemetry publish failed");
    return;
  }

  g_hasSent = true;
  g_lastSendMs = now;
  g_haveLastSample = true;
  g_lastDhtOk = dhtOk;
  g_lastSoilOk = soilOk;
  if (dhtOk) {
    g_lastTemperatureTenths = temperatureTenths;
    g_lastHumidityTenths = humidityTenths;
  }
  if (soilOk) {
    g_lastSoilMoisture = soilMoisture;
  }
}
