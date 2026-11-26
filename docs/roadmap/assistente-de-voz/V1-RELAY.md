# V1 — Relay na Cloudflare

**Estado:** Não iniciada. **Checkpoint:** CP1. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** sabe-se se o backend do ChatGPT aceita chamadas vindas de um Cloudflare Worker na conta do usuário. Se aceitar, o token de renovação do ChatGPT mora no Worker e a placa guarda só uma chave própria, revogável (D22). Se não aceitar, continua a D14 (token na placa) e o resultado fica registrado.

**Pré-requisito:** CP0 aprovado (D34).

## Subfases
- [ ] **V1.1** Ler o relay do VibePulse (`tools/interaction-relay/`, `docs/relay.md`, `docs/interaction-relay.md`) e anotar o que reaproveitar: autenticação, limites de corpo, Durable Object.
- [ ] **V1.2** Usuário cria ou entra na conta da Cloudflare (plano grátis, D35); Claude prepara o Worker com `wrangler`, sem segredo no git.
- [ ] **V1.3** Teste do PC pelo Worker: `/transcribe` com um WAV de 4 s (~128 KB) e `/codex/responses` em SSE, com o token guardado como segredo do Worker. Medir o tempo contra a chamada direta.
- [ ] **V1.4** Se o teste passar: Worker renova o token sozinho e aceita só a chave da placa (comparação em tempo constante); chave revogável trocando o segredo.
- [ ] **V1.5** Se o teste passar: firmware chama o Worker em vez do ChatGPT; o token do ChatGPT sai do menuconfig e da NVS da placa.
- [ ] **V1.6** Registrar o resultado no questionário de revisão: D22 confirmada ou volta à D14; D27 e D32 seguem ou voltam à mesa.

## Aceite (CP1)
- Teste registrado com o resultado (aceito ou bloqueado) e os tempos medidos.
- Se aceito: 3 perguntas seguidas na placa pelo Worker, e nenhum token do ChatGPT na flash da placa (busca na NVS lida pela serial).
- Nenhum segredo no git nem em log.
