# Etapa: Painel de uso (Claude e Codex)

**Estado:** Não iniciada. Criada em 26/11/2026.

**Objetivo:** a placa mostra numa tela própria quanto já foi usado da janela de 5 horas e da semana, do Claude e do Codex, e quanto falta para zerar. Os tokens de login ficam só no PC; a placa recebe apenas porcentagens e minutos.

**Base:** o tokenserver do [VibePulse](https://github.com/niclasvestlund-YT/vibepulse) (licença MIT, Python só com a biblioteca padrão, tem instalador para o Agendador de Tarefas do Windows). Ele serve `GET http://<PC>:8737/api/tokens` com campos como `claudeSessionPct`, `claudeSessionResetMin`, `claudeWeekPct`, `claudeWeekResetMin`, `codexSessionPct`, `codexWeekPct`, `codexWeekResetMin` (`null` = sem dado) — fonte: `tools/tokenserver/README.md` do VibePulse.

**Quando:** depois que a V0 do [assistente de voz](ASSISTENTE-DE-VOZ.md) for commitada, para não editar `firmware/main/main.c` ao mesmo tempo que aquela etapa.

| Fase | Resultado | Checkpoint | Estado | Documento |
|---|---|---|---|---|
| U1 | Tela de uso 5 h e semana na rede de casa | CPU1 | Não iniciada | [U1 — Tela de uso](painel-de-uso/U1-TELA-DE-USO.md) |
| U2 | Números também longe de casa | CPU2 | Não iniciada | [U2 — Fora de casa](painel-de-uso/U2-FORA-DE-CASA.md) |

## Regras da etapa
- Nenhum token do Claude, Codex ou ChatGPT vai para a placa nem para o git.
- Código copiado ou adaptado do VibePulse leva a origem e a licença MIT no cabeçalho.
- Cada checkpoint fechado vira um commit no main, com a evidência no arquivo da fase.
