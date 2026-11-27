# V9 — Relógio

**Estado:** Em andamento (V9.1, V9.2, V9.4 e V9.5 implementadas e Worker publicado em produção; falta confirmar Google Agenda / `GCAL_ICS_URL` e validar no celular para CP9). **Checkpoint:** CP9. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** a tela de descanso mostra o clima de agora e de amanhã e a agenda do dia do Google Agenda, e o usuário configura Wi-Fi, cidade e o resto por uma página no celular (D31, D32).

**Pré-requisito:** CP8 aprovado.

## Subfases
- [x] **V9.1** Clima pelo open-meteo (sem chave): temperatura de agora, condição, máxima e previsão de amanhã, atualizados de hora em hora. Evidência: `firmware/main/weather.{h,c}`; validado na `COM7` (`OK weather São Fidélis · 23° Nublado · Am. 27° Pancadas`).
- [x] **V9.2** Configurar pelo celular: SoftAP sob demanda `SegundaMente-Placa` (`firmware/main/net.c`) + formulário completo em `firmware/main/portal.{h,c}` (Wi-Fi, cidade, personagem, `usage_url`, `bridge_url`, `relay_url`, `relay_key` write-only, `ha_url`, `ha_token` write-only), pausando o advertising BLE durante o AP (`ble_bridge_pause_for_ap`). Validado na `COM7` via `harness.py portal test` (`started=1 get=200 form=1 post=200 char_ok=1`).
- [ ] **V9.3** Pendente — confirmação do usuário de que o calendário definitivo é o Google Agenda e configuração da URL privada ICS (`npx wrangler secret put GCAL_ICS_URL`).
- [x] **V9.4** Suporte a agenda no relay da V1 (`relay/src/index.js`): rotas autenticadas `PUT/GET /v1/agenda` + parser ICS integrado (`parseIcsForDate` lendo `env.GCAL_ICS_URL` com cache de 10 minutos no Durable Object `HubStore`, sem jamais retornar a URL secreta) e cliente em `firmware/main/hub.c`. Validado em `node tools/relay/test_rotas_locais.mjs` (`PUT/GET /v1/agenda + ICS GCAL_ICS_URL sem vazamento: OK`) e na `COM7` (`agenda=1` em `harness.py hub`).
- [x] **V9.5** Compromisso atual/próximo do dia exibido na tela de descanso (`s_agenda_lbl` em `firmware/main/main.c`) abaixo da linha de clima.

## Aceite (CP9)
- Verificado na `COM7`: clima bate com Open-Meteo para São Fidélis e o portal HTTP aceita e aplica configurações em loopback.
- Pendente — cadastro de `GCAL_ICS_URL` (`npx wrangler secret put GCAL_ICS_URL`) e validação presencial pelo navegador do celular conectado em `SegundaMente-Placa`. (`/v1/agenda` e `/v1/bridge` já publicados no Worker `09190e5f-a3df-4201-8d95-3e4e68860d31` em 27/11/2026.)
