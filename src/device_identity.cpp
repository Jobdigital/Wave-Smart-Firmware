#include "device_identity.h"

#include <Arduino.h>
#include <stdio.h>

namespace {
char s_identity[13];
bool s_initialized = false;
}  // namespace

const char* deviceIdentity() {
  if (!s_initialized) {
    const uint64_t mac = ESP.getEfuseMac();
    snprintf(s_identity, sizeof(s_identity), "%02X%02X%02X%02X%02X%02X",
             static_cast<unsigned>((mac >> 40) & 0xFF),
             static_cast<unsigned>((mac >> 32) & 0xFF),
             static_cast<unsigned>((mac >> 24) & 0xFF),
             static_cast<unsigned>((mac >> 16) & 0xFF),
             static_cast<unsigned>((mac >> 8) & 0xFF),
             static_cast<unsigned>(mac & 0xFF));
    s_initialized = true;
  }
  return s_identity;
}
