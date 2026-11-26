# Etapa: Assistente de voz

**Estado:** V0 não iniciada. Atualizado em 26/11/2026.

**Objetivo:** a placa, na mesa, conversa por voz em português do Brasil depois de um toque na tela, anota tarefas, lembra das conversas e mostra tudo numa tela no estilo Segunda Mente. Sucesso: dizer "anota comprar leite" e ter resposta em até 3 segundos.

**Decisões:** [questionário 2026-11-26](../questionario/2026-11-26-assistente-de-voz.md). **Princípio:** a placa fala direto com o serviço de IA (D4); a chave é exclusiva da placa, com limite de gasto e fora do git (D5).

Este arquivo é só um índice. Para trabalhar numa fase, leia apenas o documento dela.

| Fase | Resultado | Checkpoint | Estado | Documento |
|---|---|---|---|---|
| V0 | Serviço de voz escolhido; a placa conecta e toca uma resposta | CP0 | Não iniciada | [V0 — Conexão com a IA](assistente-de-voz/V0-CONEXAO.md) |
| V1 | Telas no design Segunda Mente, a partir das imagens de referência | CP1 | Não iniciada | [V1 — Telas](assistente-de-voz/V1-TELAS.md) |
| V2 | Conversa por toque com tempo de resposta medido | CP2 | Não iniciada | [V2 — Conversa](assistente-de-voz/V2-CONVERSA.md) |
| V3 | Anotar, listar e concluir tarefas por voz | CP3 | Não iniciada | [V3 — Tarefas](assistente-de-voz/V3-TAREFAS.md) |
| V4 | Personagem e memória que sobrevive ao reinício | CP4 | Não iniciada | [V4 — Persona e memória](assistente-de-voz/V4-PERSONA-MEMORIA.md) |
| V5 | Cartão SD em uso pelo assistente | CP5 | Não iniciada | [V5 — Cartão SD](assistente-de-voz/V5-CARTAO-SD.md) |
| V6 | Lembretes com aviso na hora | CP6 | Não iniciada | [V6 — Lembretes](assistente-de-voz/V6-LEMBRETES.md) |
| V7 | Extras: casa, música, web, vários personagens | CP7 | Não iniciada | [V7 — Extras](assistente-de-voz/V7-EXTRAS.md) |

## Regras da etapa
- Os checkpoints são aprovados em ordem; o usuário testa na placa (COM7) antes de fechar cada um.
- Nenhuma chave, senha ou rede Wi-Fi entra no git: tudo fica em `firmware/sdkconfig` (menuconfig).
- Se V2 não chegar a 3 segundos, parar e reabrir o questionário antes de V3 (D13).
- Cada checkpoint fechado vira um commit no main, com a evidência no arquivo da fase.
