# P5 — Fora de casa, pelo MQTT

**Estado:** P5.1–P5.4 implementadas na placa. CPP5 real: NOT_RUN (Q0 e L11.5). **Checkpoint:** CPP5. **Índice:** [VIBEPULSE](../VIBEPULSE.md).

**Resultado:** com a placa e o PC em redes diferentes, a faixa de agentes, o NEEDS YOU (com resposta), a previsão e o histórico chegam pelo broker. Substitui a fase Q5 do [roadmap MQTT](../MQTT.md).

**Pré-requisito do CPP5:** CPQ1 (broker real) e Lumen com a L11.5 (publicação MQTT).

## Subfases
- [x] **P5.1** `mqtt_link.c`: assinar `pc/agentes/status`, `pc/agentes/pedido`, `pc/uso` e `pc/max-tracker` (todos retidos) e entregar ao `hub.c` pelos mesmos parsers da rede local. Autoteste injeta os quatro tópicos, limpa o pedido vazio e rejeita outra chave e adulteração de `from`.
- [x] **P5.2** Decisão pelo MQTT: publicar em `pc/agentes/decisao` (`{"request_id","view_sha256","verdict","ts"}`, envelope com `from` autenticado). Rede local primeiro; MQTT quando a rede local não responder, com o mesmo pedido válido e autorizado no canal remoto. Publicação real e confirmação no Lumen: NOT_RUN.
- [x] **P5.3** Prioridade das fontes como no VibePulse: rede local vence; o MQTT só assume após 5 s sem rede local; a fonte MQTT expira 20 s depois da última mensagem válida. O relógio simulado cobre prioridade LAN, limites de 5 s e 20 s, e retorno à LAN. A tela mantém o cache sinalizado como desatualizado e o hub bloqueia a decisão sem pedido de uma fonte válida.
- [x] **P5.4** Com o MQTT ligado e recebendo, desligar as consultas HTTP de 1 s, 30 s e 5 min ao Lumen (e o `/v1/usage` do relay). O agendador suspende esses ciclos enquanto o MQTT for a fonte ativa. O `/v1/ping` de 15 s pode disparar uma consulta de status ao detectar a ponte local acessível. Verificação com broker: NOT_RUN.

A L11.5 precisa republicar um snapshot autenticado dentro da janela de 20 s mesmo quando os dados estiverem estáveis, para manter a fonte MQTT ativa.

## Evidência na COM7 (28/11/2026)
- Build ESP-IDF 6.1.1 e gravação da partição do aplicativo com verificação de hash. DIRAM estática de 117.794 B, 80 B abaixo do teto de 117.874 B. O buffer do tópico recebido e os dados MQTT ficam na PSRAM.
- Autoteste MQTT sem broker: 17/17 (9 casos anteriores e 8 da P5). Ping OK, com 140.451 B de RAM interna livre e 4.128.656 B de PSRAM livre no momento da medição.
- Antes e depois da gravação: 14 tarefas (2 pendentes) e 12 memórias.

## Aceite (CPP5)
- Placa no hotspot do celular, PC em casa: alerta aparece em ≤ 3 s e Aprovar chega ao Claude Code em ≤ 3 s.
- Sem rede local nem MQTT: nada é aprovado e a placa mostra o último estado como "desatualizado".
