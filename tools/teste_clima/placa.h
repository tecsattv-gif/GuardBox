#pragma once
#include <stdint.h>
#define ESP_LOGW(t, ...) ((void)(t))
#define pdMS_TO_TICKS(x) (x)
#define xTaskCreate(f, ...) ((void)(f))
void vTaskDelay(int);
int64_t esp_timer_get_time(void);
