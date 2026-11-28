# R1 — Conferências na placa

**Estado:** Não iniciada. **Checkpoint:** CPR1. **Índice:** [FIRMWARE](../FIRMWARE.md).

**Resultado:** o que a revisão de 27/11 só verificou por código ou por pouco tempo ligado está conferido na placa física, com números.

**Pré-requisito:** CPR0.

## Subfases
- [ ] **R1.1** Log de boot completo: reiniciar pelo botão (o reset pela serial não funciona nesta porta) com `idf.py -p COM7 monitor` aberto e registrar as linhas `persist` (FAT montada, livre/total) e a ausência de `E (`/`W (` novos no boot.
- [ ] **R1.2** RAM em uso real: depois de 10 conversas por voz, 1 busca na web, 1 aprovação de agente e 1 tela de Pareamento, registrar `!h ping` (`free_int`, `min_int`). Aceitável: `min_int` ≥ 40 KB (antes da revisão era 9,2 KB).
- [ ] **R1.3** Pilhas: adicionar ao `!h ping` (ou comando `!h stacks`) o mínimo livre de pilha das tarefas `esp_timer`, `ai`, `audio`, `hub`, MQTT e LVGL (`uxTaskGetStackHighWaterMark`); nenhuma abaixo de 512 B depois do roteiro da R1.2.
- [ ] **R1.4** Bento: olhar na placa as poses de cochilo (Zzz), bocejo e olhar em volta, e os estados ouvindo/falando, procurando restos de desenho ("fantasmas"); capturar `!h snap` de cada uma.
- [ ] **R1.5** Queda de energia no salvamento: com uma tarefa nova sendo salva, desligar o cabo logo após `anota ...`; religar e conferir que a lista abre (do `.json` ou do `.tmp`) sem perder as tarefas antigas.
- [x] **R1.6** MQTT com broker real (é a Q1.8 do [roadmap MQTT](../MQTT.md)): depende da conta do Q0.

## Aceite (CPR1)
- Números de R1.2 e R1.3 registrados aqui, com data.
- Nenhum resto de desenho nas capturas da R1.4.
- R1.5 sem perda de dados.


## Evidência de R1.6 em 28/11/2026

- PASS. COM7 com `!h mqtt`: `connected=1`. O responsável confirmou o QR e o estado “Conectado”. [Captura com o QR ocultado](../mqtt/capturas/2026-11-28-q1-pareamento.png). Versões e demais critérios registrados na [Q1](../mqtt/Q1-PLACA.md#evidência-da-sessão-real-de-28112026).
