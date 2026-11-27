Trabalhe no repositório `C:\Users\notefael\projetos\coucou` (Lumen para Windows: Tauri 2 + tokio + Rust, interface em TypeScript), branch `main`.

Sua tarefa é a **fase Q2 da migração para MQTT**: o Lumen passa a falar com a placa ESP32 por MQTT, e saem o pareamento por código, a sincronização de tarefas por HTTP e a sala `/v1/bridge` do relay.

A placa já fala MQTT (fase Q1, firmware em `C:\Users\notefael\projetos\esp32-s3-amoled-2-16\firmware\main\mqtt_link.c` e `crypto_box.c`). O Lumen tem de ser compatível byte a byte com ela.

## Leia antes, nesta ordem

1. `C:\Users\notefael\projetos\esp32-s3-amoled-2-16\docs\roadmap\mqtt\PROTOCOLO.md`: o contrato. É a fonte da verdade.
2. `C:\Users\notefael\projetos\esp32-s3-amoled-2-16\docs\roadmap\mqtt\Q2-LUMEN.md`: as subfases Q2.1 a Q2.7 e o aceite.
   O mesmo trabalho está detalhado no próprio coucou em `docs/roadmap/l10-placa-mqtt.md` (L10.1 a L10.5; L10.6 e L10.7 ficam para depois). Marque as caixas da L10 conforme concluir, com a evidência.
3. `AGENTS.md` do coucou: idioma (frases novas de interface só em pt-BR na Fase L), testes e regras de git.
4. O código atual da ponte, em `windows/src-tauri/src/esp32_bridge/`:
   - `mod.rs` (861 linhas): runtime, pareamento, `run_relay_tick` e comandos Tauri.
   - `server.rs`: HTTP na porta 8787, com `/v1/pair`, `/v1/tasks/sync`, `/v1/media`, `/v1/voice` e `/api/*`.
   - `relay.rs`: `pull_bridge`, `post_bridge` e `put_usage`.
   - `crypto.rs`: AES-GCM e `derive_aes_key`.
   - `tokens_agents.rs`.
   - Também `windows/src-tauri/src/tasks/esp32_sync.rs`, `windows/src-tauri/src/secrets.rs` (`ESP32_INTERNAL_KEYS`), `windows/src-tauri/src/settings.rs` e `windows/src/settings/esp32.ts`.

## Contrato que tem de bater com a placa

Confira cada item no firmware citado.

- **Conexão:** MQTT 3.1.1 com TLS (`mqtts://host:8883`), usando `rumqttc` com rustls e as raízes de `webpki-roots`. O projeto já tem tokio, rustls 0.23 e ring.
  - client_id: `lumen-<sala>`.
  - keepalive: 60 s.
  - LWT: `sm/<sala>/presenca/lumen` = `0`, retido, QoS 1.
  - Ao conectar, publique `1` retido nesse mesmo tópico.
- **Chave:** a chave AES é o SHA-256 do texto da chave da sala (64 caracteres hex, os bytes ASCII do texto e não o hex decodificado). É o mesmo esquema do `derive_aes_key` atual.
- **Envelope:** `{"v":1,"from":"lumen","iv":"<b64 12 bytes>","ct":"<b64>","tag":"<b64 16 bytes>"}`.
  - Base64 padrão, com `=`.
  - AES-256-GCM com **AAD = bytes UTF-8 do texto de `from`**.
  - IV aleatório a cada mensagem.
  - Ignore mensagens com o próprio `from`. Rejeite envelope sem `from`.
- **Tarefas:** um tópico retido por tarefa, `sm/<sala>/tarefas/<entity_id>`, QoS 1. O texto claro é um `SyncEnvelope` v1:
  ```json
  {"contract_version":1,"entity_type":"todo","entity_id":"...","origin_role":"lumen","updated_at":1764240000,
   "payload":{"id":"...","text":"...","done":false,"due_ts":1764280800}}
  ```
  - `updated_at` fica **no topo** do envelope, em segundos Unix, e muda só quando o conteúdo muda.
  - Conflito: vence o maior `updated_at`. Em empate, mantém o local.
  - Apagar = publicar payload **vazio** retido no tópico da tarefa. Payload vazio recebido = apagar localmente, sem republicar.
  - Ao reconectar, depois de cerca de 3 s recebendo as retidas: uma tarefa que este aparelho já publicou ou recebeu e cuja retida não chegou foi apagada em outro aparelho. Apague localmente.
  - **Trava:** não apague nada se nenhuma retida chegou, ou se sumiria mais da metade da lista e mais de 3 tarefas. Nesse caso, republique. Rode essa limpeza só se o SUBACK de `tarefas/+` veio OK e a conexão ficou de pé a janela inteira.
- **Mídia:** assine `sm/<sala>/pc/midia`, que chega cifrado da placa com `{"action":"play_pause"|"next"|"prev"|"vol_up"|"vol_down"}`.
  - Chame o controle que já existe (`esp32_media_control` / `mochi/tools/media.rs`).
  - Publique em `sm/<sala>/pc/midia/estado` (retido, cifrado) `{"playing":bool,"title","artist"}` quando souber.
- **Voz pela rede local:** continua em `POST /v1/voice`. O bearer aceito passa a ser `hex(HMAC-SHA256(key = bytes do texto da chave da sala, msg = "voice"))`, em hex minúsculo, como em `sm_hmac_hex` no `crypto_box.c`. Aceite também as chaves pareadas antigas enquanto existirem.
- **Pareamento:** a placa mostra um QR com
  ```json
  {"t":"sm-mqtt","v":1,"uri":"mqtts://host:8883","u":"usuario","p":"senha","sala":"<12 [a-z0-9]>","k":"<64 hex>"}
  ```
  - No Lumen: um campo "Código da placa" onde o usuário cola esse JSON. Valide `t`, `v`, a sala e a chave.
  - Guarde URI, usuário, senha, sala e chave em `secrets.rs`, que não chegam ao webview.
  - Mostre na tela só o host, a sala e o estado da conexão, e se a placa está online (pela presença).

## O que remover (Q2.6)

- `server.rs`: `/v1/pair`, `/v1/tasks/sync` e `/v1/media`.
- `relay.rs` e `run_relay_tick`: `pull_bridge`, `post_bridge` e toda a parte de bridge. **Mantenha `put_usage`**: o painel de uso da placa depende dele até a fase Q5.
- O código de pareamento de 6 dígitos (arm, TTL, `pair_with_code`).
- Os secrets `esp32-bridge-keys` e `esp32-relay-room`, migrando o que for preciso para o bearer de voz. Os campos de sala do `settings/esp32.ts`.

Faça uma migração limpa: ao abrir pela primeira vez a versão nova, apague os secrets antigos depois de configurar o MQTT.

## Testes (Q2.7)

Use `rumqttd` como broker embutido em `dev-dependencies` (ou outro broker em processo) para não depender de rede. Cubra:
- ida e volta cifrada, chave errada e `from` adulterado;
- tarefa criada no Lumen publicada como retida;
- tarefa remota aplicada;
- conflito por `updated_at` (velho, empate, novo);
- apagar nos dois sentidos;
- limpeza ao reconectar, com e sem a trava;
- mídia: comando recebido chama o controle;
- bearer de voz igual a um vetor fixo. Gere o vetor com o `sm_hmac_hex` da placa, ou calcule com Python `hmac.new(b"<chave>", b"voice", "sha256").hexdigest()`, e coloque no teste.

Atualize `windows/tests/esp32-settings.test.mjs` para o campo novo. Rode `cargo test --lib` em `windows/src-tauri/`, e em `windows/` rode `npx tsc --noEmit`, `npm test` e `npm run build`.

## Regras

- Não conecte a nenhum broker real ou público. Você não tem credenciais. O teste real é do proprietário, depois.
- Não grave senha, chave da sala, tokens ou caminhos pessoais em código, testes, docs ou commits.
- Um commit por subfase (Q2.1 … Q2.7), em pt-BR, no padrão `feat(esp32): ...`, com push para `origin` (`playertwo1/lumen`). Nunca para `upstream` nem para `fork`.
- Não use `--force` nem `--no-verify`. Não adicione `.impeccable/config.json` nem `windows/design/personagens/codex-nova-persona/`.
- **Não faça release** nesta tarefa.
- Se algo do contrato estiver ambíguo ou parecer errado no firmware, pare e relate. Não invente uma variante.

## Relato final

Responda em pt-BR, em até 15 linhas:
- commits (hash e subfase);
- arquivos criados e removidos;
- resultado de cada comando de teste;
- o que foi para o NOT_RUN do proprietário: colar o código da placa, ver a placa online, tarefa ida e volta em menos de 5 s pelo hotspot, "próxima faixa" falada na placa trocando a música no PC.

Ao terminar, marque as subfases concluídas em `C:\Users\notefael\projetos\esp32-s3-amoled-2-16\docs\roadmap\mqtt\Q2-LUMEN.md`, com a evidência (comando ou commit). Nesse repositório, não faça commit.
