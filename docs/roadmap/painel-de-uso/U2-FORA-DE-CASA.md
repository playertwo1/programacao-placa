# U2 — Números fora de casa

**Estado:** Em andamento (`wrangler deploy` publicado e rotas validadas em produção em 27/11/2026; resta apenas teste presencial com a placa no hotspot do celular para fechar CPU2). **Checkpoint:** CPU2. **Índice:** [PAINEL-DE-USO](../PAINEL-DE-USO.md).

**Resultado:** com a placa em outra rede (celular, outro lugar), a tela de uso continua mostrando os números, desde que o PC esteja ligado.

**Pré-requisito:** CPU1 aprovado e relay único compartilhado com o assistente (D22).

## Subfases
- [x] **U2.1** Transporte unificado escolhido: o mesmo Cloudflare Worker `assistente-relay` da V1 (`relay/src/index.js` + `relay/wrangler.jsonc`) recebeu o Durable Object `HubStore` (migração `v3` `new_sqlite_classes = ["HubStore"]`) servindo `PUT/GET /v1/usage` autenticado por `Authorization: Bearer <RELAY_KEY>`, aceitando apenas campos numéricos/booleanos de uso e rejeitando strings arbitrárias com `400`. Validado localmente via `node tools/relay/test_rotas_locais.mjs` (`PUT/GET /v1/usage + validacao estrita 400: OK`).
- [x] **U2.2** Publicação do PC no relay com limite mínimo de 5 minutos (`300 s`): modo `--publish-relay` implementado em `tools/tokenserver/tokenserver.py` filtrando estritamente porcentagens, minutos de reset, flags `*Stale` e `updatedAt`. Validado em `tokenserver.py --self-test` (`build_usage_payload filter OK`).
- [x] **U2.3** Placa (`firmware/main/hub.c`): tenta primeiro a URL local (`usage_url`) e, se falhar e `relay_url` + `relay_key` estiverem configurados, consulta `GET /v1/usage` no relay via HTTPS (mbedTLS em PSRAM), sem jamais registrar `relay_key` ou URLs secretas em log.
- [x] **Deploy em produção na Cloudflare:** publicado via `npx wrangler deploy` em 27/11/2026 (`Version ID: 09190e5f-a3df-4201-8d95-3e4e68860d31`, Durable Object `HubStore` ativo); validado em produção (`/v1/ping` 401/200, `/v1/usage` PUT/GET 200 e validação estrita 400).
- [ ] **Validação em campo (CPU2):** Pendente — teste presencial com a placa conectada ao hotspot do celular.

## Aceite (CPU2)
- Pendente — teste presencial no hotspot do celular.
- Verificado em produção: só números e booleanos passam por `/v1/usage`; nenhum token, nome de projeto ou conversa é aceito.
