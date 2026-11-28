# V5 — Persona e memória

> **28/11/2026:** o dono escolheu Bento. As outras personas e a ferramenta `trocar_personagem` já haviam saído na [revisão R0](../firmware/R0-REVISAO-APLICADA.md).

**Estado:** Implementada e validada via USB/reboot; nome aprovado e teste presencial do CP5 pendente. **Checkpoint:** CP5. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** o assistente tem um personagem no estilo das personas da Segunda Mente e lembra das conversas anteriores, mesmo depois de reiniciar.

**Pré-requisito:** CP4 aprovado.

## Subfases
- [x] **V5.1** Definir a persona e aprovar o nome (D9). Bento foi aprovado pelo dono em 28/11/2026. O cartão em `firmware/main/memory.c` é usado nas instruções de conversa em `ai.c`.
- [x] **V5.2** Ao fim de cada conversa, gerar um resumo curto e guardá-lo na flash (D10). Evidência: `summarize_conversation()` em `firmware/main/ai.c` roda após `AI_DONE` e grava na NVS `"memory"`/`"list"` via `memory_add()` (`firmware/main/memory.c`); validado na COM7 (`!MEM 1 O usuário tem um cachorro chamado Paçoca, que adora praia.`).
- [x] **V5.3** No início de cada conversa, enviar os resumos e as tarefas como contexto, dentro de um limite de tamanho. Evidência: `build_instructions()` injeta tarefas (`<= 640 B`) e memórias (`<= 1024 B`); após hard reset físico (`up_ms=9449`), `ask "Qual é o nome do meu cachorro e do que ele gosta?"` respondeu `"Seu cachorro se chama Paçoca e adora praia."` em `3190 ms` (primeiro texto; sem piora > 1 s frente à V3) com `min_int=19316` bytes.
- [x] **V5.4** Apagar os resumos mais antigos quando passar do limite. Evidência: poda FIFO por quantidade (`MEMORY_MAX_ITEMS=12`) e tamanho (`MEMORY_CTX_MAX=1024`) em `memory_add()`; validado na COM7 com `harness.py memories test_prune` (`OK memories prune_ok=1 count=12`).

## Aceite (CP5)
- Contar algo numa conversa, reiniciar a placa e perguntar: o assistente lembra.
- Com a memória ligada, o tempo medido no log não piora mais que 1 s em relação à V3.
