#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#define RTC_NOINIT_ATTR
#define ESP_LOGW(t, ...) ((void)(t))
#define ESP_OK 0
typedef enum { ESP_RST_UNKNOWN, ESP_RST_POWERON, ESP_RST_EXT, ESP_RST_SW, ESP_RST_PANIC, ESP_RST_INT_WDT, ESP_RST_TASK_WDT, ESP_RST_WDT, ESP_RST_DEEPSLEEP, ESP_RST_BROWNOUT, ESP_RST_SDIO, ESP_RST_USB, ESP_RST_JTAG, ESP_RST_EFUSE, ESP_RST_PWR_GLITCH, ESP_RST_CPU_LOCKUP } esp_reset_reason_t;
esp_reset_reason_t esp_reset_reason(void);
typedef struct { int core; const char *reason; const void *addr; } panic_info_t;
extern bool g_panic_abort; extern char *g_panic_abort_details;
typedef const char *TaskHandle_t;
#define xTaskGetCurrentTaskHandleForCore(c) "radar_net"
#define pcTaskGetName(t) (t)
#define MALLOC_CAP_INTERNAL 1
#define MALLOC_CAP_DMA 2
#define heap_caps_get_minimum_free_size(c) (41 * 1024)
#define heap_caps_get_largest_free_block(c) (30 * 1024)
int64_t esp_timer_get_time(void);
typedef int nvs_handle_t;
enum { NVS_READWRITE };
#define nvs_open(a, b, h) (*(h) = 0)
int nvs_get_blob(int h, const char *k, void *p, size_t *n);
int nvs_set_blob(int h, const char *k, const void *p, size_t n);
#define nvs_commit(h) ((void)0)
#define nvs_close(h) ((void)0)
