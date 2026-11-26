# V1 — Relay na Cloudflare

**Estado:** Concluída 26/11 — teste bloqueado: o ChatGPT recusa chamadas vindas da Cloudflare; continua a D14 (token na placa). **Checkpoint:** CP1. **Índice:** [ASSISTENTE-DE-VOZ](../ASSISTENTE-DE-VOZ.md).

**Resultado:** sabe-se se o backend do ChatGPT aceita chamadas vindas de um Cloudflare Worker na conta do usuário. Se aceitar, o token de renovação do ChatGPT mora no Worker e a placa guarda só uma chave própria, revogável (D22). Se não aceitar, continua a D14 (token na placa) e o resultado fica registrado.

**Pré-requisito:** CP0 aprovado (D34).

## Subfases
- [x] **V1.1** Ler o relay do VibePulse (`tools/interaction-relay/`, `docs/relay.md`, `docs/interaction-relay.md`) e anotar o que reaproveitar: autenticação, limites de corpo, Durable Object. Evidência: reaproveitados a chave Bearer com `crypto.subtle.timingSafeEqual` e o Durable Object em SQLite, em `relay/src/index.js`.
- [x] **V1.2** Usuário cria ou entra na conta da Cloudflare (plano grátis, D35); Claude prepara o Worker com `wrangler`, sem segredo no git. Evidência: `assistente-relay` publicado em 26/11/2026 (wrangler 4.168.0, conta já logada); `/v1/ping` responde 200 com a chave certa e 401 com chave errada; chave em `tools/relay/segredo.json` (fora do git).
- [x] **V1.3** Teste do PC pelo Worker: `/transcribe` e `/codex/responses` em SSE, com o token guardado como segredo do Worker. Medir o tempo contra a chamada direta. Evidência: `tools/relay/testar.py`, WAV de 82 KB ("anota comprar leite"), 26/11/2026 — direto do PC 3/3 ok (mediana: transcrição 857 ms, primeiro pedaço 1249 ms, total 2306 ms); pelo Worker 0/3: a renovação em auth.openai.com funcionou (146 ms), mas chatgpt.com responde HTTP 403 em 8 ms com a página "Unable to load site ... If you are using a VPN, try turning it off" para o IP de saída da Cloudflare.
- [ ] ~~**V1.4**~~ Não se aplica (teste bloqueado).
- [ ] ~~**V1.5**~~ Não se aplica (teste bloqueado): o token do ChatGPT continua na placa (D14).
- [x] **V1.6** Registrar o resultado no questionário de revisão: D22 volta à D14; D27 (ponte pelo relay) e D32 (agenda pelo relay) seguem, porque não passam pelo chatgpt.com. Evidência: D41 em `docs/questionario/2026-11-26-revisao-referencias.md`.

## Aceite (CP1)
Aprovado em 26/11/2026 com o resultado "bloqueado": o teste está registrado com os tempos (V1.3), e nenhum segredo foi para o git ou para o log. Não contornar o bloqueio do chatgpt.com (é proteção contra robôs).
Limpeza em 26/11/2026: o repasse ao ChatGPT saiu do Worker, a migração v2 apagou o TokenStore com o token guardado, e os segredos CHATGPT_REFRESH_TOKEN e CHATGPT_ACCOUNT_ID foram apagados; resta só RELAY_KEY (`/v1/ping` 200, `/v1/responses` 404).

- Teste registrado com o resultado (aceito ou bloqueado) e os tempos medidos.
- Se aceito: 3 perguntas seguidas na placa pelo Worker, e nenhum token do ChatGPT na flash da placa (busca na NVS lida pela serial).
- Nenhum segredo no git nem em log.
