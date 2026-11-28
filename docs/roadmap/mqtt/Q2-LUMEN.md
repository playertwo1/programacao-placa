# Q2 — Lumen (coucou)

**Estado:** Implementada e testada (aguardando validação real CPQ2 do proprietário). **Checkpoint:** CPQ2. **Índice:** [MQTT](../MQTT.md).

**Resultado:** o Lumen (`coucou/windows/src-tauri/src/esp32_bridge/`) sincroniza tarefas e executa comandos de mídia pelo MQTT; o pareamento por código, a sincronização por HTTP e a sala do relay saem do app.

**Pré-requisito:** CPQ1 aprovado.

Roadmap detalhado no próprio app: `coucou/docs/roadmap/l10-placa-mqtt.md` (L10).

Mapa atual (27/11): `mod.rs` (runtime, pareamento, relay tick), `server.rs` (HTTP 8787: `/v1/pair`, `/v1/tasks/sync`, `/v1/media`, `/v1/voice`, `/api/*`), `relay.rs` (cliente `/v1/bridge` e `/v1/usage`), `crypto.rs` (AES-GCM igual ao da placa), `tasks/esp32_sync.rs` (envelopes `origin_role` `esp32`), `settings/esp32.ts` (ajustes).

## Subfases
- [x] **Q2.1** Adicionar `rumqttc` (tokio + rustls, já no projeto) e um módulo `esp32_bridge/mqtt.rs`: conecta, presença `lumen` com LWT, reconexão. *(commit `7ae80045`; `cargo test --lib esp32_bridge::crypto` + `esp32_bridge::mqtt`)*
- [x] **Q2.2** Ajustes: campo "código da placa" que aceita o JSON `sm-mqtt` colado (ou lido de imagem do QR); guardar URI, usuário, senha, sala e chave em `secrets.rs`, nunca no webview. *(commit `37f36d99`; `npx tsc --noEmit`, `esp32-settings.test.mjs` 8/8)*
- [x] **Q2.3** Tarefas: reaproveitar `tasks/esp32_sync.rs` — importar envelopes recebidos em `tarefas/+` e publicar um tópico retido por tarefa alterada no `TaskStore`, com `updated_at` real. *(commit `8d02f173`; `cargo test --lib esp32_sync` 5/5)*
- [x] **Q2.4** Mídia: assinar `pc/midia` e chamar `esp32_media_control`; publicar `pc/midia/estado` retido. *(commit `82162f7b`; `cargo check --lib`)*
- [x] **Q2.5** Voz pela rede local continua em `/v1/voice`; trocar a autenticação por chaves de pareamento por um bearer derivado da chave da sala (HMAC da chave com o texto `voice`). *(commit `61ab03e3`; `loopback_voice_accepts_mqtt_hmac_bearer_vector`)*
- [x] **Q2.6** Remover: `/v1/pair`, `/v1/tasks/sync`, `/v1/media` do `server.rs`; `pull_bridge`/`post_bridge` do `relay.rs` e a parte de bridge do `run_relay_tick`; código de pareamento armado; secrets `esp32-bridge-keys` e `esp32-relay-room`; campos de sala do `settings/esp32.ts`. Manter `put_usage` até a Q5. *(commit `0c249ea4`; `cargo test --lib esp32_bridge` 30/30)*
- [x] **Q2.7** Testes: `cargo test` com broker embutido (`rumqttd`) cobrindo tarefa ida e volta, apagar, conflito por `updated_at`, trava de limpeza e mídia; atualizar `tests/esp32-settings.test.mjs`. *(commit `60bc9583`; `cargo test --lib`, `npx tsc --noEmit`, `npm test` 795/795, `npm run build`)*

## Aceite (CPQ2)
- Tarefa criada no Lumen aparece na placa em menos de 5 s, e vice-versa, com o PC fora da rede da placa (hotspot do celular).
- "Próxima faixa" falada na placa troca a música no PC.
- `cargo test --workspace` verde; nenhuma rota `/v1/pair` ou `/v1/tasks/sync` responde.
