# TokenServer & Agent Hook (`tools/tokenserver`)

Servidor HTTP local em Python 3.12 (somente biblioteca padrão) para as fases **U1**, **U2** e **V8** do projeto ESP32-S3 AMOLED.

Baseado no [VibePulse](https://github.com/niclasvestlund-YT/vibepulse) (licença MIT).

## Arquivos

- `tokenserver.py`: servidor local na porta `8737`, coletor de cota Claude/Codex, endpoints do painel de agentes (`V8`) e publicador opcional para relay remoto (`U2.2`).
- `hook.py`: ponte de hooks (`Stop`, `Notification`, `PermissionRequest`) do Claude Code / Codex para o `tokenserver.py`.

## Uso rápido

### Auto-teste (`--self-test`)

```powershell
C:\Users\notefael\.espressif\python_env\idf6.1_py3.12_env\Scripts\python.exe tools/tokenserver/tokenserver.py --self-test
```

### Servidor local (`U1` / `V8`)

Somente localhost (`127.0.0.1:8737`):

```powershell
python tools/tokenserver/tokenserver.py
```

Exposto na rede local para a placa ESP32 (`0.0.0.0:8737`):

```powershell
python tools/tokenserver/tokenserver.py --host 0.0.0.0 --port 8737
```

### Publicação no relay remoto (`U2.2`)

Envia apenas números e booleanos filtrados por `build_usage_payload()` para `PUT <URL>/v1/usage`, no máximo 1 vez a cada 300 s (lê `url`/`key` de `tools/relay/segredo.json` se existir, sem imprimir chaves):

```powershell
python tools/tokenserver/tokenserver.py --publish-relay https://seu-relay.workers.dev --once
```

Sem `--once`, publica periodicamente a cada 300 s.

## Endpoints HTTP

| Método e rota | Descrição |
|---|---|
| `GET /api/agent-status` | Status v2 dos agentes locais (`claude`, `codex`, `antigravity`) detectados automaticamente via `agent_scanner.py`. |
| `GET /v1/ping` / `GET /api/ping` | Healthcheck LAN para a placa manter o modo conectado sem backoff. |
| `GET /api/tokens` | Cota Claude e Codex (`5h` e `7d`, minutos até reset, flags `...Stale` e `updatedAt`). |
| `GET /api/agents` | Estado de vez (`yourTurn`, `turnSeq`, `agent`, `project`, `pendingApproval`, `updatedAt`). |
| `POST /api/agents/event` | Recebe eventos `stop`, `notify`, `permission` ou `clear`. |
| `POST /api/agents/turn/dismiss` | Marca `yourTurn=false`. |
| `POST /api/agents/decide` | Aplica `{id, decision: "allow" \| "deny"}` em uso único dentro de 115 s (`409` se expirado ou repetido). |
| `GET /api/agents/decision?id=<id>` | Consulta o status de uma decisão (`pending`, `allow`, `deny`, `expired`). |

## Hook (`hook.py`)

Exemplo de configuração manual no Claude Code (`~/.claude/settings.json` — não modificado automaticamente):

```json
{
  "hooks": {
    "Stop": [
      {
        "hooks": [
          {
            "type": "command",
            "command": "python C:/Users/notefael/projetos/esp32-s3-amoled-2-16/tools/tokenserver/hook.py"
          }
        ]
      }
    ],
    "Notification": [
      {
        "hooks": [
          {
            "type": "command",
            "command": "python C:/Users/notefael/projetos/esp32-s3-amoled-2-16/tools/tokenserver/hook.py"
          }
        ]
      }
    ],
    "PermissionRequest": [
      {
        "hooks": [
          {
            "type": "command",
            "command": "python C:/Users/notefael/projetos/esp32-s3-amoled-2-16/tools/tokenserver/hook.py",
            "timeout": 120
          }
        ]
      }
    ]
  }
}
```

## Segurança e privacidade

- Nenhum token (`~/.claude/.credentials.json`, `~/.codex/auth.json`, `tools/relay/segredo.json`) é impresso, logado ou enviado para a placa/relay.
- `project` expõe apenas `Path(cwd).name`, nunca o caminho completo.
- Pedidos de permissão expiram em `115 s` e nunca são aprovados automaticamente em caso de timeout ou erro de rede.
