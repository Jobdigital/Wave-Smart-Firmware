#ifndef BLE_PROVISIONING_H
#define BLE_PROVISIONING_H

#include <esp_err.h>

esp_err_t bleProvisioningStart();
esp_err_t bleProvisioningStop();
bool bleProvisioningActive();

#endif
