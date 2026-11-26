# U2 — Números fora de casa

**Estado:** Não iniciada. **Checkpoint:** CPU2. **Índice:** [PAINEL-DE-USO](../PAINEL-DE-USO.md).

**Resultado:** com a placa em outra rede (celular, outro lugar), a tela de uso continua mostrando os números, desde que o PC esteja ligado.

**Pré-requisito:** CPU1 aprovado. Esperar o teste do relay no assistente de voz (D22 da [revisão](../../questionario/2026-11-26-revisao-referencias.md), fase V1 Relay), para usar um relay só.

## Subfases
- [ ] **U2.1** Escolher o transporte: o "relay de números" do VibePulse (Cloudflare Worker na conta do usuário, URL secreta, só números — `docs/relay.md`) ou o mesmo relay que o assistente de voz adotar.
- [ ] **U2.2** Publicar os números do PC no relay, no máximo a cada 5 minutos.
- [ ] **U2.3** Placa: tentar a rede de casa primeiro e usar o relay só se ela falhar; nunca registrar a URL secreta no log.

## Aceite (CPU2)
- Placa no hotspot do celular mostra os mesmos números que em casa (com até 5 min de atraso).
- Só números passam pelo relay: nenhum token, projeto ou conversa.
