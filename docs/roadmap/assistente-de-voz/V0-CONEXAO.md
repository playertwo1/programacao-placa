# V0 — Conexão com a IA

**Estado:** Concluída 26/11. **Checkpoint:** CP0. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** a placa, sozinha, grava uma frase, transcreve e recebe a resposta em texto pela assinatura do ChatGPT (D14), mostra o texto na tela e toca um bipe (D17).

**Pré-requisito:** nenhum.

## Subfases
- [x] **V0.1** Decidir o serviço de voz. Evidência: D14 (assinatura ChatGPT por OAuth, só ChatGPT), D15 a D17 no questionário.
- [x] **V0.2** Login próprio da placa na assinatura. Evidência: `tools/chatgpt_oauth/login.py`, token em `tools/chatgpt_oauth/auth.json` (fora do git), validade de 10 dias, 26/11/2026.
- [x] **V0.3** Provar no PC o caminho. Evidência: `tools/chatgpt_oauth/probe.py` — transcrição em 0,7 s; resposta em texto com primeiro pedaço em 1,7 s; sem voz (HTTP 400 em `modalities`).
- [x] **V0.4** Levar o token à placa (menuconfig, fora do git) e renovar sozinha guardando o novo token na flash (NVS). Evidência: `tools/chatgpt_oauth/provisionar.py`; log da placa "token renovado (novo token de renovação: sim)", 26/11/2026.
- [x] **V0.5** Na placa: gravar, mandar para `/backend-api/transcribe`, mandar o texto para `/backend-api/codex/responses`, mostrar a resposta e bipar; tempos no log. Evidência: `firmware/main/ai.c`; log com 2 respostas, total 8866 ms e 6040 ms, 26/11/2026.
- [x] **V0.6** Wi-Fi com várias redes e tela para escolher a rede e digitar a senha (D18). Evidência: `firmware/main/net.c`, `firmware/main/wifi_ui.c`; log "conectado" a uma rede nova cadastrada pela tela, 26/11/2026.
- [x] **V0.7** Corrigir a tela que falha ao desenhar durante as chamadas de rede (ESP_ERR_NO_MEM no buffer do SPI: 41 falhas no teste) — o desenho não pode depender de memória interna que o TLS consome. Evidência: 2 buffers de desenho de 19200 bytes na memória interna com DMA, reservados no boot (`firmware/main/main.c`, `use_internal_draw_buffers`); teste de 26/11/2026 com 0 falhas ESP_ERR_NO_MEM.

## Aceite (CP0)
Aprovado em 26/11/2026: 3 respostas seguidas sem reiniciar (total 5916, 6829 e 5326 ms; transcrição 2,6 a 2,9 s), 0 falhas de desenho, nenhum token no log nem nos arquivos do git.

Atenção para a V1: a memória interna livre chegou a 7912 bytes no pior momento (mínima desde o boot); vigiar nas próximas fases.

- Uma frase falada recebe resposta em texto na tela, com bipe, 3 vezes seguidas, sem reiniciar a placa.
- Nenhuma falha de desenho (ESP_ERR_NO_MEM) no log durante as 3 perguntas.
- O log mostra o tempo de cada etapa e nenhum token.
- `git grep` não encontra token em nenhum arquivo versionado.
