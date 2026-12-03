# Bloco O — Firmware Trabalho / Orbit

Volta ao [roadmap do Orbit/Trabalho](../ORBIT-TRABALHO.md). Repositório do dado: `playertwo1/orbit-pj` (consultado em 01/12/2026, commit `935689d`).

**O que o Orbit já tem e serve à placa:**
- `GET /api/today`: follow-ups do dia, agenda e oportunidades (`todayData` em `src/http_commercial.ts`).
- Tipos de aviso do celular (`src/push.ts`): `needs_reply`, `pending_draft`, `follow_up_due`, `automation_failed`, `scheduled_send_failed`. A regra 11b/D68 já manda só tipo e identificador, sem conteúdo.
- Radar da carteira (`src/radar.ts`): contagens `critical`, `warning`, `watch`.
- Etapa C2 "Meu Dia" (tarefas sem cliente, ordem, alarme, adiar), ainda não iniciada no Orbit.

> **Andamento (02/12/2026, na placa):** o firmware Trabalho roda na `COM7` lendo o Orbit de verdade (Wi-Fi `Tenda_2.4G`, `http://192.168.18.43:8090`, credencial `placa`). A tela Hoje mostrou "Atualizado 12:06", 27 sem resposta, 0 rascunhos, 2 retornos, 19 follow-ups vencidos e agenda sem compromisso; o Meu Dia mostrou "21 tarefas de clientes ficam no notebook" (nenhuma tarefa sem cliente hoje). Achados e correções: a URL guardada pelo portal tinha virado `https://` (falha de TLS), então ganhou os comandos de harness `!orbit set|url` e `!wifi set`; a consulta tentava antes do Wi-Fi e dormia 90 s, agora espera a rede; o resumo completo leva até 22 s frio, então o serviço do Orbit mantém um resumo em cache (renovado a cada 15 s) e a placa espera até 8 s; o script de subida do serviço bloqueava a ponte do WhatsApp (por isso conversas e rascunhos vinham ausentes). O deslize lateral do dedo na placa foi reportado como não funcionando; o do harness funciona. Em investigação.

## O1 — Contrato do resumo
- O1.1 **Proposta escrita em 02/12/2026:** [contrato `orbit.summary` v1](contratos/ORBIT-SUMMARY-v1.md), com fixtures e validador em `tools/fixtures/` (12 casos passando). **Aprovado por Rafael em 02/12/2026 (CPO1).** Texto original: payload `orbit.summary` v1, só contagens e horários:
  - **v1.1 (02/12/2026):** campos opcionais de espera em `conversations` (`oldestWaitingMin` e faixas `waitingUnder1h`, `waiting1to4h`, `waitingOver4h`), pedidos por `?v=1.1`; Orbit D71 commit `0be7be4`, firmware e página Mensagens compilados, **não gravados** (ver [contrato](contratos/ORBIT-SUMMARY-v1.md#v11-tempo-de-espera-das-conversas-02122026)).
  `generated_at`, `source`, `follow_ups.vencidos`, `follow_ups.hoje`, `conversas_sem_resposta`, `rascunhos_aguardando`, `radar.critico/atencao/observar`, `proximo_compromisso.hora` + `rotulo` (genérico, sem título do evento), `saude.automacoes_falharam`, `saude.envios_falharam`.
- O1.2 Campo ausente = "Indisponível" na placa; nunca zero.
- O1.3 Fixture sintética no Bento (`tools/fixtures/orbit_summary.json`) e teste que recusa payload com campo fora da lista.
- **CPO1:** contrato e fixture aprovados por Rafael.

> **Andamento (02/12/2026):** `orbit.c` (leitura estrita do contrato, cache, consulta pela rede) e `trabalho_ui.c` (tela Início) rodam no simulador com as fixtures; o leitor em C e o validador Python concordam nos 12 casos. Falta ligar à navegação do build Trabalho (F0), a rota no Orbit (O2) e testar na placa. Telas candidatas do Orbit: [orbit-telas.md](orbit-telas.md); prompt das referências: [codex-referencias-orbit.md](../../prompts/codex-referencias-orbit.md).

> **Andamento (02/12/2026, tarde):** O2/O3/O5 implementados em rascunho. Orbit (`orbit-pj`, **sem commit**, aguardando aprovação): `src/device.ts` + `src/device_test.ts` (rotas `/api/device/*`, credencial com hash em `~/.orbit/device-credentials.json`, CLI `device create|revoke|list`, serviço próprio ligado só com `ORBIT_DEVICE_HOST`/`ORBIT_DEVICE_PORT`, o painel continua só em 127.0.0.1). Placa: tarefas do Meu Dia vêm do Orbit e concluir/adiar voltam para ele ([contrato](contratos/ORBIT-TASKS-v1.md)); URL e chave do Orbit se digitam no portal de configuração. Falta: decisão registrada no Orbit (D69), spec em `docs/features/`, conversas/rascunhos/saúde no resumo, teste na placa real.

> **Andamento (02/12/2026, noite):** O4.2a (bipe D12 quando "sem resposta" ou "atrasados" sobe; não toca com o cache do boot) e o próximo alarme na tela Hoje (`alarms_next`) feitos e vistos no simulador. Meu Dia ganhou detalhe com Concluir e Adiar. O resumo ainda não traz conversas, rascunhos, saúde nem compromisso (sem isso o bipe de conversas e a faixa de saúde não disparam com dado real). O simulador conversa com o Orbit real (`ORBIT_SIM_URL`/`ORBIT_SIM_KEY`).

## O2 — Rota e credencial no Orbit
- O2.1 Decisão registrada no Orbit (próximo D livre): credencial de leitura para a placa, só para a rota do resumo, guardada como hash, criada e revogada pela CLI, sem acesso a outras rotas.
- O2.2 Spec em `docs/features/` do Orbit e rota `GET /api/device/summary`, montada a partir de `todayData`, dos avisos e do radar; sem nomes. Testes no Orbit (rota, credencial errada, credencial revogada, nenhum texto de cliente na resposta).
- **CPO2:** testes do Orbit passando e `deno task orbit check` limpo. Commit no Orbit segue o AGENTS de lá.

## O3 — Caminho até a placa
- O3.1 Decidido (D1/D2): a placa chama `GET /api/device/summary` no notebook pela rede local, por HTTP com a credencial de O2. Avisos que precisem chegar na hora podem ir por MQTT depois, só com tipo e contagem.
- O3.2 A placa guarda o último resumo em `/data/cache/orbit` com a hora; mostra "Desatualizado às HH:MM" passado o limite e "Indisponível" se nunca chegou.
- O3.3 Sem porta aberta no roteador; serviço só na rede privada; Tailscale não é requisito na placa.
- **CPO3:** dado real chega; notebook suspenso mostra "Desatualizado"; reconexão volta sozinha.

> **Validação pela COM7 (02/12/2026):** placa conectada em `Rafael 2` (`192.168.18.212`) buscou o serviço real em `http://192.168.18.165:8090` usando o perfil salvo para o SSID e exibiu na tela `Hoje` (`tools/simulador/capturas/com7-trabalho/02_hoje_live.png`): `Atualizado 18:57`, `Retorno atrasado` (`15 follow-ups vencidos`), `23 Sem resposta`, `0 Rascunhos`, `3 Retornos` e `Agenda · Sem compromisso`. Reconexão após suspensão do notebook e validação na rede `Tenda_2.4G` (Trabalho) permanecem pendentes.

## O4 — Telas do Trabalho
- O4.1 Início: próximo compromisso, follow-ups vencidos/hoje, conversas sem resposta, rascunhos, radar em três cores, próximo alarme.
- O4.2a Bipe curto quando a contagem de conversas sem resposta ou de follow-ups vencidos aumentar (D12); não repetir a cada atualização.
- O4.2 Faixa de saúde quando houver falha de automação ou de envio agendado.
- O4.3 Tarefas e Alarmes reaproveitados do núcleo; Configurações com a troca (F4).
- O4.4 Sem voz com o Orbit, sem WhatsApp, sem escrita no Orbit.
- O4.5 Primeiro com a fixture, depois com o dado real. Referência: mockups 480 × 480 da conversa e o visual V3 Sinal do Orbit (cores de alerta).
- **CPO4:** capturas pelo harness com fixture e com dado real; nenhuma regressão em Tarefas e Alarmes.

## O5 — Meu Dia como Tarefas do Trabalho
- O5.1 Decidido (D4): as tarefas do Trabalho são o Meu Dia do Orbit. Depende da C2 do Orbit; combinar o formato antes de a C2 começar. Até lá, a tela usa fixture.
- O5.2 Sem duas cópias editáveis do mesmo dado: definir quem é a fonte e o sentido da sincronização.
- **CPO5:** criar, concluir e adiar de um lado aparece do outro sem duplicar.

## O6 — Aceite real
- Um dia de trabalho com o firmware Trabalho: dados certos, alarmes no horário, notebook dormindo sem travar a placa, troca para Programação e volta no fim do dia.
- **CPO6:** relatório do dia neste arquivo.

> **D73 (02/12/2026):** Rafael revogou "sem dado de cliente / só acompanha" para o Trabalho. O Orbit expõe `orbit.tasks` v2 (`?v=2`, com cliente, concluir/adiar sem 403) e `orbit.message` v1 (última sem resposta, gerar resposta, enviar = rascunho pendente). Riscos aceitos: HTTP sem TLS na LAN com Bearer; placa vista ou perdida. Commit do Orbit `4508a78`. O item C2 acima passa a incluir tarefas de clientes.
>
> **D74 (02/12/2026):** Rafael decidiu "pode aprovar direto na placa": a placa aprova **e envia** o rascunho que ela mesma gerou (substitui o "enviar = rascunho pendente" da D73, só para o canal placa). Canal exclusivo e opt-in na ponte (`/device/*`, segredo próprio, `origin='placa'`), idempotência, `sha` do texto mostrado, conversa revalidada, limites, um envio por vez e entrega incerta sem reenvio. Estados na placa: Enviando… / Enviado / Não enviado / Envio incerto. Contrato `ORBIT-MESSAGE-v1`; decisão D74 no `DECISOES.md` do Orbit.
>
> **Andamento O2–O5 (02/12/2026, noite):**
> - **Mensagens (O4/D73/D74):** `/api/device/messages/last` passou a selecionar a conversa sem resposta **mais antiga** (`a.time - b.time`) e `/draft` gera até **3 opções** via `reply_options` com abas na placa e envio validado por SHA da opção escolhida.
> - **Agenda (`orbit.agenda` v1 + ações):** Google Agenda (incluindo dia inteiro e passados, excluindo `Follow-up #N do Orbit`) + follow-ups do dia com `id` e `alarmTime`; toque em qualquer item na placa abre **Marcar como feito**, **Editar** (título no teclado na tela, dia `Hoje`/`Amanhã` e horário ou `Dia todo`/`Sem hora`), **Colocar alarme** (alarme local via `alarms_add` + atalhos `Na hora`/`15m`/`30m antes` + `alarmTime` no Orbit) e **Adiar** (`+10m`/`+1h`/`Amanhã`), sincronizando follow-ups e eventos do Google Agenda (`POST /api/device/agenda/calendar/:id/(done|snooze|edit)`). `orbit_agenda_ler()` foi movido para PSRAM (`orbit_agenda_novo()`) corrigindo stack overflow na task `orbit`.
> - **Meu Dia (O5 / CPO5):** adicionado `POST /api/device/tasks`, botão `+ Nova` no cabeçalho do Meu Dia, e opções **Editar** e **Colocar alarme** no detalhe das tarefas Orbit.
> - **Telas e Configurações (O4):** cards de `Hoje` agora são atalhos diretos (`Mensagens`, `Meu Dia`, `Agenda`); `tick()` preserva `Hoje` estável entre minutos para não interferir no toque; `trabalho_ov_voltar()` ligou `nav_push_back` aos overlays; `settings_ui.c` ganhou grade exclusiva `CONFIG_APP_TRABALHO` sem opções obsoletas (`Conexões`, `Pareamento`, `Personagem`). Backoff de falha limitado a `60s` para recuperação rápida ao acordar o notebook (`O3`).
> - **Provas em 02/12/2026:** `orbit-pj` `deno task orbit check` OK + `28 passed | 0 failed` (`device_test`, `device_agenda_test`, `device_d73_test`, `device_d74_test`); serviço `:8090` ao vivo (`summary`/`tasks`/`agenda`/`messages/last` HTTP `200`, `calendarOk: true`, `tasks.total=25`); ponte `127.0.0.1:8081/device/drafts` validada sem envio real (`401` sem segredo / `400` segredo válido); simulador `orbit_teste` e `f1_f4_teste` OK; `COM7` com `bento_trabalho.bin` (`2.363.536` B em `0x10000`) operando a `34s` de uptime com `net: hora sincronizada`, `tasks_tot=24 mem_cnt=12`, `stack_err= False`. Permanecem pendentes para aceites presenciais: envio real D74 no WhatsApp, `Tenda_2.4G`, suspensão real do notebook (`CPO3`), teste tátil de deslize na placa e um dia completo de uso (`O6`).
