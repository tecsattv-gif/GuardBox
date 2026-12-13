// GuardBox - cartão microSD.
// O controlador SDMMC do P4 é partilhado com o Wi-Fi (ESP-Hosted no slot 1);
// o cartão usa o slot 0 (pinos fixos 39-44). A iniciação do controlador
// aceita "já iniciado" para conviver com o Wi-Fi, e o cartão nunca é desmontado.
#include "sdcard.h"

#include <errno.h>
#include <string.h>
#include <sys/stat.h>

#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "sd_pwr_ctrl_by_on_chip_ldo.h"
#include "sdmmc_cmd.h"

#include "board_p4_pins.h"

static const char *TAG = "sdcard";
static sdmmc_card_t *s_card = NULL;

static esp_err_t host_init_partilhado(void)
{
    esp_err_t e = sdmmc_host_init();
    if (e == ESP_ERR_INVALID_STATE) return ESP_OK;   // já iniciado pelo Wi-Fi
    return e;
}

static esp_err_t host_deinit_nada(void) { return ESP_OK; }   // não desligar o Wi-Fi

bool sdcard_montar(void)
{
    if (s_card) return true;
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = SDMMC_HOST_SLOT_0;
    host.max_freq_khz = SDMMC_FREQ_DEFAULT;
    host.init = host_init_partilhado;
    host.deinit = host_deinit_nada;

    sd_pwr_ctrl_ldo_config_t ldo = {.ldo_chan_id = BOARD_P4_SD_LDO_CHAN};
    sd_pwr_ctrl_handle_t pwr = NULL;
    if (sd_pwr_ctrl_new_on_chip_ldo(&ldo, &pwr) == ESP_OK) {
        host.pwr_ctrl_handle = pwr;
    } else {
        ESP_LOGW(TAG, "LDO %d do cartao nao ligou", BOARD_P4_SD_LDO_CHAN);
    }

    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 4;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    esp_vfs_fat_sdmmc_mount_config_t mc = {
        .format_if_mount_failed = false,
        .max_files = 6,
        .allocation_unit_size = 16 * 1024,
    };
    esp_err_t e = esp_vfs_fat_sdmmc_mount(SDCARD_RAIZ, &host, &slot, &mc, &s_card);
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "sem cartao SD (%s)", esp_err_to_name(e));
        s_card = NULL;
        return false;
    }
    ESP_LOGI(TAG, "cartao SD: %s, %lu MB", s_card->cid.name,
             (unsigned long)((uint64_t)s_card->csd.capacity * s_card->csd.sector_size / (1024 * 1024)));
    sdcard_criar_pasta(SDCARD_RAIZ "/sg/radars");
    sdcard_criar_pasta(SDCARD_RAIZ "/sg/parks");
    sdcard_criar_pasta(SDCARD_RAIZ "/gb");
    return true;
}

bool sdcard_montado(void) { return s_card != NULL; }

uint32_t sdcard_mb(void)
{
    if (!s_card) return 0;
    return (uint32_t)((uint64_t)s_card->csd.capacity * s_card->csd.sector_size / (1024 * 1024));
}

bool sdcard_criar_pasta(const char *caminho)
{
    char t[128];
    strncpy(t, caminho, sizeof t - 1);
    t[sizeof t - 1] = 0;
    for (char *p = t + strlen(SDCARD_RAIZ) + 1; *p; p++) {
        if (*p == '/') {
            *p = 0;
            mkdir(t, 0775);
            *p = '/';
        }
    }
    return mkdir(t, 0775) == 0 || errno == EEXIST;
}
