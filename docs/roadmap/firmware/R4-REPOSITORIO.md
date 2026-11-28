# R4 — Repositório e docs

**Estado:** Em andamento (R4.2 e R4.5 em 27/11, R4.4 em 28/11). **Checkpoint:** CPR4. **Índice:** [FIRMWARE](../FIRMWARE.md).

**Resultado:** o repositório só tem o que está em uso e os docs descrevem a placa como ela é hoje (MQTT, sem BLE).

**Pré-requisito:** CPR0. A R4.3 depende do CPQ4 do [roadmap MQTT](../MQTT.md).

## Subfases
- [ ] **R4.1** Decidir quais imagens de `docs/design/referencias/` (cerca de 30 novas, ~5 MB: variantes de cor do início, tamanhos de fonte da conversa, GIFs do chibi) ficam no git; mover o resto para a pasta do projeto no Drive.
- [x] **R4.2** Docs do assistente de voz: marcar no topo de `V6-PONTE-LUMEN.md` e `V7-PONTE-CELULAR.md` o que passou para o MQTT (feito em 27/11) e, no `V5-PERSONA-MEMORIA.md`, que só o Bento existe.
- [ ] **R4.3** Depois do CPQ4: apagar `tools/lumen_bridge/` e as rotas de bridge do `tools/tokenserver/` (o Lumen nativo substitui), e `tools/chatgpt_oauth/probe.py` e `tools/relay/testar.py` (provas da V0/V1).
- [x] **R4.4** README: seção de hardware com os pinos e o mapa de partições atual (`storage` em FAT), e como gravar sem perder `/data`. Pinos conferidos no BSP e no código do botão, offsets na tabela binária gerada e procedimento `app-flash` validado na COM7 com 14 tarefas e 12 memórias preservadas.
- [x] **R4.5** `ROADMAP.md` raiz: pendências presenciais sem itens de BLE, com links para R1 e Q0.

## Aceite (CPR4)
- `grep -rni "ble\b\|nimble\|bluetooth" README.md ROADMAP.md docs/roadmap/*.md` só encontra menções históricas marcadas como substituídas.
- Tamanho do clone medido antes/depois (`git count-objects -vH`).
