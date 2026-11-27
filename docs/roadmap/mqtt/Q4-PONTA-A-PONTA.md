# Q4 — Ponta a ponta e limpeza

**Estado:** Condicional a CPQ2 e CPQ3. **Checkpoint:** CPQ4. **Índice:** [MQTT](../MQTT.md).

**Resultado:** os três aparelhos funcionam juntos, inclusive quando um fica desligado, e o que sobrou do caminho antigo foi apagado.

**Pré-requisito:** CPQ2 e CPQ3 aprovados.

## Subfases
- [ ] **Q4.1** Roteiro de teste com os três ligados: 10 tarefas criadas, concluídas e apagadas alternando aparelho; registrar tempos.
- [ ] **Q4.2** Recuperação: desligar o celular, mexer em 3 tarefas na placa e no Lumen, religar e conferir que ele recebe tudo pelos tópicos retidos.
- [ ] **Q4.3** Revogar na placa e confirmar que Lumen e app param de decifrar até ler o QR novo.
- [ ] **Q4.4** Relay: apagar a rota `/v1/bridge` e o `handleBridge` do Worker (`relay/src/index.js`) e os casos dela em `tools/relay/test_rotas_locais.mjs`; publicar com `wrangler deploy` (com o OK do usuário).
- [ ] **Q4.5** Apagar os protótipos que o Lumen substituiu: `tools/lumen_bridge/` e as rotas de bridge do `tools/tokenserver/`.
- [ ] **Q4.6** Atualizar README e ROADMAP deste repositório e os docs F16/L9 dos apps.

## Aceite (CPQ4)
- 10 de 10 operações de tarefa convergem nos três aparelhos em menos de 5 s.
- Nenhuma tarefa duplicada nem perdida após o teste de recuperação.
- `/v1/bridge/<sala>` responde 404 no Worker publicado.
