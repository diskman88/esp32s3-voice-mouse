#pragma once

#include <stdint.h>

typedef struct {
    uint8_t buttons;
    int8_t x;
    int8_t y;
    int8_t wheel;
} remote_report_t;

void remote_input_init(void);
void remote_input_reset(void);
remote_report_t remote_input_poll(void);
