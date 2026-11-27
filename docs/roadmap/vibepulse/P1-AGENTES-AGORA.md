# P1 — Agentes trabalhando agora

**Estado:** Não iniciada. **Checkpoint:** CPP1. **Índice:** [VIBEPULSE](../VIBEPULSE.md).

**Resultado:** em todas as telas, uma faixa discreta diz o que os agentes estão fazendo: `Agora · <modelo> · <esforço>` com um agente trabalhando, `2 agentes ativos` com mais de um, nada quando não há nenhum.

**Pré-requisito:** CPP0. Lumen com a L11.1 (`GET /api/agent-status`).

## Subfases
- [ ] **P1.1** `hub.c`: buscar `GET /api/agent-status` no Lumen pela rede local a cada 1 s (espera crescente até 30 s quando falhar) e guardar o snapshot v2 do [contrato](../mqtt/PROTOCOLO.md#agentes-e-cotas-etapa-p-ideias-do-vibepulse).
- [ ] **P1.2** Regra de "ativo" como no VibePulse (`usage_live_policy.c`): `working`, ou `waiting`/`error` com idade ≤ 120 s; `working` sem notícia há mais de 120 s vira desconhecido.
- [ ] **P1.3** Faixa no topo da tela de descanso (ao lado do Wi-Fi/bateria) e no cabeçalho de Uso/Conversa, na cor do provedor (Claude âmbar, Codex lilás), com o nome curto do modelo (`opus`, `sonnet`, `gpt-5.5`…) e o esforço; tocar abre a lista dos jobs (projeto e atividade: lendo, editando, testando…).
- [ ] **P1.4** Harness: `!h ui agents_preview` com dados fixos para captura.
- [ ] **P1.5** Medir: RAM interna estática sem aumento acima da regra da etapa R; consulta de 1 s sem travar a interface (tarefa do hub, não do LVGL).

## Aceite (CPP1)
- Com o Claude Code rodando no PC, a faixa mostra o modelo em até 2 s e some em até 2 min depois que o agente para.
- Com dois agentes, mostra `2 agentes ativos`.
- Capturas das telas com e sem agentes registradas aqui.
