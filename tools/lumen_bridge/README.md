# Lumen Bridge (`tools/lumen_bridge`)

Ponte HTTP local no Windows para integrar o assistente ESP32-S3 AMOLED com o PC (fases **V6** — ponte de voz/tarefas e **V12.2** — controle de mídia), usando apenas a biblioteca padrão do Python 3.12.

## Uso rápido

Iniciar o servidor local:

```powershell
C:\Users\notefael\.espressif\python_env\idf6.1_py3.12_env\Scripts\python.exe tools/lumen_bridge/bridge.py --host 127.0.0.1 --port 8787
```

Armar um código de pareamento de 6 dígitos (antes ou durante a execução do servidor):

```powershell
C:\Users\notefael\.espressif\python_env\idf6.1_py3.12_env\Scripts\python.exe tools/lumen_bridge/bridge.py --pair-code 654321
```

Revogar todas as chaves salvas:

```powershell
C:\Users\notefael\.espressif\python_env\idf6.1_py3.12_env\Scripts\python.exe tools/lumen_bridge/bridge.py --revoke
```

Executar o autoteste isolado:

```powershell
C:\Users\notefael\.espressif\python_env\idf6.1_py3.12_env\Scripts\python.exe tools/lumen_bridge/bridge.py --self-test
```

## Opções CLI

| Flag | Padrão | Descrição |
| --- | --- | --- |
| `--host` | `127.0.0.1` | Endereço de escuta HTTP |
| `--port` | `8787` | Porta de escuta HTTP |
| `--pair-code <6 dígitos>` | — | Arma o código de 6 dígitos em `state.json` e sai |
| `--revoke` | `false` | Apaga todas as chaves de `state.json` e sai |
| `--state-dir <dir>` | diretório do script | Diretório onde `state.json` e `tasks_sync.json` são gravados |
| `--self-test` | `false` | Sobe servidor temporário em `127.0.0.1:0` com `--state-dir` efêmero, valida todos os endpoints e imprime `SELF-TEST OK` |

## Persistência

- `<state-dir>/state.json`: armazena `pair_code` (limpo após o primeiro pareamento válido) e `keys` (lista de chaves hexadecimais de 32 bytes revogáveis).
- `<state-dir>/tasks_sync.json`: lista de envelopes `SyncEnvelope` v1 compatíveis com `segundamente`:
  ```json
  {
    "contract_version": 1,
    "entity_id": "task-1",
    "updated_at": 1700000001,
    "payload": {
      "id": "task-1",
      "text": "Comprar leite",
      "done": false,
      "due_ts": null
    }
  }
  ```

## Endpoints HTTP

### 1. `GET /v1/ping` (público)
- Resposta `200`: `{"ok": true, "service": "lumen-bridge"}`

### 2. `POST /v1/pair` (público)
- Entrada: `{"code": "123456", "device_id": "esp32-s3"}`
- Valida o código em tempo constante (`hmac.compare_digest`), invalida `pair_code` após uso, gera chave de 32 bytes hex e persiste em `state.json`.
- Resposta `200`: `{"ok": true, "key": "<hex>"}` (ou `401` se inválido/não armado).

### Endpoints autenticados (`Authorization: Bearer <key>`)

Todos validam a chave via `hmac.compare_digest` contra `state.json` e retornam `401` se inválida ou revogada.

#### 3. `POST /v1/voice`
- Aceita `application/json` `{"text": "...", "mock": bool}` ou `audio/wav` binário.
- Com `mock: true`, responde deterministicamente `heard=text` e `answer="Lumen: recebido <text>"`.
- Sem `mock`, usa `tools/chatgpt_oauth/auth.json` (se presente e online) ou fallback seguro em pt-BR sem falhar offline.
- Sempre sintetiza WAV PCM16 mono 22050 Hz via Windows SAPI (`System.Speech`) em arquivo temporário removido logo após a leitura.
- Resposta `200`: `{"ok": true, "heard": "...", "answer": "...", "sample_rate": 22050, "wav_b64": "..."}`

#### 4. `POST /v1/tasks/sync`
- Entrada: `{"envelopes": [...]}`
- Faz upsert deduplicando por `entity_id` (mantendo o `updated_at` mais recente) e salva em `tasks_sync.json`.
- Resposta `200`: `{"ok": true, "envelopes": [...], "count": <int>}`

#### 5. `POST /v1/media`
- Entrada: `{"action": "play_pause"|"next"|"prev"|"vol_up"|"vol_down", "dry_run": bool}`
- Quando `dry_run` é `false`, envia o evento de teclado multimídia do Windows (`keybd_event`).
- Atualiza o estado local `playing` quando `action == "play_pause"`.
- Resposta `200`: `{"ok": true, "action": "...", "playing": <bool>}`

## Segurança

- Chaves, tokens e códigos de pareamento nunca são impressos no terminal nem em logs.
- `state.json` e `tasks_sync.json` são gravados de forma atômica para evitar corrupção em acessos concorrentes.
