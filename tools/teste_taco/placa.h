#pragma once
// placa simulada: só o que main/taco.c usa
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_OK 0
typedef int nvs_handle_t; typedef int SemaphoreHandle_t;
enum { NVS_READWRITE, NVS_READONLY };
#define nvs_open(a, b, h) (*(h) = 0, 1)
#define nvs_set_blob(h, k, p, n) ((void)(p), (void)(n))
#define nvs_get_blob(h, k, p, n) ((void)(p), (void)(n), 1)
#define nvs_erase_key(h, k) ((void)0)
#define nvs_commit(h) ((void)0)
#define nvs_close(h) ((void)0)
typedef struct { size_t size; } esp_partition_t;
enum { ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY };
#define esp_partition_find_first(a, b, c) NULL
#define esp_partition_read(a, o, p, n) ((void)(p), 1)
#define esp_partition_write(a, o, p, n) ((void)(p), 1)
#define esp_partition_erase_range(a, o, n) 1
#define portMAX_DELAY 0
#define pdMS_TO_TICKS(x) (x)
#define xSemaphoreCreateMutex() 1
#define xSemaphoreTake(a, b) ((void)0)
#define xSemaphoreGive(a) ((void)0)
#define xTaskCreate(f, ...) ((void)(f))
int64_t esp_timer_get_time(void);
void vTaskDelay(int);
