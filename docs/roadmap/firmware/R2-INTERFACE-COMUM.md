# R2 — Código comum da interface

**Estado:** Não iniciada. **Checkpoint:** CPR2. **Índice:** [FIRMWARE](../FIRMWARE.md).

**Resultado:** todas as telas usam a mesma paleta e os mesmos construtores de rótulo, botão "Voltar" e divisória; as cópias de buffer que sobraram somem.

**Pré-requisito:** CPR0.

## Subfases
- [ ] **R2.1** Criar `ui_common.h/.c` com a paleta (`COL_BG`, `COL_SURFACE`, `COL_IVORY`, `COL_MUTED`, `COL_DIVIDER`, `COL_AMBER`, hoje só em `main.c`) e `ui_label`, `ui_back_button`, `ui_divider`, `ui_panel_fullscreen`.
- [ ] **R2.2** Trocar as cópias por eles: `make_label`/`make_lbl`/`text()` em `main.c`, `hub.c`, `extras.c`, `sdcard_store.c`, `alarms.c`, `tasks_ui.c`, `wifi_ui.c`, `notif_ui.c`, `settings_ui.c` e `make_button` em `mochi/mochi_ui.cpp`; cores escritas à mão (`0xF3EEE6`, `0xAAA6A0`, `0xE99A3D`…) pela paleta.
- [ ] **R2.3** Uma função `ui_close_all_overlays()` no lugar das duas listas de "fechar todas as telas" (`main.c` `poll_hold_inputs` e `harness.c` `close_all_overlays`).
- [ ] **R2.4** Lista de redes Wi-Fi: `wifi_ui.c` (`s_aps`) copia a lista do `net.c` (`s_scan`). Passar a usar uma cópia instantânea congelada ao abrir a tela (sem a segunda matriz estática) sem que a ordem mude com a tela aberta.
- [ ] **R2.5** Trocar os `heap_caps_malloc` de 80–640 bytes que vivem só dentro de uma função (`hub.c` URLs, `portal.c` 10 campos, `ai.c` `build_instructions`) por buffers na pilha ou um único bloco, onde a pilha da tarefa permitir.
- [ ] **R2.6** Capturas `!h snap` de todas as telas (`!h ui <modo>`) antes e depois, comparadas pixel a pixel (só mudanças intencionais).

## Aceite (CPR2)
- `grep -rn "0xF3EEE6\|0xAAA6A0\|0xE99A3D" firmware/main` só encontra `ui_common.h`.
- Capturas antes/depois idênticas, salvo o que foi decidido mudar.
- DIRAM e imagem iguais ou menores que em CPR0.
