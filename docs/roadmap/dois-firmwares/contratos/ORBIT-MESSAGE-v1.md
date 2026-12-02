# Contrato `orbit.message` v1 (última mensagem sem resposta e resposta pela placa)

**Estado:** implementado (Orbit `src/device.ts`, placa `orbit.c`/`trabalho_ui.c`). Base: decisão **D73** (02/12/2026, veja `ORBIT-TASKS-v1.md`).

## Rotas (Bearer `orbd_...`, só na LAN)
| Rota | Uso |
|---|---|
| `GET /api/device/messages/last` | Última conversa sem resposta. |
| `POST /api/device/messages/:ref/draft` | Inicia, em job assíncrono, a geração do rascunho com a IA (mesmo fluxo de `/api/ai/reply`). Timeout de 90 s. |
| `GET /api/device/messages/:ref/draft` | Estado: `running`, `ready` (com `text`), `failed`, `sent`. |
| `POST /api/device/messages/:ref/send` | Corpo `{"job":"..."}` (estrito). Cria **só o rascunho pendente** na ponte do WhatsApp. |

## Payload de `messages/last`
```json
{"schema":1,"generatedAt":"...Z","awaitingReply":27,
 "last":{"ref":"0123456789abcdef","name":"Maria","text":"Oi, consegue ...","waitingMin":135}}
```
`last` é `null` quando não há conversa. `ref` tem 16 hex minúsculos, é opaca (HMAC com sal por processo, só em memória, TTL de 30 min): a placa nunca recebe JID, telefone nem `client_id`. `name` ≤ 32, `text` ≤ 240, ambos sanitizados. Campo desconhecido recusa o payload inteiro.

## Resposta pela placa
1. Toque em "Gerar resposta" → POST draft; a placa consulta o GET a cada 2 s por até ~100 s. Texto gerado ≤ 700 caracteres (maior vira erro "longo"); a placa guarda até 1536 bytes.
2. A placa mostra o rascunho (rolável). Enviar exige um **segundo toque**: "Enviar a <cliente>?" com Enviar/Cancelar.
3. `send` é idempotente por `job` (checa a auditoria `device.reply.draft_created`; trava contra toque simultâneo) e **sem retry automático**. Respostas: `{"ok":true,"sent":false,"state":"pending_approval"}` ou 502 `{"error":"Não enviado"}`.
4. **Política preservada:** a ponte do WhatsApp só cria rascunho pendente; a aprovação final é na Approval UI do notebook (P04A). A placa mostra "Rascunho criado — Aguardando aprovação no notebook". Nada é enviado ao cliente direto da placa.
5. Auditoria: actor `placa`, ações `device.reply.generated|generate_failed|draft_created|draft_failed`, com draftId, clientId, tamanho e sha256 do texto, **nunca o texto**.

Fixtures: `tools/fixtures/orbit_message/` (válidas e `invalidos/`); validador `validar_orbit_summary.py --message`.
