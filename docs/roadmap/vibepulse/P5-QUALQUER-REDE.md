# P5 — Fora de casa, pelo MQTT

**Estado:** Condicional a CPQ1. **Checkpoint:** CPP5. **Índice:** [VIBEPULSE](../VIBEPULSE.md).

**Resultado:** com a placa e o PC em redes diferentes, a faixa de agentes, o NEEDS YOU (com resposta), a previsão e o histórico chegam pelo broker. Substitui a fase Q5 do [roadmap MQTT](../MQTT.md).

**Pré-requisito:** CPQ1 (broker real) e Lumen com a L11.5 (publicação MQTT).

## Subfases
- [ ] **P5.1** `mqtt_link.c`: assinar `pc/agentes/status`, `pc/agentes/pedido`, `pc/uso` e `pc/max-tracker` (todos retidos) e entregar ao `hub.c` pelos mesmos caminhos da rede local.
- [ ] **P5.2** Decisão pelo MQTT: publicar em `pc/agentes/decisao` (`{"request_id","view_sha256","verdict","ts"}`, envelope com `from` autenticado). Rede local primeiro; MQTT quando a rede local não responder.
- [ ] **P5.3** Prioridade das fontes como no VibePulse: rede local vence; o MQTT só assume após 5 s sem rede local; dados do MQTT somem 20 s depois da última mensagem, se o Lumen sair.
- [ ] **P5.4** Com o MQTT ligado e recebendo, desligar as consultas HTTP de 1 s, 30 s e 5 min ao Lumen (e o `/v1/usage` do relay).

## Aceite (CPP5)
- Placa no hotspot do celular, PC em casa: alerta aparece em ≤ 3 s e Aprovar chega ao Claude Code em ≤ 3 s.
- Sem rede local nem MQTT: nada é aprovado e a placa mostra o último estado como "desatualizado".
