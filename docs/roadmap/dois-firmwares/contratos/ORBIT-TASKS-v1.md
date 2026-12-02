# Contrato `orbit.tasks` v1 (Meu Dia na placa)

**Estado:** implementado dos dois lados (Orbit `src/device.ts`, placa `orbit.c`); decisão de privacidade aguardando aprovação do Rafael (veja abaixo).

## Rotas (no Orbit, serviço separado do painel, só na rede local)
| Rota | Uso |
|---|---|
| `GET /api/device/summary` | `orbit.summary` v1 ([contrato](ORBIT-SUMMARY-v1.md)). Grupos que o Orbit ainda não calcula (conversas, rascunhos, saúde, próximo compromisso) ficam de fora: a placa mostra "Indisponível". |
| `GET /api/device/tasks` | Tarefas do Meu Dia (este contrato). |
| `POST /api/device/tasks/:id/done` | Conclui. Idempotente. Autor `placa` na auditoria. |
| `POST /api/device/tasks/:id/snooze` | `{"preset":"tomorrow"}` ou `{"preset":"later_today","time":"HH:MM"}`. |

Autenticação: `Authorization: Bearer orbd_<64 hex>`. A credencial é criada e revogada só pela CLI do Orbit (`device create|revoke|list`); em disco fica só o hash.

## Payload de `GET /api/device/tasks` (≤ 2560 bytes)
```json
{"schema":1,"generatedAt":"...Z","timezone":"America/Sao_Paulo","day":"2026-12-02",
 "clientTasksOpen":2,
 "items":[{"id":11,"title":"Revisar pauta","dueTime":"08:30","alarmTime":null,"overdue":true,"done":false}],
 "truncated":false}
```
- `items`: até 12, **só tarefas sem cliente** (`client_id` nulo), na ordem do Meu Dia, com as concluídas hoje.
- Tarefa ligada a cliente nunca traz título: entra só em `clientTasksOpen` (contagem de abertas).
- Título cortado em 60 caracteres. Campo fora da lista recusa o payload inteiro (como no `orbit.summary`).
- A placa só conclui/adia tarefa sem cliente; o Orbit responde 403 para as demais.

## Decisão pendente (Rafael)
Mostrar na placa o **título** das tarefas sem cliente (texto livre digitado no Orbit). Sem aprovação, a placa pode ficar só com contagens.
