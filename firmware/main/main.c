#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "esp_board_manager_includes.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

enum {
    SAMPLE_RATE = 16000,
    CHANNELS = 2,
    FRAME_BYTES = CHANNELS * sizeof(int16_t),
    PCM_BYTES = 3 * SAMPLE_RATE * FRAME_BYTES,
    CHUNK_BYTES = SAMPLE_RATE * FRAME_BYTES / 50,
};

static const char *TAG = "board_audio";

static void export_wav(const uint8_t *pcm)
{
    /* PCM WAV, 16 kHz, 16 bits, two interleaved microphone channels. */
    const uint8_t header[] = {
        'R', 'I', 'F', 'F', (PCM_BYTES + 36) & 255, ((PCM_BYTES + 36) >> 8) & 255,
        (PCM_BYTES + 36) >> 16, 0, 'W', 'A', 'V', 'E',
        'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, CHANNELS, 0,
        SAMPLE_RATE & 255, SAMPLE_RATE >> 8, 0, 0,
        (SAMPLE_RATE * FRAME_BYTES) & 255, (SAMPLE_RATE * FRAME_BYTES) >> 8, 0, 0,
        FRAME_BYTES, 0, 16, 0, 'd', 'a', 't', 'a',
        PCM_BYTES & 255, (PCM_BYTES >> 8) & 255, PCM_BYTES >> 16, 0,
    };
    const char hex[] = "0123456789abcdef";
    puts("WAV_BEGIN");
    for (size_t offset = 0; offset < sizeof(header) + PCM_BYTES;) {
        char line[129];
        size_t used = 0;
        while (used < sizeof(line) - 1 && offset < sizeof(header) + PCM_BYTES) {
            uint8_t byte = offset < sizeof(header) ? header[offset] : pcm[offset - sizeof(header)];
            line[used++] = hex[byte >> 4];
            line[used++] = hex[byte & 15];
            ++offset;
        }
        line[used] = '\0';
        puts(line);
    }
    puts("WAV_END");
    fflush(stdout);
}

void app_main(void)
{
    esp_err_t err = esp_board_manager_init_device_by_name(ESP_BOARD_DEVICE_NAME_AUDIO_ADC);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Audio ADC initialization failed: %s", esp_err_to_name(err));
        return;
    }

    dev_audio_codec_handles_t *adc = NULL;
    uint8_t *pcm = NULL;
    err = esp_board_manager_get_device_handle(ESP_BOARD_DEVICE_NAME_AUDIO_ADC, (void **)&adc);
    if (err != ESP_OK || !adc || !adc->codec_dev) {
        ESP_LOGE(TAG, "Audio ADC handle unavailable");
        goto cleanup;
    }

    pcm = malloc(PCM_BYTES);
    if (!pcm) {
        ESP_LOGE(TAG, "Cannot allocate %d bytes for recording", PCM_BYTES);
        goto cleanup;
    }

    esp_codec_dev_sample_info_t format = {
        .sample_rate = SAMPLE_RATE,
        .channel = CHANNELS,
        .bits_per_sample = 16,
    };
    int result = esp_codec_dev_open(adc->codec_dev, &format);
    if (result != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "Codec open failed: %d", result);
        goto cleanup;
    }

    esp_codec_dev_set_in_gain(adc->codec_dev, 24);
    ESP_LOGI(TAG, "Recording in two seconds");
    vTaskDelay(pdMS_TO_TICKS(2000));
    /* Discard buffered frames from before the countdown. */
    for (size_t offset = 0; offset < SAMPLE_RATE * FRAME_BYTES / 5; offset += CHUNK_BYTES) {
        result = esp_codec_dev_read(adc->codec_dev, pcm, CHUNK_BYTES);
        if (result != ESP_CODEC_DEV_OK) {
            break;
        }
    }
    for (size_t offset = 0; offset < PCM_BYTES && result == ESP_CODEC_DEV_OK; offset += CHUNK_BYTES) {
        result = esp_codec_dev_read(adc->codec_dev, pcm + offset, CHUNK_BYTES);
    }
    esp_codec_dev_close(adc->codec_dev);

    if (result == ESP_CODEC_DEV_OK) {
        export_wav(pcm);
    } else {
        ESP_LOGE(TAG, "Codec read failed: %d", result);
    }

cleanup:
    free(pcm);
    esp_board_manager_deinit_device_by_name(ESP_BOARD_DEVICE_NAME_AUDIO_ADC);
}
