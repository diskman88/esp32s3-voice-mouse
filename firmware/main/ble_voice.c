#include "ble_voice.h"

#include <stdatomic.h>
#include <stdint.h>

#include "esp_board_manager_includes.h"
#include "esp_gatt_common_api.h"
#include "esp_hidd_gatts.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

enum {
    VOICE_APP = 0x42,
    VERSION = 1,
    END_FRAME = 1,
    START_FRAME = 2,
    SAMPLE_RATE = 16000,
    SAMPLES = 320,
    WARMUP_FRAMES = 5,
    HEADER_BYTES = 6,
    FRAME_BYTES = HEADER_BYTES + 4 + SAMPLES / 2,
};
enum { SERVICE, DECLARATION, STREAM, SUBSCRIPTION, ATTRIBUTE_COUNT };

static const char *TAG = "ble_voice";
static esp_codec_dev_handle_t codec;
static uint16_t handles[ATTRIBUTE_COUNT];
static esp_gatt_if_t voice_interface = ESP_GATT_IF_NONE;
static atomic_uint link;
static atomic_uint connection_id;
static atomic_uint mtu = 23;
static atomic_bool subscribed;
// Each press gets a new odd value. Releasing clears its low bit.
static atomic_uint recording_request;

static uint16_t primary_service = ESP_GATT_UUID_PRI_SERVICE;
static uint16_t declaration = ESP_GATT_UUID_CHAR_DECLARE;
static uint16_t subscription = ESP_GATT_UUID_CHAR_CLIENT_CONFIG;
static uint8_t properties = ESP_GATT_CHAR_PROP_BIT_READ | ESP_GATT_CHAR_PROP_BIT_NOTIFY;
static uint8_t service_uuid[] = {0x02, 0xf3, 0x42, 0xab, 0xda, 0xb1, 0x4e, 0x9c, 0xdd, 0x4d, 0x75, 0x83, 0x00, 0x00, 0x67, 0x55};
static uint8_t stream_uuid[] = {0x02, 0xf3, 0x42, 0xab, 0xda, 0xb1, 0x4e, 0x9c, 0xdd, 0x4d, 0x75, 0x83, 0x01, 0x00, 0x67, 0x55};
/* version, codec (IMA ADPCM), sample rate LE, samples per frame LE */
static uint8_t format[] = {VERSION, 1, 0x80, 0x3e, 0x40, 0x01};
static uint8_t cccd[] = {0, 0};

static const esp_gatts_attr_db_t attributes[] = {
    {{ESP_GATT_AUTO_RSP}, {2, (uint8_t *)&primary_service, ESP_GATT_PERM_READ,
                          sizeof(service_uuid), sizeof(service_uuid), service_uuid}},
    {{ESP_GATT_AUTO_RSP}, {2, (uint8_t *)&declaration, ESP_GATT_PERM_READ, 1, 1, &properties}},
    {{ESP_GATT_AUTO_RSP}, {16, stream_uuid, ESP_GATT_PERM_READ_ENCRYPTED,
                          FRAME_BYTES, sizeof(format), format}},
    {{ESP_GATT_AUTO_RSP}, {2, (uint8_t *)&subscription, ESP_GATT_PERM_READ | ESP_GATT_PERM_WRITE_ENCRYPTED,
                          sizeof(cccd), sizeof(cccd), cccd}},
};

static const int step_table[] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31,
    34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
    157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658,
    724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499,
    2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630,
    9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086,
    29794, 32767,
};

static int clamp(int value, int min, int max)
{
    return value < min ? min : value > max ? max : value;
}

static void put_u16(uint8_t *out, uint16_t value)
{
    out[0] = value;
    out[1] = value >> 8;
}

typedef struct {
    float previous;
    float high_pass;
    float second_pass;
} voice_filter_t;

static void condition_audio(int16_t *stereo, voice_filter_t *filter)
{
    // Two 80 Hz high-pass stages remove the codec's slow startup ramp.
    const float pole = 0.96907f;
    for (unsigned i = 0; i < SAMPLES; ++i) {
        float sample = stereo[2 * i];
        float high_pass = pole * (filter->high_pass + sample - filter->previous);
        filter->second_pass = pole * (filter->second_pass + high_pass - filter->high_pass);
        filter->previous = sample;
        filter->high_pass = high_pass;
        stereo[2 * i] = clamp((int)(6.0f * filter->second_pass), -32768, 32767);
    }
}

static void encode_frame(const int16_t *stereo, uint8_t *out, int *index)
{
    static const int adjustments[] = {-1, -1, -1, -1, 2, 4, 6, 8};
    int predictor = stereo[0];
    put_u16(out, predictor);
    out[2] = *index;
    out[3] = 0;
    for (unsigned i = 0; i < SAMPLES - 1; ++i) {
        int step = step_table[*index];
        int delta = stereo[2 * (i + 1)] - predictor;
        unsigned code = delta < 0 ? 8 : 0;
        int magnitude = delta < 0 ? -delta : delta;
        int change = step >> 3;
        for (unsigned bit = 4; bit; bit >>= 1, step >>= 1) {
            if (magnitude >= step) {
                code |= bit;
                magnitude -= step;
                change += step;
            }
        }
        predictor = clamp(predictor + ((code & 8) ? -change : change), -32768, 32767);
        *index = clamp(*index + adjustments[code & 7], 0, 88);
        if (i & 1) {
            out[4 + i / 2] |= code << 4;
        } else {
            out[4 + i / 2] = code;
        }
    }
}

static bool notify(unsigned generation, uint8_t *packet, size_t length)
{
    if (atomic_load(&link) != generation || !atomic_load(&subscribed)) {
        return false;
    }
    unsigned conn = atomic_load(&connection_id);
    /* Leave room for HID and drop stale audio instead of building a backlog. */
    if (esp_ble_get_cur_sendable_packets_num(conn) < 2) {
        return false;
    }
    return esp_ble_gatts_send_indicate(voice_interface, conn, handles[STREAM],
                                     length, packet, false) == ESP_OK;
}

static void capture_task(void *unused)
{
    static int16_t samples[2 * SAMPLES];
    uint16_t session = 0;
    for (;;) {
        unsigned request = atomic_load(&recording_request);
        if ((request & 1U) && atomic_load(&subscribed)) {
            unsigned generation = atomic_load(&link);
            unsigned current_mtu = atomic_load(&mtu);
            if (current_mtu < FRAME_BYTES + 3) {
                ESP_LOGW(TAG, "ATT MTU %u too small, need %u", current_mtu, FRAME_BYTES + 3);
                atomic_compare_exchange_strong(&recording_request, &request, request & ~1U);
                continue;
            }
            esp_codec_dev_sample_info_t capture_format = {
                .sample_rate = SAMPLE_RATE, .channel = 2, .bits_per_sample = 16,
            };
            if (esp_codec_dev_open(codec, &capture_format) != ESP_CODEC_DEV_OK) {
                ESP_LOGE(TAG, "Cannot open microphone");
                atomic_compare_exchange_strong(&recording_request, &request, request & ~1U);
                continue;
            }
            esp_codec_dev_set_in_gain(codec, 24);
            uint16_t sequence = 0;
            unsigned dropped = 0;
            int index = 0;
            unsigned warmup = WARMUP_FRAMES;
            voice_filter_t filter = {0};
            uint8_t packet[FRAME_BYTES] = {VERSION, START_FRAME};
            put_u16(packet + 2, ++session);
            bool start_sent = false;
            while (atomic_load(&recording_request) == request &&
                   atomic_load(&link) == generation && atomic_load(&subscribed)) {
                if (!start_sent) {
                    packet[1] = START_FRAME;
                    put_u16(packet + 4, 0);
                    start_sent = notify(generation, packet, HEADER_BYTES);
                }
                if (esp_codec_dev_read(codec, samples, sizeof(samples)) != ESP_CODEC_DEV_OK) {
                    ESP_LOGW(TAG, "Microphone read failed");
                    atomic_compare_exchange_strong(&recording_request, &request, request & ~1U);
                    break;
                }
                if (warmup == WARMUP_FRAMES) {
                    filter.previous = samples[0];
                }
                condition_audio(samples, &filter);
                if (warmup) {
                    --warmup;
                    continue;
                }
                encode_frame(samples, packet + HEADER_BYTES, &index);
                packet[1] = 0;
                put_u16(packet + 4, sequence++);
                dropped += !notify(generation, packet, sizeof(packet));
            }
            esp_codec_dev_close(codec);
            packet[1] = END_FRAME;
            put_u16(packet + 4, sequence);
            for (int attempt = 0; attempt < 5 && atomic_load(&link) == generation; ++attempt) {
                if (notify(generation, packet, HEADER_BYTES) ||
                    (atomic_load(&recording_request) & 1U)) {
                    break;
                }
                vTaskDelay(pdMS_TO_TICKS(20));
            }
            ESP_LOGI(TAG, "Session %u: %u frames, %u dropped", session, sequence, dropped);
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

void ble_voice_stop_recording(void)
{
    atomic_fetch_and(&recording_request, ~1U);
}

void ble_voice_start_recording(void)
{
    if (atomic_load(&subscribed) && atomic_load(&mtu) >= FRAME_BYTES + 3) {
        unsigned request = atomic_load(&recording_request);
        if (!(request & 1U)) {
            atomic_compare_exchange_strong(&recording_request, &request, request + 3U);
        }
    } else {
        ESP_LOGW(TAG, "Start the Windows voice receiver before recording");
    }
}

void ble_voice_init(void)
{
    esp_err_t err = esp_board_manager_init_device_by_name(ESP_BOARD_DEVICE_NAME_AUDIO_ADC);
    dev_audio_codec_handles_t *adc = NULL;
    if (err == ESP_OK) {
        err = esp_board_manager_get_device_handle(ESP_BOARD_DEVICE_NAME_AUDIO_ADC, (void **)&adc);
    }
    if (err != ESP_OK || !adc || !adc->codec_dev) {
        ESP_LOGE(TAG, "Microphone unavailable: %s", esp_err_to_name(err));
        return;
    }
    codec = adc->codec_dev;
    if (xTaskCreate(capture_task, "voice_capture", 4096, NULL, 4, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Cannot start voice capture task");
        return;
    }
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_ble_gatt_set_local_mtu(247));
}

void ble_voice_start_service(void)
{
    if (codec) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_ble_gatts_app_register(VOICE_APP));
    }
}

void ble_voice_gatts_event(esp_gatts_cb_event_t event, esp_gatt_if_t interface,
                         esp_ble_gatts_cb_param_t *param)
{
    if (event == ESP_GATTS_REG_EVT && param->reg.app_id == VOICE_APP) {
        if (param->reg.status == ESP_GATT_OK) {
            voice_interface = interface;
            ESP_ERROR_CHECK_WITHOUT_ABORT(esp_ble_gatts_create_attr_tab(attributes, interface,
                                                                      sizeof(attributes) / sizeof(attributes[0]), 0));
        } else {
            ESP_LOGE(TAG, "Voice GATT registration status %u", param->reg.status);
        }
        return;
    }
    if (interface != voice_interface || interface == ESP_GATT_IF_NONE) {
        esp_hidd_gatts_event_handler(event, interface, param);
        if (interface != ESP_GATT_IF_NONE) {
            return;
        }
    }
    switch (event) {
    case ESP_GATTS_CREAT_ATTR_TAB_EVT:
        if (param->add_attr_tab.status == ESP_GATT_OK && param->add_attr_tab.num_handle == ATTRIBUTE_COUNT) {
            for (unsigned i = 0; i < ATTRIBUTE_COUNT; ++i) {
                handles[i] = param->add_attr_tab.handles[i];
            }
            ESP_ERROR_CHECK_WITHOUT_ABORT(esp_ble_gatts_start_service(handles[SERVICE]));
        } else {
            ESP_LOGE(TAG, "Voice attribute table status %u, handles %u",
                     param->add_attr_tab.status, param->add_attr_tab.num_handle);
        }
        break;
    case ESP_GATTS_START_EVT:
        ESP_LOGI(TAG, "Voice GATT service status %u, handle %u", param->start.status, param->start.service_handle);
        break;
    case ESP_GATTS_CONNECT_EVT:
        atomic_store(&mtu, 23);
        atomic_store(&connection_id, param->connect.conn_id);
        break;
    case ESP_GATTS_DISCONNECT_EVT:
        atomic_store(&subscribed, false);
        ble_voice_stop_recording();
        atomic_fetch_add(&link, 1);
        break;
    case ESP_GATTS_MTU_EVT:
        atomic_store(&mtu, param->mtu.mtu);
        ESP_LOGI(TAG, "ATT MTU %u", param->mtu.mtu);
        break;
    case ESP_GATTS_WRITE_EVT:
        if (param->write.handle == handles[SUBSCRIPTION] && param->write.len == 2 && !param->write.is_prep) {
            bool enabled = param->write.value[0] == 1 && param->write.value[1] == 0;
            atomic_store(&subscribed, enabled);
            if (!enabled) {
                ble_voice_stop_recording();
            }
            ESP_LOGI(TAG, "Audio notifications %s", enabled ? "enabled" : "disabled");
        }
        break;
    default:
        break;
    }
}
