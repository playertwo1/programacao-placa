# Etapa: Painel de uso (Claude e Codex)

**Estado:** Em andamento — código de U1 e U2 implementado e validado por autotestes e na placa (`COM7`) em 27/11/2026; aguardando decisão U1.2, `wrangler deploy` e teste presencial fora de casa (CPU1/CPU2).

**Objetivo:** a placa mostra numa tela própria quanto já foi usado da janela de 5 horas e da semana, do Claude e do Codex, e quanto falta para zerar. Os tokens de login ficam só no PC; a placa recebe apenas porcentagens e minutos.

**Base:** o tokenserver do [VibePulse](https://github.com/niclasvestlund-YT/vibepulse) (licença MIT, Python só com a biblioteca padrão), adaptado em `tools/tokenserver/tokenserver.py` com cabeçalho MIT preservado. Serve `GET http://<PC>:8737/api/tokens` com `claudeSessionPct`, `claudeSessionResetMin`, `claudeWeekPct`, `claudeWeekResetMin`, `codexSessionPct`, `codexSessionResetMin`, `codexWeekPct`, `codexWeekResetMin`, `claudeStale`, `codexStale` e `updatedAt` (`null` = sem dado), além das rotas de eventos/aprovação de agentes (`/api/agents*`) para a V8.

**Quando:** integrada após a V0–V5 do [assistente de voz](ASSISTENTE-DE-VOZ.md) no módulo unificado `firmware/main/hub.{h,c}`.

| Fase | Resultado | Checkpoint | Estado | Documento |
|---|---|---|---|---|
| U1 | Tela de uso 5 h e semana na rede de casa | CPU1 | Código pronto e validado (`--self-test` + `COM7`); falta decisão U1.2 e conferência visual presencial com PC ligado | [U1 — Tela de uso](painel-de-uso/U1-TELA-DE-USO.md) |
| U2 | Números também longe de casa | CPU2 | Código pronto e validado localmente (`test_rotas_locais.mjs` + `COM7`); falta `wrangler deploy` e teste no hotspot do celular | [U2 — Fora de casa](painel-de-uso/U2-FORA-DE-CASA.md) |
| U3 | Uso confiável e cotas separadas por conta | CPU3 | Planejada. Falha no uso real relatada em 29/11/2026, causa ainda não confirmada | [Revisão e múltiplas contas](#u3--revisão-da-tela-uso-e-múltiplas-contas) |

## U3 — Revisão da tela Uso e múltiplas contas

1. Reproduzir a falha com contas reais. Comparar leitura do provedor no Lumen, publicação MQTT, dados recebidos pela placa e exibição. Conferir se as porcentagens representam uso ou saldo, se o prazo de renovação bate e se a tela distingue dado ausente de 0% e leitura antiga de leitura atual.
2. Cadastrar perfis de conta no Lumen com apelidos editáveis. Avaliar as fontes disponíveis no Windows para consultar cada conta vinculada sem trocar o login ativo. Manter as credenciais no PC. A placa recebe identificador opaco, apelido, cotas, janelas, horários de renovação e estado da última leitura.
3. Versionar os dados de uso no MQTT. O formato atual tem um conjunto de campos por provedor. O novo deve permitir várias contas e várias cotas por conta. Preservar a leitura do formato anterior durante a atualização.
4. Na placa, manter os quadradinhos e as caixas por provedor. A tela Uso mostra cada provedor e a quantidade de contas. Ao tocar, listar todas as contas com apelido, cotas separadas e renovação. Mostrar no Antigravity as cotas por grupo de modelos quando a fonte as disponibilizar. Se uma conta exigir reconexão, indicar apenas essa conta e continuar atualizando as demais.

**Aceite CPU3.** Conferir as 3 contas do Antigravity e as 2 do Claude na mesma placa, manter Codex disponível e comparar os valores e as renovações com as fontes de cada conta. Testar reconexão, conta sem dados, leitura antiga e acesso pelo hotspot. A disponibilidade de leitura simultânea das três contas do Antigravity no Windows faz parte da investigação.

Referências de experiência e fontes de cota: [OpenUsage](https://github.com/robinebers/openusage/blob/main/README.md) · [Claude](https://github.com/robinebers/openusage/blob/main/docs/providers/claude.md) · [Antigravity](https://github.com/robinebers/openusage/blob/main/docs/providers/antigravity.md).

## Regras da etapa
- Nenhum token do Claude, Codex ou ChatGPT vai para a placa nem para o git.
- Código copiado ou adaptado do VibePulse leva a origem e a licença MIT no cabeçalho (`tools/tokenserver/tokenserver.py`).
- Cada checkpoint fechado vira um commit no main, com a evidência no arquivo da fase.
