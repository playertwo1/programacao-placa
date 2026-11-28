# Q1 — Placa

**Estado:** Em andamento — código Q1.1–Q1.7 compilado em 27/11/2026 (`idf.py build` OK; DIRAM 117.874 B, imagem ~1,78 MB); falta Q1.8 na placa com broker. **Checkpoint:** CPQ1. **Índice:** [MQTT](../MQTT.md).

**Resultado:** o firmware não tem mais BLE nem sincronização de tarefas pela rede local ou pela sala do relay, e fala MQTT conforme o [protocolo](PROTOCOLO.md).

**Pré-requisito:** nenhum para o código; CPQ0 para o teste real com broker.

## Subfases
- [x] **Q1.1** Remover o BLE (`ble_bridge.c`, NimBLE no `sdkconfig`) e levar o aviso de notificação para `notif_ui.c`.
- [x] **Q1.2** Módulo `mqtt_link.c` com `espressif/mqtt`: conecta por TLS, presença retida com LWT, reconexão sozinha, configuração em NVS (Kconfig como padrão, portal e harness para editar).
- [x] **Q1.3** Sala e chave sorteadas no primeiro uso; tela Pareamento com QR do JSON `sm-mqtt` e botão Revogar (nova chave).
- [x] **Q1.4** Tarefas: `updated_at` real por tarefa; publica um tópico retido por tarefa ao mudar, payload vazio ao apagar; assina `tarefas/+` e aplica pelo maior `updated_at`.
- [x] **Q1.5** Notificações: assina `notif`, decifra, filtra app e abre o aviso com toque.
- [x] **Q1.6** Mídia: `controlar_musica` publica em `pc/midia` quando o MQTT está ligado.
- [x] **Q1.7** Apagar do `hub.c` o pareamento e o sync de tarefas com o Lumen pela rede local e o `poll_bridge` do relay (a voz pela rede local fica).
- [ ] **Q1.8** (comandos: `mqtt selftest`, `mqtt set mqtts://HOST:8883 USUARIO SENHA`, `mqtt`, `ui pair`, `persist`) Compilar, medir (`esp_idf_size`) e validar pelo harness na `COM7` com um broker real. Parcial em 27/11/2026: gravado na `COM7`; `mqtt selftest` 7/7 OK; `persist` files=4, NVS 264/756 entradas; 14 tarefas e 12 memórias preservadas após 2 boots; RAM interna livre 137–142 KB (antes 56 KB). Falta o broker (CPQ0).

## Aceite (CPQ1)
- `idf.py build` sem erros; flash menor que o de 27/11 (2.342.614 bytes) e RAM interna estática menor que 169.174 bytes.
- Com o broker do Q0: criar uma tarefa por voz faz aparecer o tópico retido `sm/<sala>/tarefas/<id>` (visto no MQTTX); publicar um envelope de outro `from` cria a tarefa na placa; uma notificação publicada abre o aviso em menos de 2 s.
- Desligar e religar a placa não duplica tarefas.
- Nenhum texto claro de tarefa ou notificação visível no broker.


## Evidência da sessão real de 28/11/2026

- COM7, broker real: `!h mqtt` retornou `connected=1`, `rx=850`, `tx=23`, zero alterações locais por enviar e zero tombstones. Na leitura de referência, a placa tinha 23 tarefas e 12 memórias.
- O responsável confirmou visualmente o QR e o estado “Conectado”. A captura preserva apenas o título e o estado. [Pareamento na COM7](capturas/2026-11-28-q1-pareamento.png).
- Ambiente observado: Lumen em execução 0.7.33, Claude Code 2.1.332 e Codex CLI 0.172.0. A imagem local é `8f757a5-dirty`, ESP-IDF 6.1.1. A identificação da imagem em execução na placa e a versão instalada no S25 ainda precisam de conferência.
- O responsável confirmou o valor retido de presença `1` no EMQX. Q1.8 (conexão, presença e QR): PASS. As provas de tarefa e notificação exigidas pelo CPQ1 completo seguem pendentes.
