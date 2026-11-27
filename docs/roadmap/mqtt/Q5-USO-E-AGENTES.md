# Q5 — Uso e agentes por MQTT

**Estado:** Substituída em 27/11 pela [P5 — Fora de casa, pelo MQTT](../vibepulse/P5-QUALQUER-REDE.md), da etapa [VibePulse](../VIBEPULSE.md), que inclui faixa de agentes, NEEDS YOU com resposta, previsão e histórico. Mantida como histórico. **Checkpoint:** CPQ5. **Índice:** [MQTT](../MQTT.md).

**Resultado:** a placa recebe cotas do Claude/Codex e pedidos de aprovação de agentes por tópicos retidos, sem consultar o PC a cada 5 s e a cada 30 s, e o relay deixa de ser necessário para isso.

**Pré-requisito:** CPQ4 aprovado.

## Subfases
- [ ] **Q5.1** Lumen publica `pc/uso` retido (mesmos campos de `/api/tokens`) quando as cotas mudam.
- [ ] **Q5.2** Lumen publica `pc/agentes` retido com os pedidos pendentes; placa publica `pc/agentes/decisao`; Lumen aplica e limpa o pedido.
- [ ] **Q5.3** Placa: trocar `poll_usage` e `poll_agents` do `hub.c` pela assinatura desses tópicos.
- [ ] **Q5.4** Decidir se a agenda (`/v1/agenda` do relay) também passa para `pc/agenda`; se sim, o relay pode ser desativado.

## Aceite (CPQ5)
- Pedido de aprovação do Claude Code aparece na placa em menos de 2 s e a decisão volta ao PC.
- O `hub.c` não faz nenhuma requisição HTTP periódica com o MQTT conectado.
