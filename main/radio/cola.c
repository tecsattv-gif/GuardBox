// Liga a rádio ao GuardBox: definições, Wi-Fi, tarefas e a proteção contra reinícios.
#include "comum.h"
#include "../audio.h"
#include "../wifi.h"
#include "../ota.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "nvs_flash.h"
#include <string.h>

#define TAG "radionet"
volatile bool g_wifi;
static bool s_ok, s_sozinha, s_bt, s_segura;

int num_ler(const char *k, int p)
{
    nvs_handle_t h;
    int32_t v = p;
    if (nvs_open("radio", NVS_READONLY, &h) != ESP_OK) return p;
    if (nvs_get_i32(h, k, &v) != ESP_OK) v = p;
    nvs_close(h);
    return v;
}
void num_gravar(const char *k, int v)
{
    nvs_handle_t h;
    if (nvs_open("radio", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_i32(h, k, v);
    nvs_commit(h);
    nvs_close(h);
}

// NVS própria nos últimos 256 KB da partição "storage". O TacoGuard só usa o princípio dela (MAX_HIST setores de 4 KB).
static bool abrir_nvs(void)
{
    static esp_partition_t p;      // tem de ficar na memória: a NVS guarda o endereço
    const esp_partition_t *s = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "storage");
    if (!s || s->size < 0x100000) return false;
    p = *s;
    p.address += p.size - 0x40000;
    p.size = 0x40000;
    p.readonly = false;
    strlcpy(p.label, NVS_RADIO, sizeof p.label);
    esp_err_t e = nvs_flash_init_partition_ptr(&p);
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "definições: %s, recomeça", esp_err_to_name(e));
        if (esp_partition_erase_range(&p, 0, p.size) != ESP_OK) return false;
        e = nvs_flash_init_partition_ptr(&p);
    }
    return e == ESP_OK;
}

bool radionet_ok(void) { return s_ok; }
bool radionet_segura(void) { return s_segura; }
void radionet_outra_vez(void) { num_gravar("quedas", 0); }
bool radionet_parou_sozinha(void) { return s_sozinha; }
bool radionet_esp_bluetooth(void) { return s_bt; }
void radionet_esp_por(bool b) { num_gravar("espbt", b); }

// de 100 em 100 ms
static void passo(void *x)
{
    int era = num_ler("liga", 0), t10 = 0;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(100));
        g_wifi = wifi_proprio_ligado();
        controle_passo();
        if (t10 < 6000 && ++t10 == 6000) num_gravar("quedas", 0);   // 10 minutos sem problema
        audio_musica_passo();
        // o programa novo do GuardBox tem a internet só para ele; a música volta a seguir
        static bool pausa;
        bool baixa = ota_estado() == OTA_A_DESCARREGAR;
        if (baixa && !pausa && radio_a_tocar()) { pausa = true; radio_tocar(false); }
        else if (!baixa && pausa) { pausa = false; radio_tocar(true); }
        if (pausa) continue;
        int t = radio_a_tocar();
        if (t != era) { era = t; num_gravar("liga", t); if (t) s_sozinha = false; }
    }
}

static void servico(void *x)
{
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(100));
        if (busca_pendente()) busca_fazer();
        else if (g_wifi && nuvem_na_hora()) nuvem_fazer();
    }
}

void radionet_iniciar(void)
{
    if (heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) < 4 * 1024 * 1024) { ESP_LOGE(TAG, "pouca memória: a rádio fica desligada"); return; }
    if (!abrir_nvs()) { ESP_LOGE(TAG, "sem lugar para as definições: a rádio fica desligada"); return; }
    s_ok = true;
    s_bt = num_ler("espbt", 1) != 0;
    // Os radares e o tacógrafo vêm primeiro. Reinícios por erro com menos de 10 minutos entre eles: ao segundo a rádio
    // fica parada; ao quarto nem arranca (nem tarefas, nem telas), até se tocar no cartão dela.
    esp_reset_reason_t m = esp_reset_reason();
    bool erro = m == ESP_RST_PANIC || m == ESP_RST_INT_WDT || m == ESP_RST_TASK_WDT || m == ESP_RST_WDT || m == ESP_RST_CPU_LOCKUP;
    int q = num_ler("quedas", 0);
    if (erro) num_gravar("quedas", ++q);
    if (erro && q >= 2 && num_ler("liga", 0)) { num_gravar("liga", 0); s_sozinha = true; }
    if (q >= 4) { ESP_LOGE(TAG, "a placa reiniciou por erro %d vezes: a rádio não arranca", q); s_ok = false; s_segura = true; return; }
    lista_iniciar();
    busca_iniciar();
    mist_iniciar();
    radio_iniciar();
    controle_iniciar();
    nuvem_pedir(60);
    // As pilhas da rádio ficam na PSRAM: a memória interna é do Wi-Fi, e a falta dela reinicia a placa.
    // Com o programa a correr da PSRAM (SPIRAM_XIP_FROM_PSRAM) isto é seguro mesmo a gravar na flash.
    xTaskCreatePinnedToCoreWithCaps(passo, "rd_passo", 12288, NULL, 3, NULL, 1, MALLOC_CAP_SPIRAM);
    xTaskCreatePinnedToCoreWithCaps(servico, "rd_serv", 16384, NULL, 2, NULL, 1, MALLOC_CAP_SPIRAM);
}
