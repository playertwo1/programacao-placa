# V5 — Persona e memória

> **Atualização 27/11/2026:** só o Mochi existe. As personas Sprout, Peach e Nimbus e a ferramenta `trocar_personagem` saíram na revisão ([R0](../firmware/R0-REVISAO-APLICADA.md)); a escolha de nome do CP5 está fechada em Mochi.

**Estado:** Implementada e validada via USB/reboot; CP5 aguardando aprovação do nome e teste presencial do usuário. **Checkpoint:** CP5. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** o assistente tem um personagem no estilo das personas da Segunda Mente e lembra das conversas anteriores, mesmo depois de reiniciar.

**Pré-requisito:** CP4 aprovado.

## Subfases
- [ ] **V5.1** Escrever o cartão do personagem (que combina com a aparência escolhida na V2.4) (nome, jeito, limites) inspirado nas personas da Segunda Mente; o usuário aprova o nome (D9). Implementados em `firmware/main/memory.c` (`persona_card_for`) os 4 cartões (`Mochi`, `Sprout`, `Peach` e `Nimbus`) no estilo Segunda Mente e injetados no `instructions` em `ai.c`; aguardando aprovação final do nome pelo usuário.
- [x] **V5.2** Ao fim de cada conversa, gerar um resumo curto e guardá-lo na flash (D10). Evidência: `summarize_conversation()` em `firmware/main/ai.c` roda após `AI_DONE` e grava na NVS `"memory"`/`"list"` via `memory_add()` (`firmware/main/memory.c`); validado na COM7 (`!MEM 1 O usuário tem um cachorro chamado Paçoca, que adora praia.`).
- [x] **V5.3** No início de cada conversa, enviar os resumos e as tarefas como contexto, dentro de um limite de tamanho. Evidência: `build_instructions()` injeta tarefas (`<= 640 B`) e memórias (`<= 1024 B`); após hard reset físico (`up_ms=9449`), `ask "Qual é o nome do meu cachorro e do que ele gosta?"` respondeu `"Seu cachorro se chama Paçoca e adora praia."` em `3190 ms` (primeiro texto; sem piora > 1 s frente à V3) com `min_int=19316` bytes.
- [x] **V5.4** Apagar os resumos mais antigos quando passar do limite. Evidência: poda FIFO por quantidade (`MEMORY_MAX_ITEMS=12`) e tamanho (`MEMORY_CTX_MAX=1024`) em `memory_add()`; validado na COM7 com `harness.py memories test_prune` (`OK memories prune_ok=1 count=12`).

## Aceite (CP5)
- Contar algo numa conversa, reiniciar a placa e perguntar: o assistente lembra.
- Com a memória ligada, o tempo medido no log não piora mais que 1 s em relação à V3.
