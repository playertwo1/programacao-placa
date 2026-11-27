# V7 — Ponte com o celular

> **Atualização 27/11/2026:** a ponte Bluetooth LE foi removida da placa e substituída pelo MQTT ([roadmap MQTT](../MQTT.md), Q1/Q3; no app, F17 com a decisão D-082). As subfases abaixo ficam como histórico; os checkpoints presenciais delas não serão feitos.

**Estado:** Em andamento (V7.1–V7.7 implementadas no firmware da placa e validadas com Wi-Fi + TLS ativos na `COM7`; falta cliente BLE no app Android externo `segundamente` e teste presencial CP7). **Checkpoint:** CP7. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** com o celular perto, a placa conversa com o Segunda Mente por Bluetooth LE: as tarefas vão e voltam entre a placa e o app, as notificações do celular aparecem na placa e a placa pode ser configurada pelo app (D36 a D40).

**Pré-requisito:** CP6 aprovado (reaproveita o pareamento e `SyncEnvelope` v1).

## Subfases
- [x] **V7.1** Formato de mensagens unificado definido sobre NimBLE GATT (`firmware/main/ble_bridge.{h,c}`, serviço `6e400001-b5a3-f393-e0a9-e50e24dcca9e`, RX `...0002`, TX Notify `...0003`), usando `SyncEnvelope` v1 para tarefas e autenticação HMAC-SHA256 por mensagem após pareamento.
- [x] **V7.2** Bluetooth LE NimBLE ativo junto com Wi-Fi, LVGL e TLS HTTPS, preservando ampla folga de SRAM interna (`CONFIG_BT_CTRL_RUN_IN_FLASH_ONLY=y`, `CONFIG_BT_NIMBLE_MEM_ALLOC_MODE_EXTERNAL=y`, `CONFIG_BT_NIMBLE_MEMPOOL_RUNTIME_ALLOC=y`, buffers Wi-Fi dinâmicos em PSRAM em `firmware/sdkconfig.defaults`). Evidência medida na `COM7`: `free_int=79875 min_int=45568` em repouso e `free_int=75339 min_int=15076` durante conversa HTTPS real com a OpenAI (`harness.py ask "Anota comprar leite"`), zero `ESP_ERR_NO_MEM` e `adv=1` contínuo. Em modo portal SoftAP (`portal.c`), o advertising pausa temporariamente (`ble_bridge_pause_for_ap`) para estabilidade do rádio.
- [x] **V7.3** Pareamento por código de 6 dígitos (`pair_confirm`) validando contra `hub_pair_code()`, gerando chave exclusiva persistida em NVS (`ble_cfg`) e rejeitando códigos inválidos ou HMAC incorreto (`bad_code=1 pair=1 auth_rej=1` em `harness.py ble`).
- [x] **V7.4** Sincronização bidirecional de tarefas (`task_sync`) usando `uid` único sem duplicar entradas repetidas (`dedup=1` em `harness.py ble`) e marcando pendências com `TASK_SYNC_BLE`.
- [x] **V7.5** Recebimento de notificações (`notif`) com filtro de aplicativos permitidos e tela dedicada `Celular` (`480x480` em `ble_notif_ui_open`), validada em `COM7` (`notif=1` e captura visual `v_notif.png`).
- [x] **V7.6** Configuração remota pela característica GATT (`config` autenticado por HMAC): troca de Wi-Fi, cidade do clima, personagem e URLs da ponte/uso sem recompilar (`cfg=1` em `harness.py ble`).
- [x] **V7.7** Operação autônoma sem celular por perto mantendo `TASK_SYNC_BLE` para envio posterior quando reconectar.
- [ ] **App Android externo e teste presencial (CP7):** Pendente — implementar o cliente GATT correspondente no repositório externo `segundamente` (fora do escopo de escrita deste workspace) e validar presencialmente com celular Android real (tarefas, 3 mensagens de WhatsApp em até 5 s e troca de Wi-Fi pelo app).

## Aceite (CP7)
- Verificado na `COM7`: nenhuma falha `ESP_ERR_NO_MEM` com Bluetooth LE e Wi-Fi ligados durante pergunta real à IA (`min_int=15076`, `adv=1`).
- Pendente — testes presenciais com o app `Segunda Mente` no celular físico.
