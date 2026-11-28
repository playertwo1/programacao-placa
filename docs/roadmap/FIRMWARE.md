# Etapa: Firmware enxuto (revisão de 27/11/2026)

**Estado:** R0 concluída em 27/11; R4 em andamento (R4.2, R4.4 e R4.5 feitas); R2 concluída; R3.1–R3.4 concluídas e R3.5 pendente; R1 não iniciada. Atualizado em 28/11/2026.

**Objetivo:** firmware da placa sem código morto nem repetido, com a RAM interna folgada e um build de uso sem as ferramentas de teste, e tudo conferido na placa física. Não muda funções para o usuário.

**Origem:** revisão completa do projeto em 27/11/2026 (sessão de revisão; resultados em [R0](firmware/R0-REVISAO-APLICADA.md)). **Princípio:** cada mudança mede antes e depois (`python -m esp_idf_size build/amoled_base.map` e `!h ping` na `COM7`).

Este arquivo é só um índice. Para trabalhar numa fase, leia apenas o documento dela.

| Fase | Resultado | Checkpoint | Estado | Documento |
|---|---|---|---|---|
| R0 | Revisão aplicada: BLE fora, persistência em flash, PSRAM de verdade, fontes e widgets enxutos, Bento parcial | CPR0 | Concluída 27/11 | [R0 — Revisão aplicada](firmware/R0-REVISAO-APLICADA.md) |
| R1 | O que a USB não conferiu, conferido na placa física | CPR1 | Não iniciada | [R1 — Conferências na placa](firmware/R1-CONFERENCIAS.md) |
| R2 | Interface com um só conjunto de cores e construtores; sem cópias de buffers | CPR2 | Concluída na COM7 | [R2 — Código comum da interface](firmware/R2-INTERFACE-COMUM.md) |
| R3 | Build de uso sem harness, telas de prévia e autotestes, com o build de teste mantido | CPR3 | R3.5 e teste serial do build de uso pendentes | [R3 — Build de uso](firmware/R3-BUILD-DE-USO.md) |
| R4 | Repositório e documentação sem sobras do BLE e dos protótipos | CPR4 | Em andamento | [R4 — Repositório e docs](firmware/R4-REPOSITORIO.md) |

**Auditoria de 28/11:** estabilidade, segurança, desempenho e rede, com métricas antes e depois em [AUDITORIA-2026-11-28](firmware/AUDITORIA-2026-11-28.md).

## Regras da etapa
- O harness pela USB continua funcionando no build de teste em todas as fases; é por ele que a placa é validada.
- Nenhuma fase pode aumentar a RAM interna estática acima de 117.874 B (DIRAM em 27/11) sem justificar no arquivo da fase.
- Dados do usuário (tarefas, alarmes, memórias em `/data`) nunca são apagados por uma fase; mudanças de formato migram.
- Cada checkpoint fechado vira um commit no main, com a evidência no arquivo da fase.
