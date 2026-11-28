# R2 — Código comum da interface

**Estado:** R2.1–R2.6 concluídas na COM7. **Checkpoint:** CPR2. **Índice:** [FIRMWARE](../FIRMWARE.md).

**Resultado:** todas as telas usam a mesma paleta e os mesmos construtores de rótulo, botão "Voltar" e divisória; as cópias de buffer que sobraram somem.

**Pré-requisito:** CPR0.

## Subfases
- [x] **R2.1** Criar `ui_common.h/.c` com a paleta (`COL_BG`, `COL_SURFACE`, `COL_IVORY`, `COL_MUTED`, `COL_DIVIDER`, `COL_AMBER`, hoje só em `main.c`) e `ui_label`, `ui_back_button`, `ui_divider`, `ui_panel_fullscreen`.
- [x] **R2.2** Trocar as cópias por eles: `make_label`/`make_lbl`/`text()` em `main.c`, `hub.c`, `extras.c`, `sdcard_store.c`, `alarms.c`, `tasks_ui.c`, `wifi_ui.c`, `notif_ui.c`, `settings_ui.c` e `make_button` em `bento/bento_ui.cpp`; cores escritas à mão (`0xF3EEE6`, `0xAAA6A0`, `0xE99A3D`…) pela paleta.
- [x] **R2.3** Uma função `ui_close_all_overlays()` no lugar das duas listas de "fechar todas as telas" (`main.c` `poll_hold_inputs` e `harness.c` `close_all_overlays`).
- [x] **R2.4** Lista de redes Wi-Fi: `wifi_ui.c` (`s_aps`) copia a lista do `net.c` (`s_scan`). Passar a usar uma cópia instantânea congelada ao abrir a tela (sem a segunda matriz estática) sem que a ordem mude com a tela aberta.
- [x] **R2.5** Trocar os `heap_caps_malloc` de 80–640 bytes que vivem só dentro de uma função (`hub.c` URLs, `portal.c` 10 campos, `ai.c` `build_instructions`) por buffers na pilha ou um único bloco, onde a pilha da tarefa permitir.
- [x] **R2.6** Capturas `!h snap` de todas as telas (`!h ui <modo>`) antes e depois, comparadas pixel a pixel (só mudanças intencionais).

## Aceite (CPR2)
- `grep -rn "0xF3EEE6\|0xAAA6A0\|0xE99A3D" firmware/main` só encontra `ui_common.h`.
- Capturas antes/depois idênticas, salvo o que foi decidido mudar.
- DIRAM e imagem iguais ou menores que em CPR0.

## Evidência na COM7 (28/11/2026)

- Capturas de 480 × 480 dos 31 modos do harness e cinco tentativas adicionais por navegação. Comparação integral de RGB, sem máscaras. 19 pares idênticos e 17 com diferenças restritas a conteúdo variável. Os toques adicionais em Configurações e no chamado mantiveram a tela de origem nas duas séries.
- Diferenças por modo:
  - Animação do Bento: `idle`, `listening`, `thinking`, `speaking`, `agents_preview`, `agents_multi_preview`, `agents_chat_preview`, `bento` e `auto`. Em `auto`, também mudou a hora.
  - Cotas e tempo até o reset do relay: `usage` e `agents_usage_preview`. O fixture `usage_forecast_preview` foi idêntico.
  - Ângulo do anel de prazo: `agent_turn`, `agent_approve`, `needs_you_question`, `needs_you_permission` e a captura extra do chamado. `needs_you_private` foi idêntico.
  - Redes, ordem entre varreduras e intensidade do sinal: lista `wifi`. Dentro de cada abertura, cada linha guarda o SSID e a segurança da varredura que a criou. Duas capturas separadas por 3 s na mesma abertura foram idênticas.
- Nenhuma alteração visual intencional. A busca pela paleta marfim, cinza e âmbar só encontra as constantes em `ui_common.h`.
- Build de teste antes → depois: DIRAM de 117.794 B → 116.914 B e imagem de 1.908.832 B → 1.900.544 B. Gravação da partição do aplicativo com verificação de hash. A imagem atual de teste ficou em 1,90 MB. O alvo histórico do CPR0 era 1,88 MB, antes das entregas da etapa P.
- Pilha: a cópia instantânea do Wi-Fi existe apenas ao montar as linhas. As URLs do hub, os campos do portal e os contextos da IA usam um bloco por conjunto na PSRAM.
