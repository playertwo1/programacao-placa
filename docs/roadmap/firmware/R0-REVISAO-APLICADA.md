# R0 — Revisão aplicada

**Estado:** Concluída 27/11/2026. **Checkpoint:** CPR0. **Índice:** [FIRMWARE](../FIRMWARE.md).

**Resultado:** o firmware perdeu o BLE e o código morto, guarda os dados em flash em vez da NVS de 24 KB, usa a PSRAM de verdade e o Mochi só redesenha a área que muda.

**Pré-requisito:** nenhum.

## Subfases
- [x] **R0.1** `CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY=y`: os buffers marcados com `EXT_RAM_BSS_ATTR` iam para a SRAM interna; agora 48 KB ficam na PSRAM.
- [x] **R0.2** Montserrat 20/28/48, 24 widgets LVGL sem uso, exemplos/demos do LVGL e Wi-Fi Enterprise desligados; bundle de certificados `CMN` em vez de `FULL`.
- [x] **R0.3** BLE (NimBLE, `ble_bridge.c`) removido; aviso de notificação em `notif_ui.c`. Biblioteca antiga `mochi/` e personas Sprout/Peach/Nimbus (ferramenta `trocar_personagem`) removidas.
- [x] **R0.4** Persistência: tarefas, alarmes, memórias e turnos em FAT com wear levelling (`/data`, partição `storage`, `persist.c`), migração automática da NVS, cópia no SD, recuperação do `.tmp` em queda de energia; pilha do `esp_timer` 3.584 → 6.144 B.
- [x] **R0.5** Código repetido unificado: `http_util.c` (cliente HTTP), `util.c` (`url_encode`, `str_contains_ci`), `persist_debounce_*` (7 cópias do salvamento atrasado).
- [x] **R0.6** Mochi: chave de render, restauração só da caixa alterada, 15 fps em repouso.
- [x] **R0.7** MQTT da placa (Q1.1–Q1.7 do [roadmap MQTT](../MQTT.md)).

## Aceite (CPR0) — evidência
- `idf.py build` sem erros; commits `e304ec2` e `c8d9064`.
- DIRAM estática 169.174 → 117.874 B; código + dados no flash 2,23 → 1,78 MB; imagem 2,34 → 1,88 MB.
- Na `COM7`: RAM interna livre 55,9 KB → 137–142 KB (mínimo 9,2 → 96 KB, medido com pouco tempo ligado); `mqtt selftest` 7/7 OK; `persist` com 4 arquivos e NVS 264/756 entradas; 14 tarefas e 12 memórias iguais após 2 boots.
