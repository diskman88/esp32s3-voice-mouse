#include "remote_input.h"
#include "ble_voice.h"

#include <math.h>
#include <stdbool.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/touch_sens.h"
#include "esp_check.h"
#include "esp_timer.h"

enum { TOUCH_Y, TOUCH_O, TOUCH_COUNT };

enum {
    BUTTON_A = GPIO_NUM_0,
    BUTTON_B = GPIO_NUM_46,
    IMU_ADDRESS = 0x6b,
    IMU_WHO_AM_I = 0x00,
    IMU_AX_L = 0x35,
    IMU_TIMEOUT_MS = 10,
    SCROLL_UP = 1 << TOUCH_Y,
    SCROLL_DOWN = 1 << TOUCH_O,
    LEFT_BUTTON = 1 << 0,
    RECORD_BUTTON = 1 << 2,
};

static const char *TAG = "remote_input";
static const int touch_channels[TOUCH_COUNT] = {[TOUCH_Y] = 10, [TOUCH_O] = 13};
static i2c_master_dev_handle_t imu;
static touch_channel_handle_t touch[TOUCH_COUNT];
static float baseline[TOUCH_COUNT];
static uint8_t touch_state;
static uint8_t buttons, previous_raw_buttons;
static uint8_t previous_buttons;
static bool capture_held;
static uint8_t held_buttons, held_touch;
static int wheel_direction;
static int64_t next_scroll;
static int64_t previous_sample;
static float subpixel[2];
static float bias[3], bias_sum[3];
static float still_reference[3];
static unsigned still_samples;
static bool calibrated;
static bool bias_ready;

static esp_err_t init_imu(void)
{
    const i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .scl_io_num = GPIO_NUM_43,
        .sda_io_num = GPIO_NUM_44,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
    };
    const i2c_device_config_t device_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = IMU_ADDRESS,
        .scl_speed_hz = 400000,
    };
    i2c_master_bus_handle_t bus;
    if (i2c_master_get_bus_handle(I2C_NUM_0, &bus) != ESP_OK) {
        ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_cfg, &bus), TAG, "IMU bus");
    }
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(bus, &device_cfg, &imu), TAG, "IMU device");

    uint8_t reg = IMU_WHO_AM_I, id = 0;
    ESP_RETURN_ON_ERROR(i2c_master_transmit_receive(imu, &reg, 1, &id, 1, IMU_TIMEOUT_MS), TAG, "WHO_AM_I");
    ESP_RETURN_ON_FALSE(id == 0x05, ESP_ERR_NOT_FOUND, TAG, "Unexpected WHO_AM_I 0x%02x", id);
    static const uint8_t settings[][2] = {
        {0x08, 0x00}, // Disable accelerometer and gyro while configuring
        {0x02, 0x40}, // Auto-increment register address
        {0x03, 0x13}, // Accelerometer +/-4 g, normal ODR
        {0x04, 0x43}, // Gyroscope +/-256 dps, normal ODR
        {0x06, 0x55}, // Low-pass filter both sensors
        {0x08, 0x03}, // Enable accelerometer and gyro
    };
    for (size_t i = 0; i < sizeof(settings) / sizeof(settings[0]); ++i) {
        ESP_RETURN_ON_ERROR(i2c_master_transmit(imu, settings[i], sizeof(settings[i]), IMU_TIMEOUT_MS), TAG, "IMU setup");
    }
    ESP_LOGI(TAG, "QMI8658 found at 0x%02x, WHO_AM_I=0x%02x", IMU_ADDRESS, id);
    return ESP_OK;
}

static esp_err_t init_touch(void)
{
    touch_sensor_sample_config_t sample_cfg =
        TOUCH_SENSOR_V2_DEFAULT_SAMPLE_CONFIG(500, TOUCH_VOLT_LIM_L_0V5, TOUCH_VOLT_LIM_H_2V2);
    touch_sensor_config_t cfg = TOUCH_SENSOR_DEFAULT_BASIC_CONFIG(1, &sample_cfg);
    touch_sensor_handle_t sensor;
    ESP_RETURN_ON_ERROR(touch_sensor_new_controller(&cfg, &sensor), TAG, "Touch controller");
    const touch_channel_config_t channel_cfg = {
        .active_thresh = {100},
        .charge_speed = TOUCH_CHARGE_SPEED_7,
        .init_charge_volt = TOUCH_INIT_CHARGE_VOLT_DEFAULT,
    };
    for (int i = 0; i < TOUCH_COUNT; ++i) {
        ESP_RETURN_ON_ERROR(touch_sensor_new_channel(sensor, touch_channels[i], &channel_cfg, &touch[i]),
                            TAG, "Touch channel");
    }
    const touch_sensor_filter_config_t filter = TOUCH_SENSOR_DEFAULT_FILTER_CONFIG();
    ESP_RETURN_ON_ERROR(touch_sensor_config_filter(sensor, &filter), TAG, "Touch filter");
    ESP_RETURN_ON_ERROR(touch_sensor_enable(sensor), TAG, "Touch enable");
    for (int i = 0; i < 4; ++i) {
        ESP_RETURN_ON_ERROR(touch_sensor_trigger_oneshot_scanning(sensor, 1000), TAG, "Touch baseline scan");
    }
    for (int i = 0; i < TOUCH_COUNT; ++i) {
        uint32_t raw;
        ESP_RETURN_ON_ERROR(touch_channel_read_data(touch[i], TOUCH_CHAN_DATA_TYPE_SMOOTH, &raw), TAG, "Touch baseline");
        baseline[i] = raw;
        ESP_LOGI(TAG, "Touch %c GPIO%d baseline=%lu", "YO"[i], touch_channels[i], (unsigned long)raw);
    }
    return touch_sensor_start_continuous_scanning(sensor);
}

void remote_input_init(void)
{
    const gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << BUTTON_A) | (1ULL << BUTTON_B),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&cfg));
    if (init_imu() != ESP_OK) {
        imu = NULL;
        ESP_LOGE(TAG, "Motion unavailable");
    }
    if (init_touch() != ESP_OK) {
        for (int i = 0; i < TOUCH_COUNT; ++i) {
            touch[i] = NULL;
        }
        ESP_LOGE(TAG, "Touch controls unavailable");
    }
}

static uint8_t read_touch(void)
{
    uint8_t state = 0;
    for (int i = 0; i < TOUCH_COUNT && touch[i]; ++i) {
        uint32_t raw;
        if (touch_channel_read_data(touch[i], TOUCH_CHAN_DATA_TYPE_SMOOTH, &raw) != ESP_OK || !raw) {
            continue;
        }
        if (baseline[i] == 0) {
            baseline[i] = raw;
        }
        unsigned bit = 1U << i;
        float threshold = (touch_state & bit) ? 1.012f : 1.025f;
        if (raw > baseline[i] * threshold) {
            state |= bit;
        } else {
            baseline[i] += (raw - baseline[i]) * 0.004f;
        }
    }
    if (state != touch_state) {
        ESP_LOGD(TAG, "Touch mask 0x%02x", state);
    }
    touch_state = state;
    return state;
}

static int8_t pointer_delta(float rate, float scale, float *rest)
{
    if (fabsf(rate) < 1.5f) {
        *rest = 0;
        return 0;
    }
    float motion = rate * scale + *rest;
    int8_t whole = (int8_t)fmaxf(-127.0f, fminf(127.0f, motion));
    *rest = fabsf(motion) <= 127.0f ? motion - whole : 0;
    return whole;
}

static void read_motion(int64_t now, remote_report_t *report)
{
    float seconds = fminf((now - previous_sample) * 0.000001f, 0.025f);
    previous_sample = now;
    uint8_t reg = IMU_AX_L, data[12];
    if (!imu || i2c_master_transmit_receive(imu, &reg, 1, data, sizeof(data), IMU_TIMEOUT_MS) != ESP_OK) {
        subpixel[0] = subpixel[1] = 0;
        return;
    }
    float accel_squared = 0;
    float gyro[3];
    bool still = true;
    for (int i = 0; i < 3; ++i) {
        int16_t a = (int16_t)(data[i * 2] | (data[i * 2 + 1] << 8));
        int16_t g = (int16_t)(data[6 + i * 2] | (data[7 + i * 2] << 8));
        float accel = a / 8192.0f;
        accel_squared += accel * accel;
        gyro[i] = g / 128.0f;
        // A stable raw rate can have substantial factory zero offset.
        still &= fabsf(gyro[i] - bias[i]) < (calibrated ? 5.0f : 40.0f);
        if (still_samples == 0) {
            still_reference[i] = gyro[i];
        }
        still &= fabsf(gyro[i] - still_reference[i]) < 2.5f;
    }
    if (!bias_ready && accel_squared > 0.65f && accel_squared < 1.35f) {
        for (int i = 0; i < 3; ++i) {
            if (fabsf(gyro[i]) < 40.0f) {
                bias[i] = gyro[i];
            }
        }
        bias_ready = true;
    }
    if (still && accel_squared > 0.81f && accel_squared < 1.21f) {
        for (int i = 0; i < 3; ++i) {
            bias_sum[i] += gyro[i];
        }
        if (++still_samples == 45) {
            for (int i = 0; i < 3; ++i) {
                bias[i] = bias_sum[i] / still_samples;
                bias_sum[i] = 0;
            }
            still_samples = 0;
            if (!calibrated) {
                ESP_LOGI(TAG, "Gyroscope calibrated");
            }
            calibrated = true;
        }
    } else {
        still_samples = 0;
        bias_sum[0] = bias_sum[1] = bias_sum[2] = 0;
    }
    float scale = seconds * 13.0f;
    report->x = pointer_delta(gyro[0] - bias[0], scale, &subpixel[0]);
    report->y = pointer_delta(gyro[1] - bias[1], scale, &subpixel[1]);
}

void remote_input_reset(void)
{
    capture_held = true;
    ble_voice_stop_recording();
    wheel_direction = 0;
    subpixel[0] = subpixel[1] = 0;
}

remote_report_t remote_input_poll(void)
{
    uint8_t raw = (gpio_get_level(BUTTON_A) ? 0 : LEFT_BUTTON) |
                  (gpio_get_level(BUTTON_B) ? 0 : RECORD_BUTTON);
    uint8_t stable = (uint8_t)~(raw ^ previous_raw_buttons);
    buttons = (buttons & ~stable) | (raw & stable);
    previous_raw_buttons = raw;

    uint8_t touched = read_touch();
    if (capture_held) {
        held_buttons = raw | buttons;
        held_touch = touched;
        capture_held = false;
    }
    held_buttons &= raw | buttons;
    uint8_t active_buttons = buttons & ~held_buttons;
    uint8_t pressed_buttons = active_buttons & ~previous_buttons;
    uint8_t released_buttons = previous_buttons & ~active_buttons;
    previous_buttons = active_buttons;
    held_touch &= touched;
    touched &= ~held_touch;

    remote_report_t report = {0};
    int64_t now = esp_timer_get_time();
    if (pressed_buttons & RECORD_BUTTON) {
        ble_voice_start_recording();
    } else if (released_buttons & RECORD_BUTTON) {
        ble_voice_stop_recording();
    }
    read_motion(now, &report);
    report.buttons = active_buttons & LEFT_BUTTON;
    int direction = !!(touched & SCROLL_UP) - !!(touched & SCROLL_DOWN);
    if (direction && (direction != wheel_direction || now >= next_scroll)) {
        report.wheel = direction;
        next_scroll = now + (direction != wheel_direction ? 350000 : 100000);
    }
    wheel_direction = direction;
    return report;
}
