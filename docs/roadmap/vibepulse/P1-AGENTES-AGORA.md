# P1 — Agentes trabalhando agora

**Estado:** Implementada e validada na placa com dados fixos em 27/11/2026. Aceite com Lumen real: `NOT_RUN`. **Checkpoint:** CPP1. **Índice:** [VIBEPULSE](../VIBEPULSE.md).

**Resultado:** em todas as telas, uma faixa discreta diz o que os agentes estão fazendo: `Agora · <modelo> · <esforço>` com um agente trabalhando, `2 agentes ativos` com mais de um, nada quando não há nenhum.

**Pré-requisito:** CPP0. Lumen com a L11.1 (`GET /api/agent-status`).

## Subfases
- [x] **P1.1** `hub.c`: buscar `GET /api/agent-status` no Lumen pela rede local a cada 1 s (espera crescente até 30 s quando falhar) e guardar os dados de apresentação do snapshot v2 do [contrato](../mqtt/PROTOCOLO.md#agentes-e-cotas-etapa-p-ideias-do-vibepulse).
- [x] **P1.2** Regra de "ativo" como no VibePulse (`usage_live_policy.c`): `working`, ou `waiting`/`error` com idade ≤ 120 s; `working` sem notícia há mais de 120 s vira desconhecido.
- [x] **P1.3** Faixa no topo da tela de descanso (ao lado do Wi-Fi/bateria) e no cabeçalho de Uso/Conversa, na cor do provedor (Claude âmbar, Codex lilás), com o nome curto do modelo (`opus`, `sonnet`, `gpt-5.5`…) e o esforço; tocar abre a lista dos jobs (projeto e atividade: lendo, editando, testando…).
- [x] **P1.4** Harness: `!h ui agents_preview` com dados fixos para captura.
- [x] **P1.5** Medir: RAM interna estática sem aumento acima da regra da etapa R; consulta de 1 s sem travar a interface (tarefa do hub, não do LVGL).

## Aceite (CPP1)
- Com o Claude Code rodando no PC, a faixa mostra o modelo em até 2 s e some em até 2 min depois que o agente para.
- Com dois agentes, mostra `2 agentes ativos`.
- Capturas das telas com e sem agentes registradas aqui.

## Evidência em 27/11/2026

- **P1.1–P1.2** `PROTOCOLO.md` e `hub.c` usam `v: 2`, `seq`, até quatro itens de `jobs` por provedor e `updated_ms` como idade em milissegundos. A consulta roda na tarefa do hub, com intervalo nominal de 1 s e espera de 2, 4, 8, 16 e 30 s após falhas. Consultas do hub e estados de voz podem adiar uma rodada. A validade de 120 s inclui o tempo transcorrido desde a recepção.
- **P1.3–P1.4** COM7, `ui`, `tap` e `snap`: [sem agentes](capturas/descanso-sem-agentes.png), [um agente](capturas/descanso-um-agente.png), [dois agentes](capturas/descanso-dois-agentes.png), [Conversa](capturas/conversa-agente.png), [Uso](capturas/uso-agente.png), [lista aberta pelo toque](capturas/lista-jobs.png) e [Uso real](capturas/uso-real-p1.png).
- **P1.5** Build ESP-IDF 6.1.1 e gravação COM7 a 921600 verificados. `esp_idf_size`: DIRAM 117.874 → 117.874 B, RAM externa estática 48.160 → 50.096 B. `ping`, `tasks` e `memories` responderam após a gravação, com 14 tarefas e 12 memórias antes e depois.
- **CPP1 real:** `NOT_RUN` até a L11.1. A cadência, o recuo sob falha de rede e os prazos com sessões reais ainda precisam ser medidos com o Lumen.
