#pragma once

// Cria a tela de abertura (4 s) e depois o painel com a velocidade do GPS.
// Chamar com o LVGL bloqueado (lvgl_glue_lock).
void ui_start(const char *versao);
