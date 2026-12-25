#pragma once
#include <stdint.h>
#define ESP_LOGW(t, ...) ((void)(t))
int64_t esp_timer_get_time(void);
