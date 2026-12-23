#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
typedef int esp_err_t;
enum { ESP_OK = 0, ESP_FAIL = -1, ESP_ERR_NOT_FOUND = 0x105, ESP_ERR_TIMEOUT = 0x107, ESP_ERR_OTA_VALIDATE_FAILED = 0x1503, ESP_ERR_HTTPS_OTA_IN_PROGRESS = 0x9001 };
#define esp_err_to_name(e) ((e) == ESP_FAIL ? "ESP_FAIL" : "outro")
typedef struct { const char *url; void *crt_bundle_attach; int timeout_ms, buffer_size, buffer_size_tx; bool keep_alive_enable; int max_redirection_count; } esp_http_client_config_t;
typedef struct { const esp_http_client_config_t *http_config; bool ota_resumption; size_t ota_image_bytes_written; } esp_https_ota_config_t;
typedef void *esp_https_ota_handle_t;
#define esp_crt_bundle_attach NULL
esp_err_t esp_https_ota_begin(const esp_https_ota_config_t *, esp_https_ota_handle_t *);
esp_err_t esp_https_ota_perform(esp_https_ota_handle_t);
esp_err_t esp_https_ota_finish(esp_https_ota_handle_t);
esp_err_t esp_https_ota_abort(esp_https_ota_handle_t);
int esp_https_ota_get_status_code(esp_https_ota_handle_t);
int esp_https_ota_get_image_size(esp_https_ota_handle_t);
int esp_https_ota_get_image_len_read(esp_https_ota_handle_t);
bool esp_https_ota_is_complete_data_received(esp_https_ota_handle_t);
typedef int esp_ota_handle_t; typedef int esp_partition_t; typedef int esp_ota_img_states_t;
enum { OTA_WITH_SEQUENTIAL_WRITES, ESP_OTA_IMG_PENDING_VERIFY };
#define esp_ota_get_next_update_partition(x) NULL
#define esp_ota_get_running_partition() NULL
#define esp_ota_begin(p, s, h) ((void)(p), *(h) = 0)
#define esp_ota_write(h, d, n) 0
#define esp_ota_end(h) 0
#define esp_ota_abort(h) ((void)0)
#define esp_ota_set_boot_partition(p) 0
#define esp_ota_get_state_partition(p, s) ((void)(p), *(s) = 0)
#define esp_ota_mark_app_valid_cancel_rollback() ((void)0)
typedef struct { char *valuestring; } cJSON;
cJSON *cJSON_Parse(const char *); cJSON *cJSON_GetObjectItem(cJSON *, const char *); void cJSON_Delete(cJSON *);
#define cJSON_IsString(t) ((t) != NULL)
typedef uint32_t TickType_t;
#define pdMS_TO_TICKS(x) (x)
#define xTaskGetTickCount() 0
#define xTaskCreate(f, ...) ((void)(f))
void vTaskDelay(int); void esp_restart(void); int64_t esp_timer_get_time(void);
