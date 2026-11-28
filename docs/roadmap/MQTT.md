# Etapa: Ligação por MQTT (placa, Lumen e Segunda Mente)

**Estado:** Q1 em andamento (firmware); Q0 concluída em 28/11 (EMQX, placa, Lumen e celular conectados); Q2 e Q3 implementadas, aguardando broker. Atualizado em 28/11/2026.

**Objetivo:** placa, Lumen (app `coucou`, Rust/Tauri) e Segunda Mente (app `segundamente`, Flutter) conversam ao mesmo tempo por um broker MQTT na nuvem, dentro e fora de casa, com o conteúdo cifrado. Saem o BLE, o pareamento e a sincronização de tarefas pela rede local e a sala `/v1/bridge` do relay.

**Decisões e contrato:** [PROTOCOLO.md](mqtt/PROTOCOLO.md). **Princípio:** um contrato só para os três aparelhos; o que é grande (voz) continua HTTP na rede local.

Este arquivo é só um índice. Para trabalhar numa fase, leia apenas o documento dela.

| Fase | Resultado | Checkpoint | Estado | Documento |
|---|---|---|---|---|
| Q0 | Broker criado, uma credencial por aparelho, publicação e assinatura testadas no PC | CPQ0 | Concluída 28/11 | [Q0 — Broker](mqtt/Q0-BROKER.md) |
| Q1 | Placa sem BLE, com MQTT: pareamento por QR, tarefas, notificações e mídia | CPQ1 | Em andamento | [Q1 — Placa](mqtt/Q1-PLACA.md) |
| Q2 | Lumen sincroniza tarefas e recebe comandos de mídia por MQTT; pareamento e sala do relay removidos | CPQ2 | Implementada; Lumen 0.7.33 pareado pelo broker, CPQ2 real em andamento | [Q2 — Lumen](mqtt/Q2-LUMEN.md) |
| Q3 | Segunda Mente sincroniza tarefas e envia notificações por MQTT; BLE removido do app | CPQ3 | Implementada; Segunda Mente 1.0.21 pareado pelo broker, CPQ3 real em andamento | [Q3 — Segunda Mente](mqtt/Q3-SEGUNDA-MENTE.md) |
| Q4 | Três aparelhos juntos validados de ponta a ponta; sobras do caminho antigo apagadas | CPQ4 | Condicional a CPQ2 e CPQ3 | [Q4 — Ponta a ponta](mqtt/Q4-PONTA-A-PONTA.md) |
| Q5 | Uso e agentes por MQTT — **movida para a [P5](vibepulse/P5-QUALQUER-REDE.md)** da etapa [VibePulse](VIBEPULSE.md), que amplia o escopo | CPQ5 | Substituída pela P5 (27/11) | [Q5 — Uso e agentes](mqtt/Q5-USO-E-AGENTES.md) |

## Regras da etapa
- Nenhuma senha do broker, chave da sala ou token vai para o git (sdkconfig, secrets do coucou e armazenamento seguro do app).
- O broker nunca vê conteúdo: tudo fora de `presenca/` vai no envelope AES-GCM do protocolo.
- Q2 e Q3 podem andar em paralelo depois do CPQ1; cada uma é commit no repositório do próprio app.
- O caminho antigo só é apagado no aparelho que já passou no próprio checkpoint MQTT.
