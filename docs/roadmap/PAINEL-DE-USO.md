# Etapa: Painel de uso (Claude e Codex)

**Estado:** Em andamento — código de U1 e U2 implementado e validado por autotestes e na placa (`COM7`) em 27/11/2026; aguardando decisão U1.2, `wrangler deploy` e teste presencial fora de casa (CPU1/CPU2).

**Objetivo:** a placa mostra numa tela própria quanto já foi usado da janela de 5 horas e da semana, do Claude e do Codex, e quanto falta para zerar. Os tokens de login ficam só no PC; a placa recebe apenas porcentagens e minutos.

**Base:** o tokenserver do [VibePulse](https://github.com/niclasvestlund-YT/vibepulse) (licença MIT, Python só com a biblioteca padrão), adaptado em `tools/tokenserver/tokenserver.py` com cabeçalho MIT preservado. Serve `GET http://<PC>:8737/api/tokens` com `claudeSessionPct`, `claudeSessionResetMin`, `claudeWeekPct`, `claudeWeekResetMin`, `codexSessionPct`, `codexSessionResetMin`, `codexWeekPct`, `codexWeekResetMin`, `claudeStale`, `codexStale` e `updatedAt` (`null` = sem dado), além das rotas de eventos/aprovação de agentes (`/api/agents*`) para a V8.

**Quando:** integrada após a V0–V5 do [assistente de voz](ASSISTENTE-DE-VOZ.md) no módulo unificado `firmware/main/hub.{h,c}`.

| Fase | Resultado | Checkpoint | Estado | Documento |
|---|---|---|---|---|
| U1 | Tela de uso 5 h e semana na rede de casa | CPU1 | Código pronto e validado (`--self-test` + `COM7`); falta decisão U1.2 e conferência visual presencial com PC ligado | [U1 — Tela de uso](painel-de-uso/U1-TELA-DE-USO.md) |
| U2 | Números também longe de casa | CPU2 | Código pronto e validado localmente (`test_rotas_locais.mjs` + `COM7`); falta `wrangler deploy` e teste no hotspot do celular | [U2 — Fora de casa](painel-de-uso/U2-FORA-DE-CASA.md) |

## Regras da etapa
- Nenhum token do Claude, Codex ou ChatGPT vai para a placa nem para o git.
- Código copiado ou adaptado do VibePulse leva a origem e a licença MIT no cabeçalho (`tools/tokenserver/tokenserver.py`).
- Cada checkpoint fechado vira um commit no main, com a evidência no arquivo da fase.
