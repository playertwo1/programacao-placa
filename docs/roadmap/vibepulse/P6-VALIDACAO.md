# P6 — Validação com agentes de verdade

**Estado:** Condicional a CPP2 e CPP5. **Checkpoint:** CPP6. **Índice:** [VIBEPULSE](../VIBEPULSE.md).

**Resultado:** o fluxo completo funciona no uso real, inclusive os casos em que nada deve ser aprovado. O próprio VibePulse nunca validou o NEEDS YOU numa placa física; esta fase é a nossa prova.

**Pré-requisito:** CPP2 e CPP5; L11 do Lumen e F17-08 do Segunda Mente concluídas.

## Subfases
- [ ] **P6.1** Claude Code, pergunta com opção recomendada: Aprovar na placa → o Claude segue com aquela opção (registrar a versão do Claude Code; o formato `updatedInput` não é documentado e pode mudar).
- [ ] **P6.2** Claude Code, permissão: Negar na placa → o Claude recebe a recusa.
- [ ] **P6.3** Codex, `cargo test` (faixa segura) aprovado pela placa; `rm -rf` só mostra Deixar no PC.
- [ ] **P6.4** Ninguém toca: depois do prazo (120 s) a pergunta aparece no terminal e nada é aprovado; PC desligado no meio: nada é aprovado.
- [ ] **P6.5** Mesmo pedido no celular e na placa: o primeiro que responde vale, o outro some em ≤ 3 s.
- [ ] **P6.6** Conferência no MQTTX e nos logs: nenhum texto de pergunta, comando ou segredo em claro.

## Aceite (CPP6)
- P6.1 a P6.6 registrados com data, versões (Claude Code, Codex, Lumen, firmware) e capturas.
