# V8 — Painel dos agentes

**Estado:** Não iniciada. **Checkpoint:** CP8. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** a placa avisa quando o Claude Code ou o Codex termina e espera o usuário, mostra a cota (limite de 5 h e semanal, e quando renova) e deixa aprovar pedidos de permissão na tela, segurando 2 s nos perigosos (D28, D29).

**Pré-requisito:** CP7 aprovado (usa a ponte com o Lumen, V6).

## Subfases
- [ ] **V8.1** Cota do Claude Code e do Codex: reaproveitar a etapa [Painel de uso](../PAINEL-DE-USO.md) (tokenserver do VibePulse), sem fazer outra tela de cota aqui.
- [ ] **V8.2** Decidir como o Lumen recebe o aviso de "sua vez" e os pedidos de permissão: hooks do Claude Code e plugin do Codex, como no VibePulse e no esp32-agent-dashboard (Em aberto da revisão).
- [ ] **V8.3** Aviso de "sua vez": a tela muda de cor e mostra o projeto, uma vez por rodada; tocar dispensa.
- [ ] **V8.4** Ligar o aviso de "sua vez" à tela de uso do Painel de uso (U1), para ver a cota a partir do aviso.
- [ ] **V8.5** Aprovação na tela: mostra o comando inteiro; um toque aprova os comuns; os perigosos (apagar, push, publicar) pedem segurar 2 s (D29).
- [ ] **V8.6** Sem resposta na placa, o pedido continua valendo no PC; nada é aprovado por tempo esgotado.

## Aceite (CP8)
- Um agente que termina a vez faz a placa avisar em até 5 s, 3 vezes seguidas.
- Um pedido perigoso só é aprovado depois de segurar 2 s, e o comando inteiro aparece antes.
- A cota na placa bate com a mostrada pelo próprio Claude Code e Codex.
