# V8 — Painel dos agentes

**Estado:** Em andamento (V8.1 e V8.3–V8.6 implementadas e validadas em `tokenserver.py` + `COM7`; falta decisão/ativação dos hooks globais V8.2 no PC do usuário e teste presencial CP8). **Checkpoint:** CP8. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** a placa avisa quando o Claude Code ou o Codex termina e espera o usuário, mostra a cota (limite de 5 h e semanal, e quando renova) e deixa aprovar pedidos de permissão na tela, segurando 2 s nos perigosos (D28, D29).

**Pré-requisito:** CP7 aprovado e `tokenserver.py` ativo no PC.

## Subfases
- [x] **V8.1** Cota do Claude Code e do Codex reaproveitada diretamente da etapa [Painel de uso](../PAINEL-DE-USO.md) (`hub_usage_ui_open` em `firmware/main/hub.c`), sem duplicar tela.
- [ ] **V8.2** Pendente — decisão/ativação pelo usuário: o adaptador `tools/tokenserver/hook.py` (para hooks `Notification` e `PermissionRequest` do Claude Code / eventos do Codex, enviando apenas `basename` do diretório de projeto) está pronto e documentado em `tools/tokenserver/README.md`, aguardando o usuário registrá-lo em `~/.claude/settings.json` ou integrá-lo ao Lumen.
- [x] **V8.3** Aviso de `"Sua vez"` em `firmware/main/hub.c` (destaque âmbar, nome do agente e `basename` do projeto, exibido uma única vez por `turnId`; tocar dispensa e notifica `/api/agents/turn/dismiss`).
- [x] **V8.4** Atalho direto na tela de aviso de `"Sua vez"` para abrir a tela `Uso` (U1) e conferir a cota de 5 h / semana.
- [x] **V8.5** Tela de aprovação de comando (`hub_agent_ui_open`): exibe o comando completo; comandos comuns aprovam com um toque, enquanto comandos destrutivos (`rm -rf`, `git push --force`, `reset --hard`, `drop`, `publish`, `deploy`, `format`, etc.) exigem segurar o botão por `2000 ms` contínuos (`Segure 2 s`). Validada na `COM7` (`gate=1 decide=1` em `harness.py hub` e captura visual `v_agent_approve.png`).
- [x] **V8.6** Sem resposta na placa, o pedido expira em `115 s` em `tools/tokenserver/tokenserver.py` sem auto-aprovar nada, mantendo o prompt normal no terminal do PC. Validado em `tokenserver.py --self-test` (`Agent event/decide cycle OK`).

## Aceite (CP8)
- Verificado por autoteste e loopback na `COM7`: trava de 2 s bloqueia toques curtos (`gate=1`), comando completo aparece sem cortes na tela `480x480` e ciclo de decisão responde corretamente (`decide=1`).
- Pendente — teste presencial com 3 rodadas ao vivo do Claude Code / Codex no PC.
