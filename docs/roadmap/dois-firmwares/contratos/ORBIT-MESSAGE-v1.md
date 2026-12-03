# Contrato `orbit.message` v1 (última mensagem sem resposta e resposta pela placa)

**Estado:** implementado (Orbit `src/device.ts`, placa `orbit.c`/`trabalho_ui.c`). Base: decisão **D73** (02/12/2026, veja `ORBIT-TASKS-v1.md`); o envio pela placa é a **D74** (02/12/2026, "pode aprovar direto na placa"), que substitui o item 3 e 4 da D73 abaixo.

## Rotas (Bearer `orbd_...`, só na LAN)
| Rota | Uso |
|---|---|
| `GET /api/device/messages/last` | Conversa sem resposta **mais antiga** esperando. |
| `POST /api/device/messages/:ref/draft` | Inicia, em job assíncrono, a geração de **3 opções diferentes** de resposta com a IA (mesmo fluxo de `/api/ai/reply-options`). Timeout de 90 s. |
| `GET /api/device/messages/:ref/draft` | Estado: `running`, `ready` (com `text` e `options`: até 3 itens `{title, text}`), `failed`, `sending`, `sent` (entregue), `uncertain`. |
| `POST /api/device/messages/:ref/send` | Corpo `{"job":"...","sha":"..."}` (estrito; `sha` = 16 primeiros hex do SHA-256 da opção escolhida na tela). **D74:** aprova e envia ao cliente exatamente a opção selecionada pela placa, pelo canal exclusivo da ponte. |

## Payload de `messages/last`
```json
{"schema":1,"generatedAt":"...Z","awaitingReply":27,
 "last":{"ref":"0123456789abcdef","name":"Maria","text":"Oi, consegue ...","waitingMin":135}}
```
`last` é `null` quando não há conversa. `ref` tem 16 hex minúsculos, é opaca (HMAC com sal por processo, só em memória, TTL de 30 min): a placa nunca recebe JID, telefone nem `client_id`. `name` ≤ 32, `text` ≤ 240, ambos sanitizados. Campo desconhecido recusa o payload inteiro.

## Resposta pela placa
1. Toque em "Gerar resposta" → POST draft; a placa consulta o GET a cada 2 s por até ~100 s. Texto gerado ≤ 700 caracteres (maior vira erro "longo"); a placa guarda até 1536 bytes.
2. A placa mostra o rascunho (rolável). Enviar exige um **segundo toque**: "Enviar a <cliente>?" com Enviar/Cancelar.
3. **Envio (D74).** `send` revalida no Orbit: `job` igual ao da geração, `sha` igual ao do texto (o que a placa mostrou é o que sai), conversa ainda a mesma (a mensagem do cliente não mudou), no máximo 3 tentativas por minuto e 10 por hora, e **um envio por vez**. Idempotente por `job` (toque repetido ou simultâneo não reenvia), **sem retentativa automática**. Respostas:
   - `200 {"ok":true,"sent":true,"state":"sent"}`: só com a confirmação do transporte → placa mostra **"Enviado"**.
   - `200 {"ok":false,"sent":false,"uncertain":true,"state":"uncertain","error":"Envio incerto"}`: pode ter saído → **"Envio incerto — ver no notebook"**, nunca reenvia.
   - `502 {"error":"Não enviado","sent":false}` → **"Não enviado"**; um novo toque explícito pode tentar de novo.
   - `409` (texto ou conversa mudou, ou rascunho não está pronto), `429` (limite ou envio em andamento), `501` (canal desativado) → também **"Não enviado"**.
   - Sem resposta nenhuma (rede, tempo): a placa mostra **"Envio incerto"**, nunca "enviado".
4. **Política (D74).** A rota geral de confirmação da ponte e a tool `confirm_send` continuam fechadas. O Orbit fala só com `/device/*` da Approval UI (loopback, segredo próprio opt-in) e a ponte só aprova o rascunho que esse canal criou (`origin='placa'`). Estados na placa: Enviando… → Enviado | Não enviado | Envio incerto.
5. Auditoria: actor `placa`, ações `device.reply.generated|generate_failed|send_attempt|send_result|send_failed` (a tentativa é gravada **antes** do transporte), com draftId, tamanho e sha256 do texto, **nunca o texto**. Na ponte, `approval_events` com `actor=placa`.

Fixtures: `tools/fixtures/orbit_message/` (válidas e `invalidos/`); validador `validar_orbit_summary.py --message`.
