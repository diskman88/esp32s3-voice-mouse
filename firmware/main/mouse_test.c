#include <stdatomic.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "esp_bt.h"
#include "esp_bt_main.h"
#include "esp_gap_ble_api.h"
#include "esp_gatts_api.h"
#include "esp_hidd.h"
#include "esp_hidd_gatts.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#ifdef VOICE_MOUSE_REMOTE
#include "ble_voice.h"
#include "remote_input.h"
#endif

enum {
    MOUSE_REPORT_ID = 1,
    TEST_BUTTON = GPIO_NUM_46,
};

#ifdef VOICE_MOUSE_REMOTE
static const char *TAG = "ble_remote";
static const char device_name[] = "mPython Remote";
enum { BUTTON_COUNT = 5 };
#else
static const char *TAG = "mouse_test";
static const char device_name[] = "ESP32-S3 Mouse";
enum { BUTTON_COUNT = 3 };
#endif
static esp_hidd_dev_t *hid_device;
/* Odd values identify active connections. Every link change invalidates a running test. */
static atomic_uint connection;

static const uint8_t mouse_descriptor[] = {
    0x05, 0x01,       // Generic Desktop
    0x09, 0x02,       // Mouse
    0xa1, 0x01,       // Application collection
    0x85, MOUSE_REPORT_ID,
    0x09, 0x01,       // Pointer
    0xa1, 0x00,       // Physical collection
    0x05, 0x09,       // Buttons
    0x19, 0x01, 0x29, BUTTON_COUNT,
    0x15, 0x00, 0x25, 0x01,
    0x75, 0x01, 0x95, BUTTON_COUNT,
    0x81, 0x02,       // Button bits
    0x75, 8 - BUTTON_COUNT, 0x95, 0x01,
    0x81, 0x03,       // Padding to one byte
    0x05, 0x01,
    0x09, 0x30, 0x09, 0x31, 0x09, 0x38, // X, Y, wheel
    0x15, 0x81, 0x25, 0x7f,
    0x75, 0x08, 0x95, 0x03,
    0x81, 0x06,       // Signed relative values
    0xc0, 0xc0,
};

static esp_hid_raw_report_map_t report_map = {
    .data = mouse_descriptor,
    .len = sizeof(mouse_descriptor),
};

static esp_hid_device_config_t hid_config = {
    .version = 0x0100,
    .device_name = device_name,
    .manufacturer_name = "ESP32-S3 Voice Mouse",
#ifdef VOICE_MOUSE_REMOTE
    .serial_number = "mpython-remote",
#else
    .serial_number = "HID-test",
#endif
    .report_maps = &report_map,
    .report_maps_len = 1,
};

/* Bluedroid takes a 128-bit UUID here and compresses Bluetooth SIG UUIDs over the air. */
static uint8_t hid_service[] = {
    0xfb, 0x34, 0x9b, 0x5f, 0x80, 0x00, 0x00, 0x80,
    0x00, 0x10, 0x00, 0x00, 0x12, 0x18, 0x00, 0x00,
};
static esp_ble_adv_data_t advertising_data = {
    .include_name = true,
    .appearance = ESP_HID_APPEARANCE_MOUSE,
    .service_uuid_len = sizeof(hid_service),
    .p_service_uuid = hid_service,
    .flag = ESP_BLE_ADV_FLAG_GEN_DISC | ESP_BLE_ADV_FLAG_BREDR_NOT_SPT,
};

static esp_ble_adv_params_t advertising_params = {
    .adv_int_min = 0x30,
    .adv_int_max = 0x60,
    .adv_type = ADV_TYPE_IND,
    .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
    .channel_map = ADV_CHNL_ALL,
    .adv_filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY,
};

static void start_advertising(void)
{
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_ble_gap_start_advertising(&advertising_params));
}

static void gap_event(esp_gap_ble_cb_event_t event, esp_ble_gap_cb_param_t *param)
{
    switch (event) {
    case ESP_GAP_BLE_ADV_DATA_SET_COMPLETE_EVT:
        if (param->adv_data_cmpl.status == ESP_BT_STATUS_SUCCESS) {
            start_advertising();
        } else {
            ESP_LOGE(TAG, "Advertising data status: %d", param->adv_data_cmpl.status);
        }
        break;
    case ESP_GAP_BLE_ADV_START_COMPLETE_EVT:
        if (param->adv_start_cmpl.status != ESP_BT_STATUS_SUCCESS) {
            ESP_LOGE(TAG, "Advertising start status: %d", param->adv_start_cmpl.status);
        } else {
            ESP_LOGI(TAG, "Advertising as %s", device_name);
        }
        break;
    case ESP_GAP_BLE_SEC_REQ_EVT:
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_ble_gap_security_rsp(param->ble_security.ble_req.bd_addr, true));
        break;
    case ESP_GAP_BLE_AUTH_CMPL_EVT:
        if (!param->ble_security.auth_cmpl.success) {
            ESP_LOGW(TAG, "Authentication failed: 0x%02x", param->ble_security.auth_cmpl.fail_reason);
        }
        break;
    default:
        break;
    }
}

static void hid_event(void *arg, esp_event_base_t base, int32_t event, void *data)
{
    switch (event) {
    case ESP_HIDD_START_EVENT:
#ifdef VOICE_MOUSE_REMOTE
        ble_voice_start_service();
#endif
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_ble_gap_config_adv_data(&advertising_data));
        break;
    case ESP_HIDD_CONNECT_EVENT:
        atomic_fetch_add(&connection, 1);
#ifdef VOICE_MOUSE_REMOTE
        ESP_LOGI(TAG, "Connected");
#else
        ESP_LOGI(TAG, "Connected. Press B after Windows finishes pairing.");
#endif
        break;
    case ESP_HIDD_DISCONNECT_EVENT:
        atomic_fetch_add(&connection, 1);
        ESP_LOGI(TAG, "Disconnected");
        start_advertising();
        break;
    default:
        break;
    }
}

#ifndef VOICE_MOUSE_REMOTE
static void send_test_reports(unsigned link, const int8_t reports[][4], size_t count)
{
    for (size_t index = 0; index < count; ++index) {
        if (atomic_load(&connection) != link) {
            return;
        }
        uint8_t report[] = {
            reports[index][0], reports[index][1], reports[index][2], reports[index][3],
        };
        esp_err_t err = esp_hidd_dev_input_set(hid_device, 0, MOUSE_REPORT_ID, report, sizeof(report));
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Report %u failed: %s", (unsigned)index, esp_err_to_name(err));
            uint8_t release[4] = {0};
            while (atomic_load(&connection) == link &&
                   esp_hidd_dev_input_set(hid_device, 0, MOUSE_REPORT_ID, release, sizeof(release)) != ESP_OK) {
                vTaskDelay(pdMS_TO_TICKS(100));
            }
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    ESP_LOGI(TAG, "Test sequence sent");
}

static void test_loop(void)
{
    static const struct {
        const char *name;
        size_t count;
        int8_t reports[4][4];
    } tests[] = {
        // Each report is button mask, relative X, relative Y, vertical wheel.
        {"move", 1, {{0, 24, 12, 0}}},
        {"left click", 2, {{1, 0, 0, 0}, {0}}},
        {"right click", 2, {{2, 0, 0, 0}, {0}}},
        {"drag", 4, {{1, 0, 0, 0}, {1, 20, 0, 0}, {1, 20, 0, 0}, {0}}},
        {"scroll", 2, {{0, 0, 0, -1}, {0, 0, 0, 1}}},
    };
    const gpio_config_t button_config = {
        .pin_bit_mask = 1ULL << TEST_BUTTON,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&button_config));
    bool released = false;
    unsigned test_link = 0;
    size_t next_test = 0;
    for (;;) {
        bool pressed = gpio_get_level(TEST_BUTTON) == 0;
        vTaskDelay(pdMS_TO_TICKS(30));
        if (pressed != (gpio_get_level(TEST_BUTTON) == 0)) {
            continue;
        }
        if (pressed && released) {
            unsigned link = atomic_load(&connection);
            if (link & 1U) {
                if (test_link != link) {
                    test_link = link;
                    next_test = 0;
                }
                ESP_LOGI(TAG, "Testing %s", tests[next_test].name);
                send_test_reports(link, tests[next_test].reports, tests[next_test].count);
                next_test = (next_test + 1) % (sizeof(tests) / sizeof(tests[0]));
            }
        }
        released = !pressed;
    }
}
#else
static void remote_loop(void)
{
    unsigned previous_link = 0;
    uint8_t sent_buttons = 0xff; // Send a neutral report at the start of each connection.
    for (;;) {
        unsigned link = atomic_load(&connection);
        if (link != previous_link) {
            remote_input_reset();
            sent_buttons = 0xff;
            previous_link = link;
        }
        remote_report_t input = remote_input_poll();
        if ((link & 1U) && atomic_load(&connection) == link &&
            (sent_buttons != input.buttons || input.x || input.y || input.wheel)) {
            uint8_t report[] = {input.buttons, (uint8_t)input.x, (uint8_t)input.y, (uint8_t)input.wheel};
            if (esp_hidd_dev_input_set(hid_device, 0, MOUSE_REPORT_ID, report, sizeof(report)) == ESP_OK) {
                sent_buttons = input.buttons;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
#endif

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    esp_bt_controller_config_t controller_config = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_bt_controller_init(&controller_config));
    ESP_ERROR_CHECK(esp_bt_controller_enable(ESP_BT_MODE_BLE));
    ESP_ERROR_CHECK(esp_bluedroid_init());
    ESP_ERROR_CHECK(esp_bluedroid_enable());
    ESP_ERROR_CHECK(esp_ble_gap_register_callback(gap_event));
#ifdef VOICE_MOUSE_REMOTE
    ESP_ERROR_CHECK(esp_ble_gatts_register_callback(ble_voice_gatts_event));
    ble_voice_init();
#else
    ESP_ERROR_CHECK(esp_ble_gatts_register_callback(esp_hidd_gatts_event_handler));
#endif

    uint8_t auth = ESP_LE_AUTH_REQ_SC_BOND;
    uint8_t io = ESP_IO_CAP_NONE;
    uint8_t key_mask = ESP_BLE_ENC_KEY_MASK | ESP_BLE_ID_KEY_MASK;
    ESP_ERROR_CHECK(esp_ble_gap_set_security_param(ESP_BLE_SM_AUTHEN_REQ_MODE, &auth, sizeof(auth)));
    ESP_ERROR_CHECK(esp_ble_gap_set_security_param(ESP_BLE_SM_IOCAP_MODE, &io, sizeof(io)));
    ESP_ERROR_CHECK(esp_ble_gap_set_security_param(ESP_BLE_SM_SET_INIT_KEY, &key_mask, sizeof(key_mask)));
    ESP_ERROR_CHECK(esp_ble_gap_set_security_param(ESP_BLE_SM_SET_RSP_KEY, &key_mask, sizeof(key_mask)));
    ESP_ERROR_CHECK(esp_ble_gap_set_device_name(device_name));
    ESP_ERROR_CHECK(esp_hidd_dev_init(&hid_config, ESP_HID_TRANSPORT_BLE, hid_event, &hid_device));
    ESP_ERROR_CHECK(esp_hidd_dev_battery_set(hid_device, 100));
#ifdef VOICE_MOUSE_REMOTE
    remote_input_init();
    remote_loop();
#else
    test_loop();
#endif
}
