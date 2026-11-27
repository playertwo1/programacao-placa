# U2 — Números fora de casa

**Estado:** Em andamento (U2.1–U2.3 implementadas e validadas localmente; falta `wrangler deploy` autorizado e teste presencial no hotspot para CPU2). **Checkpoint:** CPU2. **Índice:** [PAINEL-DE-USO](../PAINEL-DE-USO.md).

**Resultado:** com a placa em outra rede (celular, outro lugar), a tela de uso continua mostrando os números, desde que o PC esteja ligado.

**Pré-requisito:** CPU1 aprovado e relay único compartilhado com o assistente (D22).

## Subfases
- [x] **U2.1** Transporte unificado escolhido: o mesmo Cloudflare Worker `assistente-relay` da V1 (`relay/src/index.js` + `relay/wrangler.jsonc`) recebeu o Durable Object `HubStore` (migração `v3` `new_sqlite_classes = ["HubStore"]`) servindo `PUT/GET /v1/usage` autenticado por `X-Relay-Key`, aceitando apenas campos numéricos/booleanos de uso e rejeitando strings arbitrárias com `400`. Validado localmente via `node tools/relay/test_rotas_locais.mjs` (`PUT/GET /v1/usage + validacao estrita 400: OK`).
- [x] **U2.2** Publicação do PC no relay com limite mínimo de 5 minutos (`300 s`): modo `--publish-relay` implementado em `tools/tokenserver/tokenserver.py` filtrando estritamente porcentagens, minutos de reset, flags `*Stale` e `updatedAt`. Validado em `tokenserver.py --self-test` (`build_usage_payload filter OK`).
- [x] **U2.3** Placa (`firmware/main/hub.c`): tenta primeiro a URL local (`usage_url`) e, se falhar e `relay_url` + `relay_key` estiverem configurados, consulta `GET /v1/usage` no relay via HTTPS (mbedTLS em PSRAM), sem jamais registrar `relay_key` ou URLs secretas em log.
- [ ] **Deploy e validação em campo (CPU2):** Pendente — aprovação do usuário para rodar `cd relay && npx wrangler deploy` e teste presencial com a placa conectada ao hotspot do celular.

## Aceite (CPU2)
- Pendente — teste presencial no hotspot do celular após `wrangler deploy`.
- Verificado por teste automatizado: só números e booleanos passam por `/v1/usage`; nenhum token, nome de projeto ou conversa é aceito.
