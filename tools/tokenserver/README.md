# TokenServer & Agent Hook (`tools/tokenserver`)

Servidor HTTP local em Python 3.12 (somente biblioteca padrão) para as fases **U1**, **U2** e **V8** do projeto ESP32-S3 AMOLED.

Baseado no [VibePulse](https://github.com/niclasvestlund-YT/vibepulse) (licença MIT).

## Arquivos

- `tokenserver.py`: servidor local na porta `8737`, coletor de cota Claude/Codex, endpoints do painel de agentes (`V8`) e publicador opcional para relay remoto (`U2.2`).
- `hook.py`: ponte de hooks (`Stop`, `Notification`, `PermissionRequest`) do Claude Code / Codex para o `tokenserver.py`.

## Uso rápido

### Auto-teste (`--self-test`)

```powershell
python tools/tokenserver/tokenserver.py --self-test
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
| `GET /api/agent-status` | Status v2 dos agentes locais (`claude`, `codex`, `antigravity`) e objeto `pending` v2 (`request_id`, `view_sha256`, `provider`, `expires_at`, `can_approve`, `hold_ms`) quando há pedido ativo. |
| `POST /api/interaction/<id>` | Recebe veredito assinado da placa (`approve` → `allow`, `deny` → `deny`, `terminal` → `terminal`) com HMAC-SHA256 sobre `v2\|<provider>\|<id>\|<view_sha256>\|<verdict>\|<ts>`, janela de ±90 s, conferência de `view_sha256` e uso único (`401`/`403`/`409`). |
| `POST /api/panic` | Recebe negação de pânico assinada (`verdict: "deny"`, HMAC-SHA256 sobre `panic\|deny\|<ts>`, janela de ±90 s) e nega qualquer pedido pendente ativo. |
| `GET /v1/ping` / `GET /api/ping` | Healthcheck LAN para a placa e o app da bandeja; inclui estado de pareamento (`pairing.configured` e `pairing.source`, sem expor segredos) e status do OpenUsage. |
| `GET /api/tokens` | Cota Claude e Codex (`5h` e `7d`, minutos até reset, flags `...Stale` e `updatedAt`). |
| `GET /api/agents` | Estado legado de vez (`yourTurn`, `turnSeq`, `agent`, `project`, `pendingApproval`, `updatedAt`). |
| `POST /api/agents/event` | Recebe eventos `stop`, `notify`, `permission` ou `clear`. |
| `POST /api/agents/turn/dismiss` | Marca `yourTurn=false`. |
| `POST /api/agents/decide` | Endpoint legado: aplica `{id, decision: "allow" \| "deny"}` em uso único dentro de 115 s (`409` se expirado ou repetido). |
| `GET /api/agents/decision?id=<id>` | Consulta o status de uma decisão (`pending`, `allow`, `deny`, `terminal`, `expired`). |

## Chave de pareamento (HMAC)

### Fluxo padrão na rede local (app da bandeja do Windows)

Não é necessário configurar um broker MQTT nem editar arquivos JSON manualmente:

1. No ícone **Programação Placa** da bandeja do Windows, clique em **Parear placa...** (ou em **Copiar URLs da rede local** para copiar os endereços do PC).
2. Na placa, abra **Configurações → Pareamento** para ver o QR code e a chave resumida, ou abra **Wi-Fi → Configurar pelo celular**, informe o código de 6 dígitos da tela e clique em **Revelar chave de pareamento** para copiar a chave.
3. Cole a chave hexadecimal de 64 caracteres (ou o JSON completo do QR) no diálogo **Parear placa...** e clique em **Salvar chave**.

O app da bandeja grava `%LOCALAPPDATA%\ProgramacaoPlaca\pairing.json` e o `tokenserver.py` recarrega a chave automaticamente quando o arquivo é atualizado — sem reiniciar o servidor. O menu da bandeja passa a exibir `Pareamento: configurado`.

### Ordem de resolução e alternativas avançadas

Para aceitar decisões em `POST /api/interaction/<id>` e `POST /api/panic`, o `tokenserver.py` carrega (e recarrega automaticamente em caso de alteração no arquivo) a chave hexadecimal de 64 caracteres (campo `k`) na seguinte ordem:

1. Variável de ambiente `TOKENSERVER_PAIRING_KEY` (valor direto da chave).
2. Argumento `--pairing-key-file <caminho>` ou variável de ambiente `TOKENSERVER_KEY_FILE`.
3. Arquivo local `tools/tokenserver/pairing.state.json` (ignorado pelo Git).
4. `%LOCALAPPDATA%\ProgramacaoPlaca\pairing.json` (Windows, gravado pelo app da bandeja).

O arquivo aceita o JSON completo do QR de pareamento (`{"t":"sm-mqtt","v":1,...,"k":"<64 hex>"}`), um objeto simples `{"k":"<64 hex>"}` / `{"pairing_key":"<64 hex>"}`, ou a chave em texto puro. Sem chave configurada, requisições para `/api/interaction/<id>` e `/api/panic` são recusadas com HTTP `401` e registradas em `stderr` (`tokenserver.log`) de forma redigida (sem chaves, cabeçalhos ou corpo da requisição).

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
            "command": "python <CAMINHO_DO_REPO>/tools/tokenserver/hook.py"
          }
        ]
      }
    ],
    "Notification": [
      {
        "hooks": [
          {
            "type": "command",
            "command": "python <CAMINHO_DO_REPO>/tools/tokenserver/hook.py"
          }
        ]
      }
    ],
    "PermissionRequest": [
      {
        "hooks": [
          {
            "type": "command",
            "command": "python <CAMINHO_DO_REPO>/tools/tokenserver/hook.py",
            "timeout": 120
          }
        ]
      }
    ]
  }
}
```

## Segurança e privacidade

- Nenhum token ou segredo (`~/.claude/.credentials.json`, `~/.codex/auth.json`, `tools/relay/segredo.json`, chave de pareamento/HMAC) é impresso, logado ou enviado para a placa/relay.
- `project` expõe apenas `Path(cwd).name`, nunca o caminho completo.
- Pedidos de permissão expiram em `115 s`; silêncio, erros de rede, assinaturas inválidas, `terminal` ou expiração nunca aprovam automaticamente um pedido.
