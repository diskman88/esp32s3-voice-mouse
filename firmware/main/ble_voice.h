#pragma once

#include <stdbool.h>

#include "esp_gatts_api.h"

void ble_voice_init(void);
void ble_voice_start_service(void);
void ble_voice_gatts_event(esp_gatts_cb_event_t event, esp_gatt_if_t interface,
                         esp_ble_gatts_cb_param_t *param);
void ble_voice_start_recording(void);
void ble_voice_stop_recording(void);
