#ifndef TELEMETRY_H
#define TELEMETRY_H

#include <Arduino.h>

void telemetryBegin();
void telemetryPublish(bool dhtOk, int16_t temperatureTenths,
                      int16_t humidityTenths, bool soilOk, int soilAdc,
                      int soilMoisture);

#endif
